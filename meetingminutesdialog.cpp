#include "meetingminutesdialog.h"
#include "desktopstyle.h"
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QTabWidget>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

static const QStringList minutesKeys{"progress","problems","decisions","tasks","open_questions"};
static const QStringList minutesTitles{QStringLiteral("研究进展"),QStringLiteral("主要问题"),QStringLiteral("已达成决策"),QStringLiteral("待办事项"),QStringLiteral("未决问题")};

MeetingMinutesDialog::MeetingMinutesDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("会议纪要 · 人工整理"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16,12,16,14);
    layout->setSpacing(8);
    auto* actions = new QHBoxLayout;
    actions->addWidget(DesktopStyle::label("会议纪要","heading",this),1);
    refreshButton = DesktopStyle::button("刷新版本","minutesRefreshButton","link",this);
    draftButton = DesktopStyle::button("从总结起草","minutesDraftButton","outline",this);
    draftButton->setToolTip("用选中的共享总结建立本地草稿，不调用模型");
    actions->addWidget(refreshButton);
    actions->addWidget(draftButton);
    layout->addLayout(actions);
    revisionLabel = DesktopStyle::label("","field",this);
    revisionLabel->setObjectName("minutesRevision");
    layout->addWidget(revisionLabel);
    title = new QLineEdit(this);
    title->setObjectName("minutesTitle");
    title->setAccessibleName("纪要标题");
    title->setMaxLength(240);
    title->setPlaceholderText(QStringLiteral("纪要标题（最多 120 字）"));
    layout->addWidget(title);
    auto* tabs = new QTabWidget(this);
    for (int index = 0; index < minutesKeys.size(); ++index) {
        auto* edit = new QPlainTextEdit(tabs);
        edit->setObjectName("minutes_"+minutesKeys[index]);
        edit->setAccessibleName(minutesTitles[index]);
        edit->setTabChangesFocus(true);
        sections.append(edit);
        tabs->addTab(edit,minutesTitles[index]);
        connect(edit,&QPlainTextEdit::textChanged,this,&MeetingMinutesDialog::markEdited);
    }
    layout->addWidget(tabs,1);
    provenance = DesktopStyle::label("","hint",this);
    provenance->setObjectName("minutesProvenance");
    layout->addWidget(provenance);
    status = DesktopStyle::label("读取共享版本后可核对内容。","secondary",this);
    status->setObjectName("minutesStatus");
    layout->addWidget(status);
    auto* bottom = new QHBoxLayout;
    countLabel = DesktopStyle::label("","hint",this);
    bottom->addWidget(countLabel,1);
    exportButton = DesktopStyle::button("导出…","minutesExportButton","outline",this);
    saveButton = DesktopStyle::button("保存共享纪要","minutesSaveButton","primary",this);
    bottom->addWidget(exportButton);
    bottom->addWidget(saveButton);
    layout->addLayout(bottom);
    DesktopStyle::setupReadingPane(this,QSize(820,610));
    connect(tabs,&QTabWidget::currentChanged,this,[this]{updateControls();});
    connect(title,&QLineEdit::textChanged,this,&MeetingMinutesDialog::markEdited);
    connect(refreshButton,&QPushButton::clicked,this,&MeetingMinutesDialog::refresh);
    connect(draftButton,&QPushButton::clicked,this,&MeetingMinutesDialog::startDraft);
    connect(saveButton,&QPushButton::clicked,this,&MeetingMinutesDialog::save);
    connect(exportButton,&QPushButton::clicked,this,[this]{
        const QString directory = QStringLiteral("D:/SmartMeetData/Minutes");
        if (!QDir().mkpath(directory)) { status->setText(QStringLiteral("无法创建 D 盘导出目录，请检查空间和权限。")); return; }
        const QString path = QFileDialog::getSaveFileName(this,QStringLiteral("导出纪要（本地副本）"),directory+"/meeting-"+QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss")+".md",QStringLiteral("Markdown (*.md);;UTF-8 文本 (*.txt)"));
        if (path.isEmpty()) return;
        QString error;
        if (exportToFile(path,&error)) status->setText(QStringLiteral("已导出本地副本；不会因此保存或更新服务器纪要。"));
        else status->setText(QStringLiteral("导出失败：")+error);
    });
    updateControls();
}

void MeetingMinutesDialog::setContext(bool available,const QString& nextRoom,const QString& nextSession,bool canEdit)
{
    const bool changed = connected != available || room != nextRoom || session != nextSession;
    connected = available;
    room = nextRoom;
    session = nextSession;
    permission = canEdit;
    if (changed) {
        activeRequest.clear(); pendingSave = {}; saved = {}; source = {}; candidate = {};
        revision = remoteRevision = 0;
        initialized = busy = dirty = conflict = false;
        setDocument({});
        provenance->clear();
        status->setText(QStringLiteral("场次已变化，旧场次内容和未保存编辑已清空。请离会前保存或导出。"));
        if (connected && isVisible()) load();
    } else if (!permission && dirty) status->setText(QStringLiteral("编辑权限已撤销；本地修改未共享，可先导出副本，或刷新读取共享版本。"));
    updateControls();
}

void MeetingMinutesDialog::openMinutes(const QJsonObject& selectedSummary)
{
    candidate = selectedSummary;
    show(); raise(); activateWindow();
    if (!busy && !dirty && pendingSave.isEmpty()) load();
    updateControls();
}

QJsonObject MeetingMinutesDialog::document() const
{
    QJsonObject result{{"title",title->text()}};
    for (int index = 0; index < sections.size(); ++index) result[minutesKeys[index]] = sections[index]->toPlainText();
    return result;
}

void MeetingMinutesDialog::setDocument(const QJsonObject& value)
{
    populating = true;
    title->setText(value.value("title").toString());
    for (int index = 0; index < sections.size(); ++index) sections[index]->setPlainText(value.value(minutesKeys[index]).toString());
    populating = false;
}

void MeetingMinutesDialog::markEdited()
{
    if (populating) return;
    if (!dirty && !conflict && remoteRevision<=revision)
        status->setText(QStringLiteral("本地修改尚未共享，保存后本场成员可见。"));
    dirty = true;
    updateControls();
}

void MeetingMinutesDialog::updateControls()
{
    const bool editable = connected && permission && initialized && !busy && pendingSave.isEmpty() && source.value("id").toInteger() > 0;
    title->setReadOnly(!editable);
    for (int index=0;index<sections.size();++index) {
        auto* edit=sections[index];
        edit->setReadOnly(!editable);
        edit->setPlaceholderText(!editable ? "此部分暂无内容" :
            index==3 ? "列出任务、负责人和期限；没有约定的内容请标记为待确认。" : "填写"+minutesTitles[index]+"，没有明确内容可留空。");
        if (edit->isVisibleTo(this))
            countLabel->setText(QString("%1 / 4000 字").arg(edit->toPlainText().toUcs4().size()));
    }
    provenance->setVisible(!provenance->text().isEmpty());
    const bool outdated = conflict || (remoteRevision>revision && dirty && pendingSave.isEmpty());
    const QString state = outdated ? "版本冲突 · 请先导出再刷新" :
        !pendingSave.isEmpty() ? (busy ? "保存中" : "保存待确认") : dirty ? "未保存" :
        revision>0 ? "已保存" : "尚无共享版本";
    const QString version = revision>0 ? QString(" · v%1").arg(revision) : QString();
    revisionLabel->setText(connected ? room+version+" · "+state+(permission?"":" · 只读") : "未连接到会议");
    draftButton->setText(candidate.value("id").toInteger()>0 ?
        QString("从 #%1 起草").arg(candidate.value("id").toInteger()) : QString("从总结起草"));
    refreshButton->setEnabled(connected && !busy);
    draftButton->setEnabled(connected && permission && initialized && !busy && !outdated && pendingSave.isEmpty() && candidate.value("id").toInteger() > 0);
    saveButton->setEnabled(connected && permission && initialized && !busy && !outdated && (dirty || !pendingSave.isEmpty()) && source.value("id").toInteger() > 0);
    saveButton->setText(pendingSave.isEmpty() ? QStringLiteral("保存共享纪要") : QStringLiteral("重试同一保存"));
    exportButton->setEnabled(connected && initialized && source.value("id").toInteger() > 0);
}

bool MeetingMinutesDialog::discardChanges()
{
    if (!dirty && pendingSave.isEmpty()) return true;
    return DesktopStyle::confirm(this,"丢弃本地纪要修改？",
        pendingSave.isEmpty() ? "未保存的修改将丢失。要保留草稿，请取消并先导出副本。"
                              : "服务器尚未确认保存，丢弃本机草稿不会撤回已提交的内容。建议先导出副本。",
        "丢弃修改",DesktopStyle::ActionType::Destructive);
}

void MeetingMinutesDialog::reject()
{
    if (!discardChanges()) return;
    activeRequest.clear(); pendingSave = {}; saved = {}; source = {};
    revision = remoteRevision = 0;
    initialized = busy = dirty = conflict = false;
    setDocument({});
    provenance->clear();
    QDialog::reject();
}

void MeetingMinutesDialog::refresh()
{
    if (!connected || busy || !discardChanges()) return;
    pendingSave = {}; dirty = conflict = false;
    load();
}

void MeetingMinutesDialog::load()
{
    if (!connected || session.isEmpty() || busy) return;
    status->setText(QStringLiteral("正在读取本场最新共享纪要…"));
    send(QJsonObject{{"type","meeting_minutes_read"},{"request_id",QUuid::createUuid().toString(QUuid::Id128)},{"room",room},{"session_id",session}});
}

void MeetingMinutesDialog::send(const QJsonObject& request)
{
    const QJsonObject outgoing = request;
    busy = true;
    activeRequest = request.value("request_id").toString();
    const QString expected = activeRequest;
    updateControls();
    QTimer::singleShot(15000,this,[this,expected]{
        if (!busy || activeRequest != expected) return;
        busy = false;
        if (pendingSave.isEmpty()) activeRequest.clear();
        status->setText(QStringLiteral("请求超时。保存结果可能待确认；可重试同一保存，或导出本地草稿后刷新。"));
        updateControls();
    });
    emit requestDocument(outgoing);
}

void MeetingMinutesDialog::startDraft()
{
    if (!permission || !initialized || busy || candidate.value("id").toInteger() < 1 || !discardChanges()) return;
    source = candidate;
    const auto body = source.value("summary").toObject();
    auto lines = [&body](const QString& key){
        QStringList result;
        for (const auto& value : body.value(key).toArray()) {
            const auto point = value.toObject();
            QString line = point.value("text").toString();
            for (const auto& reference : point.value("refs").toArray()) line += " ["+reference.toString()+"]";
            result.append(line);
        }
        return result.join('\n');
    };
    const QString topics = lines("topics");
    setDocument(QJsonObject{{"title",QStringLiteral("组会纪要")},{"progress",lines("progress")},{"problems",topics.isEmpty() ? QString() : QStringLiteral("讨论主题：\n")+topics},{"decisions",lines("decisions")},{"tasks",""},{"open_questions",lines("open_questions")}});
    dirty = true;
    provenance->setText(QStringLiteral("依据总结 #%1 起草 · 负责人和期限须人工确认。").arg(source.value("id").toInteger()));
    status->setText(QStringLiteral("核对后保存，本场成员即可查看。不重新调用模型。"));
    updateControls();
}

void MeetingMinutesDialog::save()
{
    if (!connected || !permission || !initialized || busy || source.value("id").toInteger() < 1) return;
    if (pendingSave.isEmpty()) {
        const auto body = document();
        bool populated = false;
        for (const auto& key : minutesKeys) {
            const QString text = body.value(key).toString();
            if (text.toUcs4().size() > 4000 || text.contains(QChar(0))) { status->setText(QStringLiteral("各组最多 4000 字，不能包含空字符。")); return; }
            populated = populated || !text.trimmed().isEmpty();
        }
        if (title->text().trimmed().isEmpty() || title->text().toUcs4().size() > 120 || title->text().contains(QChar(0)) || !populated) { status->setText(QStringLiteral("标题需为 1–120 字，且至少填写一组纪要内容。")); return; }
        pendingSave = QJsonObject{{"type","meeting_minutes_save"},{"request_id",QUuid::createUuid().toString(QUuid::Id128)},{"room",room},{"session_id",session},{"update",QJsonObject{{"base_revision",revision},{"summary_id",source.value("id")},{"document",body}}}};
    }
    status->setText(QStringLiteral("正在保存共享纪要；服务器确认前不会显示为已保存…"));
    send(pendingSave);
}

bool MeetingMinutesDialog::validRecord(const QJsonObject& record) const
{
    const auto value = record.value("minutes").toObject();
    const auto body = value.value("document").toObject();
    const auto summary = record.value("source").toObject();
    if (value.value("revision").toInteger() < 1 || value.value("ts").toInteger() < 1 || value.value("summary_id").toInteger() < 1 || value.value("summary_id") != summary.value("id") || summary.value("coverage").toArray().size() != 2 || summary.value("sources").toArray().size() > 20 || body.value("title").toString().isEmpty() || body.value("title").toString().toUcs4().size() > 120) return false;
    for (const auto& key : minutesKeys) if (!body.value(key).isString() || body.value(key).toString().toUcs4().size() > 4000) return false;
    return QJsonDocument(record).toJson(QJsonDocument::Compact).size() < 256*1024;
}

void MeetingMinutesDialog::apply(const QJsonObject& record)
{
    conflict = false;
    saved = record;
    source = record.value("source").toObject();
    const auto value = record.value("minutes").toObject();
    revision = value.value("revision").toInteger();
    setDocument(value.value("document").toObject());
    dirty = false;
    provenance->setText(QStringLiteral("共享版本 v%1 · %2 于 %3 编辑 · 基于总结 #%4，引用需核对。").arg(revision).arg(value.value("actor_user").toString(),QDateTime::fromMSecsSinceEpoch(value.value("ts").toInteger()).toString("MM-dd HH:mm:ss")).arg(source.value("id").toInteger()));
}

void MeetingMinutesDialog::receive(const QJsonObject& response)
{
    if (!connected || response.value("room").toString() != room || response.value("session_id").toString() != session) return;
    const QString kind = response.value("type").toString();
    if (kind == "meeting_minutes_updated") {
        remoteRevision = qMax(remoteRevision,response.value("revision").toInteger());
        if (remoteRevision > revision) {
            if (!busy && !dirty && pendingSave.isEmpty() && isVisible()) load();
            else status->setText(QStringLiteral("共享纪要已有新版本；不会覆盖本地编辑。可先导出草稿，再刷新对照。"));
            updateControls();
        }
        return;
    }
    if (activeRequest.isEmpty() || response.value("request_id").toString() != activeRequest) return;
    busy = false;
    if (kind == "meeting_minutes" || kind == "meeting_minutes_saved") {
        const auto record = response.value("record").toObject();
        if (record.isEmpty() && kind == "meeting_minutes" && response.value("record").isNull()) {
            saved = {}; source = {}; revision = 0; setDocument({}); dirty = false; initialized = true;
            provenance->clear();
            status->setText(QStringLiteral("本场尚无纪要。主持人/联席可从所选摘要起草。"));
        } else if (validRecord(record)) {
            pendingSave = {}; apply(record); initialized = true;
            status->setText(kind == "meeting_minutes_saved" ? (response.value("cached").toBool() ? QStringLiteral("已确认同一请求的保存结果；可能不是最新共享版本，可刷新核对。") : QStringLiteral("共享纪要已保存；本场成员可读取及导出。")) : QStringLiteral("已读取共享版本。修改后需主动保存；不覆盖他人的较新版本。"));
        } else { status->setText(QStringLiteral("服务器纪要数据校验失败，未替换本地内容。")); updateControls(); return; }
        activeRequest.clear();
        if (remoteRevision > revision && !dirty) load();
    } else {
        const QString code = response.value("code").toString();
        conflict = code == "minutes_conflict";
        if (conflict) status->setText(QStringLiteral("保存冲突：他人已保存新版本，未覆盖。请先导出本地草稿，再刷新并合并。"));
        else if (code == "minutes_forbidden") status->setText(QStringLiteral("仅当前主持人/联席可保存。可导出本地草稿，或刷新读取共享版本。"));
        else status->setText(QStringLiteral("纪要请求未完成（%1）；保留本地内容。保存结果不明确时请重试同一请求。").arg(code));
        if (code != "minutes_storage_unavailable" && code != "signal_disconnected") { pendingSave = {}; activeRequest.clear(); }
    }
    updateControls();
}

QString MeetingMinutesDialog::exportText(bool markdown) const
{
    auto escape = [markdown](QString value){
        if (!markdown) return value;
        value.replace('&',"&amp;");
        value.replace('<',"&lt;");
        value.replace('>',"&gt;");
        for (const QChar character : QString("\\`*_{}[]()!#|")) value.replace(QString(character),QString("\\")+character);
        return value;
    };
    const auto body = document();
    QStringList lines;
    lines << (markdown ? "# " : "")+escape(body.value("title").toString());
    lines << QStringLiteral("状态：%1；不是正式审批结果，内容需人工核对。").arg(dirty || !pendingSave.isEmpty() ? QStringLiteral("本地未确认保存草稿") : QStringLiteral("已保存共享纪要 v%1").arg(revision));
    lines << QStringLiteral("场次：%1；依据摘要 #%2；当前编辑基线 v%3。").arg(escape(session)).arg(source.value("id").toInteger()).arg(revision);
    if (!dirty && !saved.isEmpty()) lines << QStringLiteral("编辑者：%1；保存时间：%2").arg(escape(saved.value("minutes").toObject().value("actor_user").toString()),QDateTime::fromMSecsSinceEpoch(saved.value("minutes").toObject().value("ts").toInteger()).toString(Qt::ISODate));
    for (int index = 0; index < minutesKeys.size(); ++index) lines << "" << (markdown ? "## " : "")+minutesTitles[index] << escape(body.value(minutesKeys[index]).toString());
    lines << "" << QStringLiteral("来源与边界：以下来自起草所依据的公开摘要，不代表人工改写内容均有来源支持；ASR 可能错误，生成期间的新发言可能未包含。") ;
    for (const auto& value : source.value("coverage").toArray()) {
        const auto coverage = value.toObject();
        lines << QStringLiteral("%1：已读 %2 / 快照 %3；%4；正文截断 %5，已读缺口 %6。").arg(escape(coverage.value("source").toString())).arg(coverage.value("read_records").toInteger()).arg(coverage.value("through_seq").toInteger()).arg(coverage.value("text_complete").toBool() ? QStringLiteral("库内记录已覆盖") : QStringLiteral("仅部分覆盖，不代表整场")).arg(coverage.value("truncated_records").toInteger()).arg(coverage.value("gap_records").toInteger());
    }
    for (const auto& value : source.value("sources").toArray()) {
        const auto reference = value.toObject();
        lines << escape("["+reference.value("id").toString()+"] "+reference.value("user").toString());
        lines << escape(reference.value("text").toString())+(reference.value("truncated").toBool() ? QStringLiteral("（片段已截断）") : QString());
    }
    return lines.join('\n')+'\n';
}

bool MeetingMinutesDialog::exportToFile(const QString& path,QString* error) const
{
    auto fail = [error](const QString& message){ if (error) *error = message; return false; };
    if (!connected || !initialized || source.value("id").toInteger() < 1) return fail(QStringLiteral("当前没有可导出的纪要。"));
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != "md" && suffix != "txt") return fail(QStringLiteral("请选择 .md 或 .txt 文件。"));
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly)) return fail(output.errorString());
    const QByteArray data = exportText(suffix == "md").toUtf8();
    if (output.write(data) != data.size() || !output.commit()) return fail(output.errorString());
    return true;
}
