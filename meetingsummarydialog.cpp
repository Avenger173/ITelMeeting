#include "meetingsummarydialog.h"
#include "meetingminutesdialog.h"
#include "desktopstyle.h"
#include "assistanttext.h"
#include <QComboBox>
#include <QSignalBlocker>
#include <QResizeEvent>
#include <QStyleHints>
#include <QCheckBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTimer>
#include <QUuid>
#include <QUrl>
#include <QVBoxLayout>

MeetingSummaryDialog::MeetingSummaryDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("会议总结与纪要"));
    setModal(false);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16,12,16,14);
    layout->setSpacing(10);
    auto* actions = new QHBoxLayout;
    actions->addWidget(DesktopStyle::label("会议总结","heading",this),1);
    refreshButton = DesktopStyle::button("刷新版本","summaryRefreshButton","link",this);
    refreshButton->setToolTip("读取最近五个已保存版本，不调用模型");
    minutesButton = DesktopStyle::button("会议纪要","summaryMinutesButton","outline",this);
    actions->addWidget(refreshButton);
    actions->addWidget(minutesButton);
    layout->addLayout(actions);
    contextLabel = DesktopStyle::label("","hint",this);
    layout->addWidget(contextLabel);
    compactVersions = new QComboBox(this);
    compactVersions->setObjectName("summaryVersionPicker");
    compactVersions->setAccessibleName("总结版本");
    compactVersions->setMinimumHeight(34);
    compactVersions->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    layout->addWidget(compactVersions);
    auto* splitter = new QSplitter(Qt::Horizontal,this);
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(10);
    versions = new QListWidget(splitter);
    versions->setObjectName("summaryVersions");
    versions->setAccessibleName("最近五份总结");
    versions->setMinimumWidth(174);
    versions->setMaximumWidth(256);
    versions->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    versions->setSpacing(2);
    content = new QTextBrowser(splitter);
    content->setObjectName("summaryContent");
    content->setAccessibleName("共享总结正文与来源");
    content->setDocument(new AssistantDocument(content));
    splitter->setStretchFactor(1,1);
    splitter->setSizes({206,600});
    layout->addWidget(splitter,1);
    auto* footer = new QHBoxLayout;
    showSources = new QCheckBox("显示引用片段",this);
    showSources->setObjectName("summaryShowSources");
    footer->addWidget(showSources);
    footer->addStretch();
    generateButton = DesktopStyle::button("生成新总结","summaryGenerateButton","primary",this);
    footer->addWidget(generateButton);
    status = DesktopStyle::label("刷新只读取已保存版本，不调用模型。","hint",this);
    status->setObjectName("summaryStatus");
    layout->addWidget(status);
    layout->addLayout(footer);
    DesktopStyle::setupReadingPane(this,QSize(930,660));
    connect(compactVersions,&QComboBox::activated,versions,qOverload<int>(&QListWidget::setCurrentRow));
    connect(QGuiApplication::styleHints(),&QStyleHints::colorSchemeChanged,this,[this] {
        auto* scroll = content->verticalScrollBar();
        const int position = scroll->value();
        render();
        scroll->setValue(position);
    });
    connect(refreshButton,&QPushButton::clicked,this,&MeetingSummaryDialog::refresh);
    connect(minutesButton,&QPushButton::clicked,this,&MeetingSummaryDialog::openMinutes);
    connect(generateButton,&QPushButton::clicked,this,[this]{
        if (!connected || !canGenerate || busy) return;
        status->setText(QStringLiteral("正在读取本场快照并生成摘要；成功校验、保存后才会通知成员…"));
        emit generateRequested();
    });
    connect(versions,&QListWidget::currentRowChanged,this,[this](int row) {
        compactVersions->setCurrentIndex(row);
        render();
    });
    connect(showSources,&QCheckBox::toggled,this,[this]{ render(); });
    connect(content,&QTextBrowser::anchorClicked,this,[this](const QUrl& address){
        const QString identity = address.fragment();
        if (!address.scheme().isEmpty() || !QRegularExpression("^[CT][1-9][0-9]*$").match(identity).hasMatch()) return;
        showSources->setChecked(true);
        render();
        content->scrollToAnchor(identity);
    });
    updateButtons();
}

bool MeetingSummaryDialog::prepareSessionChange()
{
    if (minutesDialog && minutesDialog->isVisible() && !minutesDialog->close()) return false;
    hide();
    return true;
}

void MeetingSummaryDialog::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);
    updateButtons();
}

void MeetingSummaryDialog::setContext(bool available,const QString& nextRoom,const QString& nextSession,bool permission,bool running)
{
    const bool changed = connected != available || room != nextRoom || session != nextSession;
    connected = available;
    room = nextRoom;
    session = nextSession;
    canGenerate = permission;
    busy = running;
    if (changed) {
        historyRequest.clear();
        refreshAgain = false;
        records = {};
        versions->clear();
        compactVersions->clear();
        showSources->setChecked(false);
        content->clear();
        status->setText(connected ? QStringLiteral("当前场次已变化，可刷新读取共享摘要。") : QStringLiteral("已离会，旧场次摘要不再显示。"));
        if (connected && isVisible()) refresh();
    }
    updateButtons();
}

void MeetingSummaryDialog::updateButtons()
{
    const bool narrow=width()<qMax(700,DesktopStyle::bodySize()*48);
    compactVersions->setVisible(narrow && !records.isEmpty());
    versions->setVisible(!narrow && !records.isEmpty());
    showSources->setEnabled(!records.isEmpty());
    contextLabel->setText(!connected ? "未连接到会议" : room+" · 共享给本场成员 · "+
        (canGenerate ? "生成时会将公开聊天和转写发给模型，不含私人问答。" : "只读，可查看已有版本和导出纪要。"));
    content->setPlaceholderText(!historyRequest.isEmpty() ? "正在读取共享版本…" :
        !connected ? "当前场次不可用" : "本场尚无可显示的总结。");
    minutesButton->setEnabled(connected);
    if (minutesDialog) minutesDialog->setContext(connected,room,session,canGenerate);
    refreshButton->setEnabled(connected && historyRequest.isEmpty());
    generateButton->setEnabled(connected && canGenerate && !busy && historyRequest.isEmpty());
    generateButton->setToolTip(canGenerate ? QStringLiteral("调用配置的大模型，成功后保存并共享给本场成员；不读取私人问答。") : QStringLiteral("会中由主持人或联席生成，会后由原发起人维护。"));
}

void MeetingSummaryDialog::openMinutes()
{
    if (!minutesDialog) {
        minutesDialog = new MeetingMinutesDialog(this);
        connect(minutesDialog,&MeetingMinutesDialog::requestDocument,this,&MeetingSummaryDialog::requestMinutes);
    }
    minutesDialog->setContext(connected,room,session,canGenerate);
    const int row = versions->currentRow();
    minutesDialog->openMinutes(row >= 0 && row < records.size() ? records[row].toObject() : QJsonObject{});
}

void MeetingSummaryDialog::openSummary()
{
    show();
    raise();
    activateWindow();
    refresh();
}

void MeetingSummaryDialog::refresh()
{
    if (!connected || session.isEmpty() || !historyRequest.isEmpty()) return;
    historyRequest = QUuid::createUuid().toString(QUuid::Id128);
    const QString expected = historyRequest;
    status->setText(QStringLiteral("正在读取本场最近 5 份摘要，不调用模型…"));
    updateButtons();
    QTimer::singleShot(10000,this,[this,expected]{
        if (historyRequest != expected) return;
        historyRequest.clear();
        status->setText(QStringLiteral("读取超时，可刷新重试；已有显示未被覆盖。"));
        updateButtons();
    });
    emit requestHistory(QJsonObject{{"type","meeting_summary_history"},{"request_id",historyRequest},{"room",room},{"session_id",session}});
}

bool MeetingSummaryDialog::validRecord(const QJsonObject& record) const
{
    if (record.value("id").toInteger() <= 0 || record.value("ts").toInteger() <= 0 || !record.value("summary").isObject() || record.value("coverage").toArray().size() != 2 || record.value("sources").toArray().size() > 20) return false;
    for (const QString& key : {QString("topics"),QString("progress"),QString("decisions"),QString("open_questions")}) {
        if (!record.value("summary").toObject().value(key).isArray() || record.value("summary").toObject().value(key).toArray().size() > 3) return false;
    }
    return QJsonDocument(record).toJson(QJsonDocument::Compact).size() <= 128*1024;
}

void MeetingSummaryDialog::receive(const QJsonObject& response)
{
    if (response.value("type").toString().startsWith("meeting_minutes")) {
        if (minutesDialog) minutesDialog->receive(response);
        return;
    }
    if (!connected || response.value("room").toString() != room || response.value("session_id").toString() != session) return;
    if (response.value("type").toString() == "meeting_summary_updated") {
        if (isVisible()) {
            if (historyRequest.isEmpty()) refresh(); else refreshAgain = true;
        }
        return;
    }
    if (historyRequest.isEmpty() || response.value("request_id").toString() != historyRequest) return;
    historyRequest.clear();
    if (response.value("type").toString() == "meeting_summary_history") {
        const auto incoming = response.value("summaries").toArray();
        bool valid = incoming.size() <= 5;
        qint64 previous = 9007199254740991LL;
        for (const auto& value : incoming) {
            const auto record = value.toObject();
            valid = valid && validRecord(record) && record.value("id").toInteger() < previous;
            previous = record.value("id").toInteger();
        }
        if (valid) {
            const qint64 selected = versions->currentItem() ? versions->currentItem()->data(Qt::UserRole).toLongLong() : 0;
            records = incoming;
            rebuild(selected);
            status->setText(records.isEmpty() ? QStringLiteral("本场暂无已保存摘要。主持人/联席可按需生成；不会自动监听或调用模型。") : QStringLiteral("已读取本场最近 %1 份共享摘要；仅含公开记录，不是正式纪要。").arg(records.size()));
        } else status->setText(QStringLiteral("摘要数据校验失败，保留已有显示。"));
    } else status->setText(QStringLiteral("未能读取摘要，请检查会议身份或服务状态后刷新。"));
    updateButtons();
    if (refreshAgain) { refreshAgain = false; refresh(); }
}

void MeetingSummaryDialog::finishGeneration(const QJsonObject& response)
{
    if (response.value("type").toString() == "ai_summary" && validRecord(response.value("summary").toObject())) {
        historyRequest.clear();
        refreshAgain = false;
        const auto saved = response.value("summary").toObject();
        const qint64 identity = saved.value("id").toInteger();
        QJsonArray merged{saved};
        for (const auto& value : records) if (value.toObject().value("id").toInteger() != identity && merged.size() < 5) merged.append(value);
        records = merged;
        rebuild(identity);
        status->setText(response.value("cached").toBool() ? QStringLiteral("已取回同一请求保存的摘要，未重复调用模型。") : QStringLiteral("摘要已校验并保存，本场其他成员可直接读取；请人工核对内容。"));
        return;
    }
    const QString code = response.value("code").toString();
    QString message = QStringLiteral("摘要未完成（%1），保留已有版本；可刷新检查是否已保存。").arg(code);
    if (code == "summary_insufficient_evidence") message = QStringLiteral("公开记录不足，未保存新摘要；请先确认聊天/共享转写已归档。") ;
    else if (code == "summary_forbidden") message = QStringLiteral("仅主持人/联席可生成摘要，已有版本仍可浏览。") ;
    else if (code == "summary_validation_failed") message = QStringLiteral("摘要结构或引用校验未通过，未保存新版本。") ;
    else if (code == "operation_cancelled") message = QStringLiteral("生成已取消或会话已变化。已提交的事务可能保留，可刷新核对。") ;
    else if (code == "ai_service_unavailable" || code == "ai_gateway_disabled" || code == "agent_upstream_unavailable" || code == "agent_timeout") message = QStringLiteral("AI 服务暂不可用或响应超时；已有总结与纪要未被覆盖，仍可查看、编辑和导出，基础会议可继续。请稍后手动重试。");
    status->setText(message);
}

void MeetingSummaryDialog::rebuild(qint64 selected)
{
    const QSignalBlocker block(versions);
    versions->clear();
    compactVersions->clear();
    int selectedRow = 0;
    for (int index = 0; index < records.size(); ++index) {
        const auto record = records[index].toObject();
        bool complete = true;
        for (const auto& value : record.value("coverage").toArray()) complete = complete && value.toObject().value("text_complete").toBool();
        const auto stamp=QDateTime::fromMSecsSinceEpoch(record.value("ts").toInteger()).toString("MM-dd HH:mm");
        const auto caption=QString("#%1 · %2").arg(record.value("id").toInteger()).arg(stamp);
        const auto description=record.value("actor_user").toString()+(complete?" · 已覆盖":" · 部分覆盖");
        auto* item = new QListWidgetItem(caption+"\n"+description,versions);
        item->setToolTip(caption+" · "+description);
        compactVersions->addItem(caption+" · "+description);
        item->setData(Qt::UserRole,record.value("id").toInteger());
        if (record.value("id").toInteger() == selected) selectedRow = index;
    }
    if (!records.isEmpty()) {
        versions->setCurrentRow(selectedRow);
        compactVersions->setCurrentIndex(selectedRow);
    }
    updateButtons();
    render();
}

void MeetingSummaryDialog::render()
{
    const int row = versions->currentRow();
    if (row < 0 || row >= records.size()) { content->clear(); return; }
    const auto record = records[row].toObject();
    QString html = QString("<h2>AI 草稿，待核对</h2><p class='meta'>版本 #%1 · %2 · %3</p>"
                           "<p>仅依据生成时已保存的公开记录，转写可能遗漏或识别有误。</p>")
        .arg(record.value("id").toInteger())
        .arg(QDateTime::fromMSecsSinceEpoch(record.value("ts").toInteger()).toString("yyyy-MM-dd HH:mm:ss"),
             record.value("actor_user").toString().toHtmlEscaped());
    for (const auto& value : record.value("coverage").toArray()) {
        const auto coverage = value.toObject();
        html += QStringLiteral("<p class='meta'>%1：已读 %2 / 快照 %3 条%4；正文截断 %5 条，已读缺口 %6 条</p>").arg(coverage.value("source").toString() == "chat" ? QStringLiteral("聊天") : QStringLiteral("转写")).arg(coverage.value("read_records").toInteger()).arg(coverage.value("through_seq").toInteger()).arg(coverage.value("text_complete").toBool() ? QStringLiteral("（库内记录已覆盖）") : QStringLiteral("（仅部分覆盖，不代表整场）")).arg(coverage.value("truncated_records").toInteger()).arg(coverage.value("gap_records").toInteger());
    }
    const QStringList keys{"topics","progress","decisions","open_questions"};
    const QStringList titles{QStringLiteral("讨论主题"),QStringLiteral("阶段进展"),QStringLiteral("已明确决定"),QStringLiteral("未决问题")};
    const auto body = record.value("summary").toObject();
    for (int index = 0; index < keys.size(); ++index) {
        html += QStringLiteral("<h3>%1</h3>").arg(titles[index]);
        const auto points = body.value(keys[index]).toArray();
        if (points.isEmpty()) html += QStringLiteral("<p>暂无可确认的记录。</p>");
        else {
            html += "<ul>";
            for (const auto& value : points) {
                const auto point = value.toObject();
                html += "<li>"+point.value("text").toString().toHtmlEscaped();
                for (const auto& reference : point.value("refs").toArray()) {
                    const auto identity = reference.toString();
                    if (QRegularExpression("^[CT][1-9][0-9]*$").match(identity).hasMatch()) html += QStringLiteral(" <a href='#%1'>[%1]</a>").arg(identity);
                }
                html += "</li>";
            }
            html += "</ul>";
        }
    }
    if (showSources->isChecked()) {
        html += QStringLiteral("<h3>来源片段（数据库记录，需核对 ASR）</h3>");
        for (const auto& value : record.value("sources").toArray()) {
            const auto source = value.toObject();
            const auto identity = source.value("id").toString();
            if (!QRegularExpression("^[CT][1-9][0-9]*$").match(identity).hasMatch()) continue;
            html += QStringLiteral("<p><a name='%1'></a><b>[%1] %2 · %3</b><br>%4%5</p>").arg(identity,source.value("user").toString().toHtmlEscaped(),QDateTime::fromMSecsSinceEpoch(source.value("time_ms").toInteger()).toString("HH:mm:ss"),source.value("text").toString().toHtmlEscaped().replace('\n',QStringLiteral("<br>")),source.value("truncated").toBool() ? QStringLiteral("（片段已截断）") : QString());
        }
    }
    content->setHtml(html);
}
