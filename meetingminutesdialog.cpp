#include "meetingminutesdialog.h"
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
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
    resize(960,720);
    setMinimumSize(740,560);
    setStyleSheet(QStringLiteral("QDialog { background:#0b1220; } QLabel { color:#d8e1ef; } QLineEdit,QPlainTextEdit { color:#edf2fb; background:#111a2b; border:1px solid #395178; border-radius:6px; padding:10px; selection-background-color:#375a9e; } QTabWidget::pane { border:1px solid #395178; } QTabBar::tab { color:#c6d5ed; background:#16233a; padding:10px 16px; } QTabBar::tab:selected { background:#304d7b; color:white; } QPushButton { color:#edf2fb; background:#16233a; border:1px solid #395178; border-radius:7px; min-height:34px; padding:0 12px; } QPushButton:disabled { color:#72829d; } QScrollBar:vertical { background:#0c1320; width:12px; } QScrollBar::handle:vertical { background:#6e86ad; min-height:30px; }"));
    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(QStringLiteral("共享纪要由主持人/联席人工整理，本场成员可阅读及导出。起草不再次调用模型；人工内容不代表自动核实或正式审批。"),this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* actions = new QHBoxLayout;
    refreshButton = new QPushButton(QStringLiteral("刷新共享版本"),this);
    draftButton = new QPushButton(QStringLiteral("从所选摘要起草"),this);
    saveButton = new QPushButton(QStringLiteral("保存共享纪要"),this);
    exportButton = new QPushButton(QStringLiteral("导出…"),this);
    refreshButton->setObjectName("minutesRefreshButton");
    draftButton->setObjectName("minutesDraftButton");
    saveButton->setObjectName("minutesSaveButton");
    exportButton->setObjectName("minutesExportButton");
    for (auto* button : {refreshButton,draftButton,saveButton,exportButton}) actions->addWidget(button);
    actions->addStretch();
    layout->addLayout(actions);
    title = new QLineEdit(this);
    title->setObjectName("minutesTitle");
    title->setMaxLength(240);
    title->setPlaceholderText(QStringLiteral("纪要标题（最多 120 字）"));
    layout->addWidget(title);
    auto* tabs = new QTabWidget(this);
    for (int index = 0; index < minutesKeys.size(); ++index) {
        auto* edit = new QPlainTextEdit(tabs);
        edit->setObjectName("minutes_"+minutesKeys[index]);
        edit->setPlaceholderText(index == 3 ? QStringLiteral("请人工补充具体任务、负责人和期限；未明确的信息不要猜测。") : QStringLiteral("可人工修改；每组最多 4000 字。没有明确内容可留空。"));
        sections.append(edit);
        tabs->addTab(edit,minutesTitles[index]);
        connect(edit,&QPlainTextEdit::textChanged,this,[this]{ if (!populating) { dirty = true; updateControls(); } });
    }
    layout->addWidget(tabs,1);
    provenance = new QLabel(this);
    provenance->setObjectName("minutesProvenance");
    provenance->setWordWrap(true);
    provenance->setTextFormat(Qt::PlainText);
    layout->addWidget(provenance);
    status = new QLabel(QStringLiteral("读取本场最新纪要后，可选择摘要起草；刷新与保存不调用模型。"),this);
    status->setObjectName("minutesStatus");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);
    connect(title,&QLineEdit::textChanged,this,[this]{ if (!populating) { dirty = true; updateControls(); } });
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
        initialized = busy = dirty = false;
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

void MeetingMinutesDialog::updateControls()
{
    const bool editable = connected && permission && initialized && !busy && pendingSave.isEmpty() && source.value("id").toInteger() > 0;
    title->setReadOnly(!editable);
    for (auto* edit : sections) edit->setReadOnly(!editable);
    refreshButton->setEnabled(connected && !busy);
    draftButton->setEnabled(connected && permission && initialized && !busy && pendingSave.isEmpty() && candidate.value("id").toInteger() > 0);
    saveButton->setEnabled(connected && permission && initialized && !busy && (dirty || !pendingSave.isEmpty()) && source.value("id").toInteger() > 0);
    saveButton->setText(pendingSave.isEmpty() ? QStringLiteral("保存共享纪要") : QStringLiteral("重试同一保存"));
    exportButton->setEnabled(connected && initialized && source.value("id").toInteger() > 0);
}

bool MeetingMinutesDialog::discardChanges()
{
    if (!dirty && pendingSave.isEmpty()) return true;
    return QMessageBox::question(this,QStringLiteral("保留本地修改？"),QStringLiteral("本地修改尚未确认保存。建议先导出副本；刷新或重新起草会丢弃这些修改。超时的保存可能已提交。是否继续丢弃？"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No) == QMessageBox::Yes;
}

void MeetingMinutesDialog::reject()
{
    if (!discardChanges()) return;
    activeRequest.clear(); pendingSave = {}; saved = {}; source = {};
    revision = 0;
    initialized = busy = dirty = false;
    setDocument({});
    provenance->clear();
    QDialog::reject();
}

void MeetingMinutesDialog::refresh()
{
    if (!connected || busy || !discardChanges()) return;
    pendingSave = {}; dirty = false;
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
    provenance->setText(QStringLiteral("依据摘要 #%1 起草；来源/覆盖附在导出中。已保存版本不会被自动替换。负责人和期限须人工确认。").arg(source.value("id").toInteger()));
    status->setText(QStringLiteral("已建立本地草稿，尚未共享。请核对并修改后点击保存；不再次调用模型。"));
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
    saved = record;
    source = record.value("source").toObject();
    const auto value = record.value("minutes").toObject();
    revision = value.value("revision").toInteger();
    setDocument(value.value("document").toObject());
    dirty = false;
    provenance->setText(QStringLiteral("共享版本 v%1 · 编辑者 %2 · %3 · 基于摘要 #%4。人工改写及新增引用未自动校验，需人工核对。").arg(revision).arg(value.value("actor_user").toString(),QDateTime::fromMSecsSinceEpoch(value.value("ts").toInteger()).toString("MM-dd HH:mm:ss")).arg(source.value("id").toInteger()));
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
        if (code == "minutes_conflict") status->setText(QStringLiteral("保存冲突：他人已保存新版本，未覆盖。请先导出本地草稿，再刷新并合并。"));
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
