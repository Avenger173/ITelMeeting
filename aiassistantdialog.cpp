#include "aiassistantdialog.h"
#include "ui_aiassistantdialog.h"
#include "meetingsummarydialog.h"
#include "assistanttext.h"
#include "avatarstore.h"

#include <QDateTime>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QScrollBar>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextCursor>
#include <QRegularExpression>

namespace {
class TranscriptDocument : public QTextDocument {
public:
    explicit TranscriptDocument(QObject* parent = nullptr) : QTextDocument(parent) {}
protected:
    QVariant loadResource(int, const QUrl&) override { return {}; }
};

QString plainHtml(const QString& text)
{
    return text.toHtmlEscaped().replace('\n',QStringLiteral("<br>"));
}

QString markdownHtml(const QString& text)
{
    TranscriptDocument document;
    document.setMarkdown(AssistantText::normalize(text),QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) | QTextDocument::MarkdownNoHTML);
    QList<int> images;
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
            if (fragment.fragment().charFormat().isImageFormat()) images.prepend(fragment.fragment().position());
        }
    }
    for (int position : images) {
        QTextCursor cursor(&document);
        cursor.setPosition(position);
        cursor.movePosition(QTextCursor::NextCharacter,QTextCursor::KeepAnchor);
        cursor.insertText(QStringLiteral("[图片未加载]"));
    }
    const QString html = document.toHtml();
    const int start = html.indexOf('>',html.indexOf("<body"))+1;
    return html.mid(start,html.lastIndexOf("</body>")-start);
}
}

AiAssistantDialog::AiAssistantDialog(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::AiAssistantDialog)
    , networkManager(new QNetworkAccessManager(this))
{
    ui->setupUi(this);
    ui->historyPlainTextEdit->setDocument(new TranscriptDocument(ui->historyPlainTextEdit));
    ui->historyPlainTextEdit->document()->setDefaultStyleSheet(QStringLiteral("a { color: #8ac4ff; } pre, code { background-color: #1a2740; } p { margin-top: 5px; margin-bottom: 8px; }"));
    connect(ui->historyPlainTextEdit,&QTextBrowser::anchorClicked,this,[this](const QUrl& address){
        const QStringList path = address.path().split('/');
        if (path.size() != 2 || !answerDetails.contains(path[0])) return;
        auto& details = answerDetails[path[0]];
        const int scroll = ui->historyPlainTextEdit->verticalScrollBar()->value();
        if (address.scheme() == "assistant-detail") {
            if (path[1] == "sources") details.showSources = !details.showSources;
            else if (path[1] == "tools") details.showTools = !details.showTools;
            else return;
            refreshTranscriptView();
            ui->historyPlainTextEdit->verticalScrollBar()->setValue(scroll);
        } else if (address.scheme() == "assistant-source" && QRegularExpression("^[CT][1-9][0-9]*$").match(path[1]).hasMatch()) {
            details.showSources = true;
            refreshTranscriptView();
            ui->historyPlainTextEdit->scrollToAnchor(path[0]+"-"+path[1]);
        }
    });
    setWindowTitle(QStringLiteral("AI助手"));
    setModal(false);
    setMinimumSize(680, 560);

    ui->promptTextEdit->installEventFilter(this);
    threadId = QUuid::createUuid().toString(QUuid::Id128);
    connect(ui->recapButton,&QPushButton::clicked,this,[this]{ openWithPrompt(QStringLiteral("请总结最近的会议讨论，概括各个主题及已明确的结论；不要把待讨论问题当成结论。")); });
    connect(ui->analysisButton,&QPushButton::clicked,this,[this]{ openWithPrompt(QStringLiteral("请围绕刚刚讨论的各个主要问题，逐项给出你的判断、理由、限制条件和具体建议。请重点分析，不要只重复转写；标明这是助手分析，不是会议结论。涉及比例或预测时，没有可靠依据就明确不能定量。")); });
    connect(ui->questionsButton,&QPushButton::clicked,this,[this]{ openWithPrompt(QStringLiteral("请根据本场记录，列出还未解决的问题、缺失的依据和下一步应确认的事项；不要编造负责人或期限。")); });
    connect(ui->stageSummaryButton,&QPushButton::clicked,this,&AiAssistantDialog::openStageSummary);
    ui->stageSummaryButton->setText(QStringLiteral("会议记录"));
    ui->stageSummaryButton->setToolTip(QStringLiteral("打开首页档案，查看各场会议记录、共享总结与纪要；不会调用模型或把旧档案带入当前问答。"));
    disconnect(ui->stageSummaryButton,&QPushButton::clicked,this,&AiAssistantDialog::openStageSummary);
    connect(ui->stageSummaryButton,&QPushButton::clicked,this,&AiAssistantDialog::openArchiveRequested);
    ui->recapButton->setText(QStringLiteral("回顾刚才的话"));

    privateHistory = new PrivateAssistantClient(this);
    savePrivateHistory = new QCheckBox(QStringLiteral("自动保存本场新问答（仅自己可见）"),this);
    savePrivateHistory->setObjectName("savePrivateHistory");
    savePrivateHistory->setStyleSheet(QStringLiteral("QCheckBox { color: #d8e1ef; spacing: 8px; }"));
    savePrivateHistory->setToolTip(QStringLiteral("默认关闭。勾选后，后续成功的会议问答保存到业务服务器；不会广播，也不会补存之前的回答。"));
    restorePrivateButton = new QPushButton(QStringLiteral("恢复本人本场最近对话"),this);
    restorePrivateButton->setToolTip(QStringLiteral("仅恢复本人在当前场次最近保存的一段 AI 对话；所有已存对话可在会议记录→我的AI问答查看，不读取上一场会议。"));
    earlierPrivateButton = new QPushButton(QStringLiteral("该对话上一页"),this);
    retryPrivateButton = new QPushButton(QStringLiteral("重试上传本轮问答（不重新提问）"),this);
    restorePrivateButton->setObjectName("restorePrivateButton");
    earlierPrivateButton->setObjectName("earlierPrivateButton");
    retryPrivateButton->setObjectName("retryPrivateButton");
    privateHistoryStatus = new QLabel(QStringLiteral("默认不保存。新对话只清空本机，不删除服务器历史。"),this);
    privateHistoryStatus->setObjectName("privateHistoryStatus");
    privateHistoryStatus->setWordWrap(true);
    auto* historyActions = new QHBoxLayout;
    historyActions->addWidget(restorePrivateButton);
    historyActions->addWidget(earlierPrivateButton);
    historyActions->addWidget(retryPrivateButton);
    historyActions->addStretch();
    auto* contentLayout = qobject_cast<QVBoxLayout*>(layout());
    auto* settingsButton=new QPushButton(QStringLiteral("对话设置与本场私有历史"),this);
    settingsButton->setCheckable(true);settingsButton->setObjectName("privateSettingsButton");
    auto* settingsPanel=new QWidget(this);auto* settingsLayout=new QVBoxLayout(settingsPanel);
    settingsLayout->addWidget(savePrivateHistory);settingsLayout->addLayout(historyActions);settingsLayout->addWidget(privateHistoryStatus);
    settingsPanel->hide();connect(settingsButton,&QPushButton::toggled,settingsPanel,&QWidget::setVisible);
    contentLayout->insertWidget(3,settingsButton);contentLayout->insertWidget(4,settingsPanel);
    auto* waiting=new QTimer(this);waiting->setInterval(1000);
    requestElapsed.start();
    connect(waiting,&QTimer::timeout,this,[this]{
        if(!requestInFlight){requestElapsed.restart();return;}
        ui->statusLabel->setText(QStringLiteral("正在查询记录、生成并校验 · 已等待 %1 秒 · 可取消；最终结果尚未返回").arg(requestElapsed.elapsed()/1000));
    });
    waiting->start();
    connect(privateHistory,&PrivateAssistantClient::sendRequest,this,&AiAssistantDialog::sendPrivateRequest);
    connect(privateHistory,&PrivateAssistantClient::changed,this,&AiAssistantDialog::updateUiState);
    connect(privateHistory,&PrivateAssistantClient::statusChanged,privateHistoryStatus,&QLabel::setText);
    connect(restorePrivateButton,&QPushButton::clicked,this,[this]{
        if (!historyTurns.isEmpty() && QMessageBox::question(this,QStringLiteral("恢复私有对话"),QStringLiteral("用服务器最近对话替换当前本机显示？未勾选保存的问答不会保留。"),QMessageBox::Yes | QMessageBox::No,QMessageBox::No) != QMessageBox::Yes) return;
        privateHistory->restore();
    });
    connect(earlierPrivateButton,&QPushButton::clicked,this,[this]{ privateHistory->restore(true); });
    connect(retryPrivateButton,&QPushButton::clicked,privateHistory,&PrivateAssistantClient::retry);
    connect(privateHistory,&PrivateAssistantClient::historyReady,this,[this](const QJsonArray& turns,const QString& thread,bool earlier){
        if (turns.isEmpty()) return;
        if (!earlier) {
            threadId = thread;
            historyTurns.clear();
            transcriptLines.clear();
            answerDetails.clear();
            pendingTranscriptIndex = -1;
            pendingSpeaker.clear();
        }
        QStringList restored;
        restored.append(plainHtml(QStringLiteral("—— 历史私有问答：仅供回顾，来源未在本轮重新校验 ——")));
        for (const auto& value : turns) {
            const QJsonObject turn = value.toObject();
            const QString question = turn.value("question").toString();
            const QString answer = AssistantText::normalize(turn.value("answer").toString());
            const QString time = QDateTime::fromMSecsSinceEpoch(turn.value("ts").toInteger()).toString("MM-dd HH:mm:ss");
            restored.append(QStringLiteral("<p>%1 [%2] 我（历史）: %3</p>").arg(AvatarStore::instance()->html(ui->historyPlainTextEdit->document(),userId),time.toHtmlEscaped(),plainHtml(question)));
            restored.append(QStringLiteral("<p>%1 [%2] AI（历史）:</p>%3").arg(AvatarStore::instance()->html(ui->historyPlainTextEdit->document(),"@assistant"),time.toHtmlEscaped(),markdownHtml(answer)));
            if (!earlier) {
                rememberTurn(QStringLiteral("user"),question);
                rememberTurn(QStringLiteral("assistant"),QStringLiteral("历史私有回答（未经本轮查询校验）：")+answer);
            }
        }
        transcriptLines = restored + transcriptLines;
        refreshTranscriptView();
        if (earlier) ui->historyPlainTextEdit->verticalScrollBar()->setValue(0);
    });

    connect(ui->sendButton, &QPushButton::clicked, this, &AiAssistantDialog::onSendClicked, Qt::UniqueConnection);
    connect(ui->clearButton, &QPushButton::clicked, this, &AiAssistantDialog::onClearClicked, Qt::UniqueConnection);
    appendTranscript(QStringLiteral("系统"), QStringLiteral("欢迎使用会议助手。可回顾讨论、分析问题、梳理待确认事项；问答仅本人可见，不会广播到房间。"));
    updateUiState();
}

AiAssistantDialog::~AiAssistantDialog()
{
    if (activeReply) { activeReply->disconnect(this); activeReply->abort(); }
    delete ui;
}

void AiAssistantDialog::cancelCurrent()
{
    if (pendingSummary && summaryDialog) summaryDialog->finishGeneration(QJsonObject{{"type","ai_error"},{"code","operation_cancelled"}});
    pendingSummary = false;
    serverRequestId.clear();
    accessRequestId.clear();
    queuedPrompt.clear();
    if (activeReply) { activeReply->disconnect(this); activeReply->abort(); activeReply->deleteLater(); activeReply = nullptr; }
    requestInFlight = false;
    if (privateHistory) privateHistory->resetThread();
    emit revokeMeetingAccess();
}

void AiAssistantDialog::setMeetingContext(bool connected, const QString& session, bool permission)
{
    if (meetingConnected != connected || meetingSessionId != session) {
        onClearClicked();
        savePrivateHistory->setChecked(false);
    }
    meetingConnected = connected;
    meetingSessionId = session;
    if (pendingSummary && !permission) cancelCurrent();
    canSummarize = permission;
    privateHistory->setContext(connected,roomId,session);
    updateUiState();
}

void AiAssistantDialog::receivePrivateMessage(const QJsonObject& response)
{
    privateHistory->receive(response);
}

void AiAssistantDialog::setServerManaged(bool enabled)
{
    if (serverManaged != enabled) onClearClicked();
    serverManaged = enabled;
}

void AiAssistantDialog::receiveServerAnswer(const QJsonObject& response)
{
    if (serverRequestId.isEmpty() || response.value("request_id").toString() != serverRequestId || response.value("room").toString() != roomId || response.value("session_id").toString() != meetingSessionId || response.value("thread_id").toString() != threadId) return;
    const QString prompt = queuedPrompt;
    const bool summary = pendingSummary;
    pendingSummary = false;
    serverRequestId.clear();
    queuedPrompt.clear();
    requestInFlight = false;
    if (summary) {
        if (summaryDialog) summaryDialog->finishGeneration(response);
        updateUiState();
        return;
    }
    if (response.value("type").toString() == "ai_answer" && meetingConnected) displayAnswer(response,prompt);
    else {
        const QString code = response.value("code").toString();
        QString reason = QStringLiteral("服务器 AI 操作未完成（%1），请稍后重试或联系管理员").arg(code);
        if (code == "ai_service_unavailable" || code == "ai_gateway_disabled") reason = QStringLiteral("服务器 AI 服务暂不可用，基础会议可继续；请稍后重试或联系管理员，不需要在本机启动问答服务");
        else if (code == "ai_service_invalid_response") reason = QStringLiteral("服务器 AI 返回格式异常，本次不作为回答或会议结论；基础会议可继续，请稍后重试");
        else if (code == "agent_upstream_unavailable") reason = QStringLiteral("大模型服务暂不可用，基础会议可继续；请稍后重试，不会回退为编造的固定答案");
        else if (code == "not_joined" || code == "meeting_access_expired") reason = QStringLiteral("请先登录并加入会议后再提问");
        else if (code == "ai_user_rate_limited" || code == "agent_busy" || code == "agent_llm_rate_limited") reason = QStringLiteral("提问过于频繁或服务器繁忙，请稍后重试");
        else if (code == "agent_llm_auth_failed" || code == "agent_llm_balance_insufficient") reason = QStringLiteral("服务器的大模型密钥或账户状态异常，请联系管理员");
        else if (code == "agent_timeout") reason = QStringLiteral("本次查询超时，可以缩小问题范围后重试");
        else if (code == "assistant_mode_retired") reason = QStringLiteral("旧版助手模式已下线，请更新客户端后使用会议助手");
        else if (code == "meeting_records_unavailable" || code == "agent_invalid_record_response" || code == "agent_record_snapshot_changed") reason = QStringLiteral("会议记录查询或快照校验未完成，请稍后重试；不能据此认定会议没有记录");
        else if (code == "agent_tool_budget_exceeded") reason = QStringLiteral("本次补查达到预算上限，请缩小问题范围后重试");
        resolvePendingTranscript(assistantName,reason);
        if(meetingConnected && ui->promptTextEdit->toPlainText().trimmed().isEmpty())ui->promptTextEdit->setPlainText(prompt);
    }
    updateUiState();
}

void AiAssistantDialog::receiveMeetingAccess(const QJsonObject& response)
{
    if (accessRequestId.isEmpty() || response.value("request_id").toString() != accessRequestId) return;
    accessRequestId.clear();
    const QString prompt = queuedPrompt;
    queuedPrompt.clear();
    if (!meetingConnected || response.value("type").toString() != "agent_grant" || response.value("session_id").toString() != meetingSessionId || response.value("room").toString() != roomId || response.value("user").toString() != userId || response.value("token").toString().size() != 52) {
        requestInFlight = false;
        resolvePendingTranscript(assistantName,QStringLiteral("会议记录授权失败，请确认仍在本场会议中，并已更新业务服务。"));
        updateUiState();
        return;
    }
    postPrompt(prompt,response.value("token").toString());
}

void AiAssistantDialog::configureAssistant(bool enabled,
                                          const QString &serviceBaseUrlValue,
                                          const QString &assistantNameValue,
                                          int timeoutMsValue)
{
    assistantEnabled = enabled;
    serviceBaseUrl = normalizedUrlBase(serviceBaseUrlValue);
    if (!assistantNameValue.trimmed().isEmpty()) {
        assistantName = assistantNameValue.trimmed();
    }
    timeoutMs = timeoutMsValue > 0 ? timeoutMsValue : 600000;
    setWindowTitle(assistantName);
    updateUiState();
}

void AiAssistantDialog::setSessionContext(const QString &profile,
                                          const QString &roomIdValue,
                                          const QString &userIdValue,
                                          const QString &streamIdValue)
{
    if (activeProfile != profile || roomId != roomIdValue || userId != userIdValue || streamId != streamIdValue) {
        onClearClicked();
        savePrivateHistory->setChecked(false);
    }
    activeProfile = profile;
    roomId = roomIdValue;
    userId = userIdValue;
    streamId = streamIdValue;
    privateHistory->setContext(meetingConnected,roomId,meetingSessionId);
    updateUiState();
}

void AiAssistantDialog::receiveSummaryMessage(const QJsonObject& response)
{
    if (summaryDialog) summaryDialog->receive(response);
}

void AiAssistantDialog::openStageSummary()
{
    if (!summaryDialog) {
        summaryDialog = new MeetingSummaryDialog(this);
        summaryDialog->setObjectName("meetingSummaryDialog");
        connect(summaryDialog,&MeetingSummaryDialog::requestHistory,this,&AiAssistantDialog::requestSharedDocument);
        connect(summaryDialog,&MeetingSummaryDialog::requestMinutes,this,&AiAssistantDialog::requestSharedDocument);
        connect(summaryDialog,&MeetingSummaryDialog::generateRequested,this,&AiAssistantDialog::generateStageSummary);
    }
    updateUiState();
    summaryDialog->openSummary();
}

void AiAssistantDialog::generateStageSummary()
{
    if (!serverManaged || !assistantEnabled || !meetingConnected || meetingSessionId.isEmpty() || !canSummarize || requestInFlight || privateHistory->busy() || privateHistory->unsaved()) return;
    pendingSummary = true;
    requestInFlight = true;
    serverRequestId = QUuid::createUuid().toString(QUuid::Id128);
    const QString expected = serverRequestId;
    updateUiState();
    QTimer::singleShot(200000,this,[this,expected]{
        if (serverRequestId != expected || !pendingSummary) return;
        cancelCurrent();
        if (summaryDialog) summaryDialog->finishGeneration(QJsonObject{{"type","ai_error"},{"code","agent_timeout"}});
        updateUiState();
    });
    emit requestServerAnswer(QJsonObject{{"type","ai_request"},{"request_id",serverRequestId},{"room",roomId},{"session_id",meetingSessionId},{"thread_id",threadId},{"mode","meeting"},{"operation","summary"},{"message",QStringLiteral("生成本场当前快照的阶段摘要")},{"history",QJsonArray{}}});
}

void AiAssistantDialog::openWithPrompt(const QString &prompt, bool autoSubmit)
{
    if (!prompt.trimmed().isEmpty()) {
        ui->promptTextEdit->setPlainText(prompt.trimmed());
    }
    show();
    raise();
    activateWindow();
    ui->promptTextEdit->setFocus();
    if (autoSubmit && !prompt.trimmed().isEmpty()) {
        submitPrompt(prompt.trimmed());
    }
}

bool AiAssistantDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == ui->promptTextEdit && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (keyEvent->modifiers().testFlag(Qt::ShiftModifier)) {
                return false;
            }
            onSendClicked();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void AiAssistantDialog::onSendClicked()
{
    submitPrompt(ui->promptTextEdit->toPlainText().trimmed());
}

void AiAssistantDialog::onClearClicked()
{
    cancelCurrent();
    threadId = QUuid::createUuid().toString(QUuid::Id128);
    historyTurns.clear();
    transcriptLines.clear();
    answerDetails.clear();
    pendingTranscriptIndex = -1;
    pendingSpeaker.clear();
    appendTranscript(QStringLiteral("系统"), QStringLiteral("已开始新的 AI 对话。本场会议记录不受影响；不会带入上一场会议。本人已保存问答可在会议记录中查看。"));
    updateUiState();
}

void AiAssistantDialog::appendTranscript(const QString &speaker, const QString &content)
{
    if (content.trimmed().isEmpty()) {
        return;
    }
    transcriptLines.append(makeTranscriptLine(speaker, content));
    refreshTranscriptView();
}

QString AiAssistantDialog::makeTranscriptLine(const QString &speaker, const QString &content, bool markdown) const
{
    const QString avatar=speaker==QStringLiteral("系统")?QString():AvatarStore::instance()->html(ui->historyPlainTextEdit->document(),speaker==QStringLiteral("我")?userId:QStringLiteral("@assistant"));
    return QStringLiteral("<p style=\"color:#a7bbd8\">%4 [%1] %2:</p>%3<br>")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss")),
             speaker.toHtmlEscaped(),
             markdown ? markdownHtml(content.trimmed()) : plainHtml(content.trimmed()),avatar);
}

void AiAssistantDialog::refreshTranscriptView()
{
    while (transcriptLines.size() > 200) {
        transcriptLines.removeFirst();
        if (pendingTranscriptIndex >= 0) --pendingTranscriptIndex;
    }
    QString html = transcriptLines.join(QLatin1Char('\n'));
    for (auto detail = answerDetails.begin(); detail != answerDetails.end();) {
        const QString marker = QStringLiteral("<!--detail:%1-->").arg(detail.key());
        if (!html.contains(marker)) detail = answerDetails.erase(detail);
        else {
            html.replace(marker,renderAnswerDetails(detail.key()));
            ++detail;
        }
    }
    ui->historyPlainTextEdit->setHtml(html);
    auto *bar = ui->historyPlainTextEdit->verticalScrollBar();
    if (bar) {
        bar->setValue(bar->maximum());
    }
}

void AiAssistantDialog::setPendingTranscript(const QString &speaker, const QString &content)
{
    pendingSpeaker = speaker;
    if (pendingTranscriptIndex >= 0 && pendingTranscriptIndex < transcriptLines.size()) {
        transcriptLines[pendingTranscriptIndex] = makeTranscriptLine(speaker,content);
        refreshTranscriptView();
        return;
    }
    pendingTranscriptIndex = transcriptLines.size();
    transcriptLines.append(makeTranscriptLine(speaker, content));
    refreshTranscriptView();
}

void AiAssistantDialog::resolvePendingTranscript(const QString &speaker, const QString &content, bool markdown, const QString& detailId)
{
    if (content.trimmed().isEmpty()) {
        return;
    }

    QString rendered = makeTranscriptLine(speaker,content,markdown);
    if (!detailId.isEmpty()) {
        static const QRegularExpression citation("\\[([CT][1-9][0-9]*)\\]");
        rendered.replace(citation,QStringLiteral("<a href=\"assistant-source:%1/\\1\">[\\1]</a>").arg(detailId));
        rendered += QStringLiteral("<!--detail:%1-->").arg(detailId);
    }
    if (pendingTranscriptIndex >= 0 && pendingTranscriptIndex < transcriptLines.size()) {
        transcriptLines[pendingTranscriptIndex] = rendered;
    } else {
        transcriptLines.append(rendered);
    }

    pendingTranscriptIndex = -1;
    pendingSpeaker.clear();
    refreshTranscriptView();
}

QString AiAssistantDialog::buildAssistantUrl() const
{
    const QString base = normalizedUrlBase(serviceBaseUrl);
    if (base.isEmpty()) {
        return QString();
    }
    if (base.endsWith(QStringLiteral("/meeting-agent"), Qt::CaseInsensitive)) {
        return base;
    }
    return QStringLiteral("%1/meeting-agent").arg(base);
}

QString AiAssistantDialog::normalizedUrlBase(QString value) const
{
    value = value.trimmed();
    while (value.endsWith(QLatin1Char('/'))) {
        value.chop(1);
    }
    return value;
}

QString AiAssistantDialog::currentPendingSpeaker() const
{
    return pendingSpeaker.isEmpty() ? assistantName : pendingSpeaker;
}

void AiAssistantDialog::rememberTurn(const QString &role, const QString &content)
{
    const QString cleanContent = content.trimmed().left(3500);
    if (cleanContent.isEmpty()) {
        return;
    }

    historyTurns.push_back({role, cleanContent});
    while (historyTurns.size() > historyMessageLimit) {
        historyTurns.remove(0);
    }
}

void AiAssistantDialog::updateUiState()
{
    const bool historyPending = privateHistory->busy() || privateHistory->unsaved();
    const bool ready = assistantEnabled && meetingConnected && !requestInFlight && !historyPending;
    ui->sendButton->setEnabled(ready);
    ui->promptTextEdit->setEnabled(assistantEnabled && !requestInFlight && !historyPending);
    ui->recapButton->setEnabled(ready);
    ui->analysisButton->setEnabled(ready);
    ui->questionsButton->setEnabled(ready);
    ui->stageSummaryButton->setEnabled(assistantEnabled && meetingConnected);
    if (summaryDialog) summaryDialog->setContext(meetingConnected,roomId,meetingSessionId,assistantEnabled && serverManaged && canSummarize,requestInFlight || historyPending);
    savePrivateHistory->setEnabled(!requestInFlight && !historyPending && meetingConnected);
    restorePrivateButton->setEnabled(meetingConnected && !requestInFlight && !historyPending);
    earlierPrivateButton->setEnabled(restorePrivateButton->isEnabled() && privateHistory->hasEarlier());
    retryPrivateButton->setEnabled(meetingConnected && !requestInFlight && !privateHistory->busy() && privateHistory->unsaved());
    retryPrivateButton->setVisible(privateHistory->unsaved()&&!privateHistory->busy());

    if (!assistantEnabled) {
        ui->assistantHintLabel->setText(QStringLiteral("AI 助手未启用，请检查 smartmeet.ini 的 [ai] 配置。"));
    } else {
        ui->assistantHintLabel->setText(QStringLiteral("只读查询本场聊天/转写。会议事实附来源，助手分析不等于会议结论；所选记录与问题会发给配置的大模型。问答不广播，勾选后可私有保存。"));
    }

    ui->statusLabel->setText(requestInFlight
                                 ? QStringLiteral("状态：AI 正在思考中，请稍等…")
                                 : meetingConnected ? QStringLiteral("状态：就绪 | 短期记忆最近 %1 条消息").arg(historyMessageLimit) : QStringLiteral("状态：请先登录并加入会议"));
    ui->clearButton->setText(requestInFlight || historyPending ? QStringLiteral("取消并新建对话") : QStringLiteral("新对话"));
}

bool AiAssistantDialog::submitPrompt(const QString &prompt)
{
    const QString cleanPrompt = prompt.trimmed();
    if (cleanPrompt.isEmpty()) {
        ui->statusLabel->setText(QStringLiteral("状态：请先输入问题"));
        return false;
    }
    if (!assistantEnabled || (!serverManaged && buildAssistantUrl().isEmpty())) {
        appendTranscript(assistantName, QStringLiteral("AI 服务未启用，请检查 smartmeet.ini 的 [ai] 配置。"));
        updateUiState();
        return false;
    }
    if (requestInFlight) {
        appendTranscript(assistantName, QStringLiteral("上一条问题还在思考中，先等等我呀。"));
        return false;
    }
    if (privateHistory->busy() || privateHistory->unsaved()) {
        ui->statusLabel->setText(QStringLiteral("请先等待历史请求、重试保存，或点击新对话放弃本机待保存内容。"));
        return false;
    }

    appendTranscript(QStringLiteral("我"), cleanPrompt);

    if (serverManaged) {
        if (!meetingConnected || meetingSessionId.isEmpty()) {
            appendTranscript(assistantName,QStringLiteral("请先登录并加入会议后再使用服务器 AI 助手。"));
            return false;
        }
        QJsonArray history;
        for (const auto& turn : historyTurns) history.append(QJsonObject{{"role",turn.role},{"content",turn.content}});
        serverRequestId = QUuid::createUuid().toString(QUuid::Id128);
        queuedPrompt = cleanPrompt;
        requestInFlight = true;
        setPendingTranscript(assistantName,QStringLiteral("服务器正在处理，会议问题将先查询获准访问的记录…"));
        ui->promptTextEdit->clear();
        updateUiState();
        const QString expected = serverRequestId;
        QTimer::singleShot(200000,this,[this,expected]{
            if (serverRequestId != expected) return;
            const QString failedPrompt=queuedPrompt;
            cancelCurrent();
            resolvePendingTranscript(assistantName,QStringLiteral("服务器响应超时，基础会议可继续；问题已保留，可手动重新发送。"));
            if(meetingConnected&&ui->promptTextEdit->toPlainText().trimmed().isEmpty())ui->promptTextEdit->setPlainText(failedPrompt);
            updateUiState();
        });
        emit requestServerAnswer(QJsonObject{{"type","ai_request"},{"request_id",serverRequestId},{"room",roomId},{"session_id",meetingSessionId},{"thread_id",threadId},{"mode","meeting"},{"message",cleanPrompt},{"history",history}});
        return true;
    }

    {
        const QUrl service(buildAssistantUrl());
        const bool local = service.host() == "127.0.0.1" || service.host() == "localhost" || service.host() == "::1";
        if (!meetingConnected || meetingSessionId.isEmpty() || !local || service.scheme() != "http" || !service.userInfo().isEmpty() || service.hasQuery() || service.hasFragment()) {
            appendTranscript(assistantName,QStringLiteral("会议助手需要先入会，且当前只支持本机 HTTP AI 服务。"));
            return false;
        }
        requestInFlight = true;
        queuedPrompt = cleanPrompt;
        accessRequestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString expected = accessRequestId;
        setPendingTranscript(assistantName,QStringLiteral("正在申请本场只读权限，随后查询记录并整理回答…"));
        ui->promptTextEdit->clear();
        updateUiState();
        QTimer::singleShot(10000,this,[this,expected]{
            if (accessRequestId != expected) return;
            cancelCurrent();
            resolvePendingTranscript(assistantName,QStringLiteral("申请会议记录权限超时，请检查业务服务版本和连接。"));
            updateUiState();
        });
        emit requestMeetingAccess(accessRequestId);
        return true;
    }
}

bool AiAssistantDialog::postPrompt(const QString& cleanPrompt, const QString& token)
{
    QUrl address(buildAssistantUrl());
    address.setPath("/meeting-agent");

    QNetworkRequest request{address};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);

    QJsonArray historyArray;
    for (const auto &turn : historyTurns) {
        QJsonObject item;
        item[QStringLiteral("role")] = turn.role;
        item[QStringLiteral("content")] = turn.content;
        historyArray.push_back(item);
    }

    const QJsonObject payload{{"message",cleanPrompt},{"access_token",token},{"thread_id",threadId},{"history",historyArray}};

    QNetworkReply *reply = networkManager->post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    if (!reply) {
        requestInFlight = false;
        appendTranscript(assistantName, QStringLiteral("AI 请求创建失败。"));
        updateUiState();
        return false;
    }
    activeReply = reply;

    requestInFlight = true;
    ui->promptTextEdit->clear();
    setPendingTranscript(assistantName,QStringLiteral("正在查询本场记录、整理依据并思考回答…"));
    updateUiState();

    auto *timeoutTimer = new QTimer(reply);
    timeoutTimer->setSingleShot(true);
    connect(timeoutTimer, &QTimer::timeout, reply, [reply]() {
        reply->setProperty("timedOut", true);
        reply->abort();
    });
    timeoutTimer->start(timeoutMs);

    connect(reply, &QNetworkReply::finished, this, [this, reply, cleanPrompt]() {
        activeReply = nullptr;
        const bool timedOut = reply->property("timedOut").toBool();
        const QByteArray body = reply->readAll();
        requestInFlight = false;
        updateUiState();

        if (reply->error() != QNetworkReply::NoError) {
            {
                const QString code = QJsonDocument::fromJson(body).object().value("detail").toString();
                QString reason = QStringLiteral("请检查 AI 服务与大模型的工具调用能力");
                if (reply->error() == QNetworkReply::ConnectionRefusedError) reason = QStringLiteral("本机 AI 问答服务（18080）未启动；18081 仅负责共享转写。请单独运行 pythonAiService/run-local.ps1");
                else if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404) reason = QStringLiteral("AI 服务尚未加载会议接口，请重启 18080 服务");
                else if (code == "meeting_access_expired") reason = QStringLiteral("本场访问权限已失效，请确认仍在会议中后重试");
                else if (code == "agent_llm_unavailable") reason = QStringLiteral("会议助手需要可用的大模型，请检查 llm 配置和 provider_mode");
                else if (code == "agent_llm_auth_failed") reason = QStringLiteral("大模型供应商认证失败（401），请更新 pythonAiService/ai_service.ini 中的 API Key 并重启 18080 服务；换模型不能解决密钥无效");
                else if (code == "agent_llm_balance_insufficient") reason = QStringLiteral("大模型账户余额不足（402），请检查供应商控制台；不是会议或转写服务故障");
                else if (code == "agent_llm_access_denied") reason = QStringLiteral("供应商拒绝访问，请检查密钥权限和模型使用权限");
                else if (code == "agent_llm_model_unavailable") reason = QStringLiteral("供应商未提供所配置的模型或接口，请核对 llm 的 model 和 base_url");
                else if (code == "agent_llm_request_invalid") reason = QStringLiteral("供应商不接受当前模型调用参数，请检查模型的工具调用支持与配置");
                else if (code == "agent_llm_rate_limited") reason = QStringLiteral("大模型供应商限流（429），请稍后再试");
                else if (code == "agent_tool_not_used") reason = QStringLiteral("模型未执行会议记录查询，本次未读取记录，不能据此认定会议没有记录；请重试或检查模型工具调用配置");
                else if (code == "agent_timeout") reason = QStringLiteral("查询已超时，可缩小问题范围后重试");
                else if (code == "agent_busy") reason = QStringLiteral("会议助手当前繁忙，请稍后重试");
                if (timedOut) reason = QStringLiteral("本次查询超时，请缩小问题范围后重试");
                resolvePendingTranscript(assistantName,QStringLiteral("会议助手未完成：%1。不会回退为固定答案，也不会广播提问。").arg(reason));
                reply->deleteLater();
                return;
            }
        }

        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            resolvePendingTranscript(currentPendingSpeaker(), QStringLiteral("我收到了异常返回，暂时没法正确组织回答。"));
            reply->deleteLater();
            return;
        }

        const QJsonObject obj = doc.object();
        displayAnswer(obj,cleanPrompt);
        reply->deleteLater();
    });

    return true;
}

void AiAssistantDialog::displayAnswer(const QJsonObject& obj, const QString& cleanPrompt)
{
        if (!meetingConnected || obj.value("thread_id").toString() != threadId) {
            resolvePendingTranscript(assistantName,QStringLiteral("会话已变化，本次旧回答不再显示。"));
            return;
        }
        const QString answer = obj.value(QStringLiteral("answer")).toString().trimmed();
        const QString provider = obj.value(QStringLiteral("provider")).toString().trimmed();
        const QString model = obj.value(QStringLiteral("model")).toString().trimmed();
        const QString speaker = (provider.isEmpty() && model.isEmpty())
                                    ? assistantName
                                    : QStringLiteral("%1 (%2/%3)")
                                          .arg(assistantName,
                                               provider.isEmpty() ? QStringLiteral("local") : provider,
                                               model.isEmpty() ? QStringLiteral("default") : model);
        QString finalAnswer = answer.isEmpty()
                                        ? QStringLiteral("这次我没拿到有效回答，你可以换个问法再试试。")
                                        : answer;
        QString detailId;
        QString archivedAnswer = finalAnswer;
        {
            detailId = QUuid::createUuid().toString(QUuid::Id128);
            AnswerDetails details;
            const QString status = obj.value("answer_status").toString();
            if (status == "answered") details.status = QStringLiteral("已回答 · 引用编号已核对（不代表语义事实全部验证）");
            else if (status == "insufficient_evidence") details.status = QStringLiteral("证据不足 · 不作为确定的会议结论");
            else if (status == "invalid_citations" || status == "invalid_response") details.status = QStringLiteral("未完成 · 原因：%1 · 不进入记忆或自动保存").arg(obj.value("validation").toObject().value("failure_code").toString());
            else details.status = QStringLiteral("服务未提供校验状态 · 请核对来源；本次不自动保存");
            const auto validation=obj.value("validation").toObject();
            details.tools += QStringLiteral("<p>记录读取 %1 ms · 模型 %2 ms · 请求 %3 轮</p>").arg(validation.value("retrieval_ms").toInt()).arg(validation.value("model_ms").toInt()).arg(validation.value("model_rounds").toInt());
            QStringList coverage;
            for (const auto& value : obj.value("coverage").toArray()) {
                const auto item = value.toObject();
                coverage.append(QStringLiteral("%1：已读 %2 / 快照 %3 条%4%5")
                    .arg(item.value("source").toString() == "chat" ? QStringLiteral("聊天") : QStringLiteral("转写"))
                    .arg(item.value("read_records").toInteger()).arg(item.value("through_seq").toInteger())
                    .arg(item.value("text_complete").toBool() ? QStringLiteral("（库内记录已覆盖）") : QStringLiteral("（部分覆盖或正文截断）"))
                    .arg(item.value("gap_records").toInt() > 0 ? QStringLiteral("，含录音缺口") : QString()));
            }
            details.coverage = coverage.join('\n');
            if (!coverage.isEmpty()) archivedAnswer += QStringLiteral("\n\n检索范围（不代表全部实际发言）：\n")+details.coverage;
            QStringList traces;
            for (const auto& value : obj.value("steps").toArray()) {
                const QJsonObject step = value.toObject();
                traces.append(QStringLiteral("查询%1：%2（%3 条）").arg(step.value("source").toString() == "chat" ? QStringLiteral("聊天") : QStringLiteral("转写"),step.value("status").toString() == "succeeded" ? QStringLiteral("成功") : QStringLiteral("失败")).arg(step.value("records").toInt()));
                if (step.value("records").toInt() > 0) traces.last() += QStringLiteral("；查询序号 %1–%2 / 快照 %3 条%4%5").arg(step.value("after_seq").toInteger()+1).arg(step.value("next_seq").toInteger()).arg(step.value("through_seq").toInteger()).arg(step.value("has_earlier").toBool() ? QStringLiteral("，该页之前还有记录") : QString()).arg(step.value("has_more").toBool() ? QStringLiteral("，该页之后还有记录") : QString());
            }
            answerDetails[detailId].tools = plainHtml(traces.join('\n'));
            for (const auto& value : obj.value("sources").toArray()) {
                const QJsonObject source = value.toObject();
                const QString identity = source.value("id").toString();
                if (!QRegularExpression("^[CT][1-9][0-9]*$").match(identity).hasMatch()) continue;
                const QString text = QStringLiteral("[%1] %2 · %3\n%4%5").arg(identity,source.value("user").toString(),QDateTime::fromMSecsSinceEpoch(source.value("time_ms").toVariant().toLongLong()).toString("HH:mm:ss"),source.value("text").toString(),source.value("truncated").toBool() ? QStringLiteral("（片段已截断）") : QString());
                archivedAnswer += "\n\n"+text;
                answerDetails[detailId].sources += QStringLiteral("<p><a name=\"%1-%2\"></a>%3</p>").arg(detailId,identity,plainHtml(text));
            }
            answerDetails[detailId].status = details.status;
            answerDetails[detailId].coverage = details.coverage;
        }

        const bool eligible = obj.value("ok").toBool() && obj.value("answer_status").toString() == "answered" && obj.value("memory_eligible").toBool() && obj.value("validation").toObject().value("citation_status").toString() == "valid";
        if (eligible) {
            rememberTurn(QStringLiteral("user"), cleanPrompt);
            rememberTurn(QStringLiteral("assistant"), finalAnswer);
        }
        resolvePendingTranscript(speaker,finalAnswer,true,detailId);
        if (eligible && savePrivateHistory->isChecked() && !answer.isEmpty()) privateHistory->save(threadId,cleanPrompt,archivedAnswer,provider,model);
}

QString AiAssistantDialog::renderAnswerDetails(const QString& identity) const
{
    const auto& details = answerDetails[identity];
    QString html = QStringLiteral("<p style=\"color:#e8c788\">%1</p>").arg(plainHtml(details.status));
    if (!details.coverage.isEmpty()) html += QStringLiteral("<p style=\"color:#a7bbd8\">%1<br>范围仅指已保存记录，不保证 ASR 准确或语音无遗漏。</p>").arg(plainHtml(details.coverage));
    if (!details.sources.isEmpty()) html += QStringLiteral("<p><a href=\"assistant-detail:%1/sources\">%2来源引用</a></p>").arg(identity,details.showSources ? QStringLiteral("收起 ") : QStringLiteral("展开 "));
    if (details.showSources) html += details.sources;
    if (!details.tools.isEmpty()) html += QStringLiteral("<p><a href=\"assistant-detail:%1/tools\">%2执行详情</a></p>").arg(identity,details.showTools ? QStringLiteral("收起 ") : QStringLiteral("展开 "));
    if (details.showTools) html += QStringLiteral("<p>%1</p>").arg(details.tools);
    return html;
}
