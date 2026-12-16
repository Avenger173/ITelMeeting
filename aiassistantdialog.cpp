#include "aiassistantdialog.h"
#include "ui_aiassistantdialog.h"
#include "meetingsummarydialog.h"
#include "assistanttext.h"
#include "avatarstore.h"
#include "desktopstyle.h"
#include <QAbstractTextDocumentLayout>
#include <QInputMethodEvent>
#include <QStyleHints>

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
QString plainHtml(const QString& text)
{
    return text.toHtmlEscaped().replace('\n',QStringLiteral("<br>"));
}

}

AiAssistantDialog::AiAssistantDialog(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::AiAssistantDialog)
    , networkManager(new QNetworkAccessManager(this))
{
    ui->setupUi(this);
    ui->historyPlainTextEdit->setDocument(new AssistantDocument(ui->historyPlainTextEdit));
    ui->historyPlainTextEdit->setMinimumHeight(40);
    ui->historyPlainTextEdit->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);
    ui->titleLabel->setProperty("role","heading");
    for (auto* label : {ui->subtitleLabel,ui->statusLabel,ui->assistantHintLabel,ui->privateHistoryStatus}) {
        label->setTextFormat(Qt::PlainText);
        label->setProperty("role","hint");
    }
    ui->privatePanel->setProperty("role","sheet");
    ui->sendButton->setProperty("role","primary");
    ui->cancelButton->setProperty("role","danger");
    ui->stageSummaryButton->setProperty("role","link");
    for (auto* shortcut : {ui->recapButton,ui->analysisButton,ui->questionsButton}) {
        shortcut->setProperty("role","outline");
        shortcut->setToolTip("只填入问题，确认后再发送");
    }
    ui->verticalLayout->setStretch(ui->verticalLayout->indexOf(ui->historyPlainTextEdit),1);
    DesktopStyle::setupReadingPane(this,QSize(700,720));
    connect(QGuiApplication::styleHints(),&QStyleHints::colorSchemeChanged,this,[this] {
        auto* scroll = ui->historyPlainTextEdit->verticalScrollBar();
        const int previous = scroll->value();
        refreshTranscriptView();
        scroll->setValue(previous);
    });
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
    setModal(false);
    connect(ui->promptTextEdit->document()->documentLayout(),&QAbstractTextDocumentLayout::documentSizeChanged,
            this,&AiAssistantDialog::resizePrompt);
    resizePrompt();
    connect(ui->quickToggle,&QPushButton::toggled,ui->quickPrompts,&QWidget::setVisible);
    ui->quickToggle->setChecked(true);

    ui->promptTextEdit->installEventFilter(this);
    threadId = QUuid::createUuid().toString(QUuid::Id128);
    connect(ui->recapButton,&QPushButton::clicked,this,[this]{ openWithPrompt(QStringLiteral("请总结最近的会议讨论，概括各个主题及已明确的结论；不要把待讨论问题当成结论。")); });
    connect(ui->analysisButton,&QPushButton::clicked,this,[this]{ openWithPrompt(QStringLiteral("请围绕刚刚讨论的各个主要问题，逐项给出你的判断、理由、限制条件和具体建议。请重点分析，不要只重复转写；标明这是助手分析，不是会议结论。涉及比例或预测时，没有可靠依据就明确不能定量。")); });
    connect(ui->questionsButton,&QPushButton::clicked,this,[this]{ openWithPrompt(QStringLiteral("请根据本场记录，列出还未解决的问题、缺失的依据和下一步应确认的事项；不要编造负责人或期限。")); });
    ui->stageSummaryButton->setToolTip("查看各场会议记录，不把旧记录带入当前问答");
    connect(ui->stageSummaryButton,&QPushButton::clicked,this,&AiAssistantDialog::openArchiveRequested);

    privateHistory = new PrivateAssistantClient(this);
    savePrivateHistory = ui->savePrivateHistory;
    restorePrivateButton = ui->restorePrivateButton;
    earlierPrivateButton = ui->earlierPrivateButton;
    retryPrivateButton = ui->retryPrivateButton;
    privateHistoryStatus = ui->privateHistoryStatus;
    savePrivateHistory->setToolTip("默认关闭，不补存之前的回答；取消勾选不会删除已提交的数据。");
    restorePrivateButton->setToolTip("仅恢复本人在当前场次最近保存的一段对话");
    earlierPrivateButton->setToolTip("查看当前对话的上一页，不会带入另一场会议");
    retryPrivateButton->setToolTip("仅重试上传本轮回答，不再次向模型提问");
    privateHistoryStatus->setText("新对话只清空本机，不会删除已保存的问答。");
    ui->privatePanel->hide();
    connect(ui->privateSettingsButton,&QPushButton::toggled,ui->privatePanel,&QWidget::setVisible);
    connect(ui->privateSettingsButton,&QPushButton::toggled,this,[this](bool open) {
        ui->privateSettingsButton->setText(open ? "返回提问" : "对话设置");
        ui->assistantHintLabel->setVisible(!open);
        ui->promptTextEdit->setVisible(!open);
        ui->quickToggle->setVisible(!open);
        ui->statusLabel->setVisible(!open);
        if (open) ui->quickToggle->setChecked(false);
        else {
            if (transcriptLines.isEmpty() && ui->promptTextEdit->toPlainText().isEmpty()) ui->quickToggle->setChecked(true);
            ui->promptTextEdit->setFocus();
        }
        updateUiState();
    });
    connect(ui->quickToggle,&QPushButton::toggled,this,[this](bool open) {
        if (open) ui->privateSettingsButton->setChecked(false);
    });
    connect(savePrivateHistory,&QCheckBox::toggled,this,&AiAssistantDialog::updateUiState);
    connect(ui->cancelButton,&QPushButton::clicked,this,[this] {
        if (!requestInFlight) return;
        const QString question = queuedPrompt;
        cancelCurrent();
        if (!question.isEmpty()) {
            resolvePendingTranscript(assistantName,"已停止等待。本轮不保存，也不进入对话记忆。");
            restorePrompt(question);
        }
        updateUiState();
    });
    auto* waiting = new QTimer(this);
    waiting->setInterval(1000);
    connect(waiting,&QTimer::timeout,this,[this] {
        if (requestInFlight) ui->statusLabel->setText(QString("已等待 %1 秒").arg(requestElapsed.elapsed()/1000));
    });
    waiting->start();
    connect(privateHistory,&PrivateAssistantClient::sendRequest,this,&AiAssistantDialog::sendPrivateRequest);
    connect(privateHistory,&PrivateAssistantClient::changed,this,[this] {
        if (privateHistory->unsaved() && !privateHistory->busy()) ui->privateSettingsButton->setChecked(true);
        updateUiState();
    });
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

        for (const auto& value : turns) {
            const QJsonObject turn = value.toObject();
            const QString question = turn.value("question").toString();
            const QString answer = AssistantText::normalize(turn.value("answer").toString());
            const QString time = QDateTime::fromMSecsSinceEpoch(turn.value("ts").toInteger()).toString("MM-dd HH:mm:ss");
            restored.append(QStringLiteral("<p class='speaker'>%1 我 &nbsp; <span class='meta'>历史 · %2</span></p><p>%3</p>").arg(AvatarStore::instance()->html(ui->historyPlainTextEdit->document(),userId),time.toHtmlEscaped(),plainHtml(question)));
            restored.append(QStringLiteral("<p class='speaker'>%1 会议助手 &nbsp; <span class='meta'>历史回答，未重新核验</span></p>%2").arg(AvatarStore::instance()->html(ui->historyPlainTextEdit->document(),"@assistant"),AssistantText::markdown(answer)));
            if (!earlier) {
                rememberTurn(QStringLiteral("user"),question);
                rememberTurn(QStringLiteral("assistant"),QStringLiteral("历史私有回答（未经本轮查询校验）：")+answer);
            }
        }
        transcriptLines = restored + transcriptLines;
        ui->quickToggle->setChecked(false);
        refreshTranscriptView();
        if (earlier) ui->historyPlainTextEdit->verticalScrollBar()->setValue(0);
    });

    connect(ui->sendButton, &QPushButton::clicked, this, &AiAssistantDialog::onSendClicked, Qt::UniqueConnection);
    connect(ui->clearButton, &QPushButton::clicked, this, [this] {
        if (privateHistory->unsaved() && QMessageBox::question(this,"放弃重试保存？",
            "新对话会清除本机待保存内容。已经提交的记录不能撤回。",QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
        onClearClicked();
    });
    refreshTranscriptView();
    updateUiState();
}

AiAssistantDialog::~AiAssistantDialog()
{
    if (activeReply) { activeReply->disconnect(this); activeReply->abort(); }
    delete ui;
}

void AiAssistantDialog::cancelCurrent()
{
    const bool revoke = requestInFlight;
    if (pendingSummary && summaryDialog) summaryDialog->finishGeneration(QJsonObject{{"type","ai_error"},{"code","operation_cancelled"}});
    pendingSummary = false;
    serverRequestId.clear();
    accessRequestId.clear();
    queuedPrompt.clear();
    if (activeReply) { activeReply->disconnect(this); activeReply->abort(); activeReply->deleteLater(); activeReply = nullptr; }
    requestInFlight = false;
    if (revoke) emit revokeMeetingAccess();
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
        restorePrompt(prompt);
    }
    updateUiState();
}

void AiAssistantDialog::receiveMeetingAccess(const QJsonObject& response)
{
    if (accessRequestId.isEmpty() || response.value("request_id").toString() != accessRequestId) return;
    accessRequestId.clear();
    const QString prompt = queuedPrompt;
    if (!meetingConnected || response.value("type").toString() != "agent_grant" || response.value("session_id").toString() != meetingSessionId || response.value("room").toString() != roomId || response.value("user").toString() != userId || response.value("token").toString().size() != 52) {
        requestInFlight = false;
        queuedPrompt.clear();
        restorePrompt(prompt);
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
    requestElapsed.restart();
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
        ui->privateSettingsButton->setChecked(false);
        ui->quickToggle->setChecked(false);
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

void AiAssistantDialog::resizePrompt()
{
    auto* edit = ui->promptTextEdit;
    const int line = edit->fontMetrics().lineSpacing();
    const int height = qCeil(edit->document()->size().height());
    if (height > line*2+8 && this->height()<480) ui->quickToggle->setChecked(false);
    edit->setFixedHeight(qBound(line*2+8,height,line*5+8)+18);
}

void AiAssistantDialog::restorePrompt(const QString& text)
{
    if (meetingConnected && ui->promptTextEdit->toPlainText().trimmed().isEmpty())
        ui->promptTextEdit->setPlainText(text);
}

bool AiAssistantDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == ui->promptTextEdit && event->type() == QEvent::InputMethod)
        composing = !static_cast<QInputMethodEvent*>(event)->preeditString().isEmpty();
    if (watched == ui->promptTextEdit && event->type() == QEvent::FocusOut) composing = false;
    if (watched == ui->promptTextEdit && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (composing || keyEvent->isAutoRepeat()) return true;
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
    privateHistory->resetThread();
    ui->promptTextEdit->clear();
    ui->privateSettingsButton->setChecked(false);
    ui->quickToggle->setChecked(true);
    threadId = QUuid::createUuid().toString(QUuid::Id128);
    historyTurns.clear();
    transcriptLines.clear();
    answerDetails.clear();
    pendingTranscriptIndex = -1;
    pendingSpeaker.clear();
    refreshTranscriptView();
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
    return QStringLiteral("<p class='speaker'>%4 %2 &nbsp; <span class='meta'>%1</span></p>%3")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss")),
             speaker.toHtmlEscaped(),
             markdown ? AssistantText::markdown(content.trimmed()) : "<p>" + plainHtml(content.trimmed()) + "</p>",avatar);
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
    if (transcriptLines.isEmpty()) {
        html = QStringLiteral("<h2>想了解这场会议的哪一部分？</h2>"
                              "<p>试着问：刚才确定了哪些任务，还有什么需要核实？</p>"
                              "<p class='meta'>可以点击引用编号核对发言。助手的建议不是会议结论。</p>");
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
    auto* scroll = ui->historyPlainTextEdit->verticalScrollBar();
    const int position = scroll->value();
    refreshTranscriptView();
    if (scroll->maximum()-position > scroll->pageStep()/2) scroll->setValue(position);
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

    earlierPrivateButton->setVisible(privateHistory->hasEarlier());
    ui->subtitleLabel->setText(QString("%1 · 仅自己可见 · %2")
        .arg(meetingConnected ? "本场 " + roomId : QStringLiteral("未入会"),
             savePrivateHistory->isChecked() ? "保存后续有效问答" : "不自动保存"));
    ui->assistantHintLabel->setText(assistantEnabled ? "问题和选取的本场记录将发送给配置的大模型，不会发到群聊。" : "会议助手未启用，请检查客户端配置。");
    ui->clearButton->setEnabled(!requestInFlight && !privateHistory->busy());
    ui->clearButton->setToolTip("只重置本机对话，不删除已保存的问答");
    ui->cancelButton->setVisible(requestInFlight);
    ui->privateSettingsButton->setEnabled(!requestInFlight);
    ui->sendButton->setVisible(!requestInFlight && !ui->privateSettingsButton->isChecked());
    ui->statusLabel->setText(!meetingConnected ? "请先加入会议" : requestInFlight ?
        QString("已等待 %1 秒").arg(requestElapsed.elapsed()/1000) :
        privateHistory->busy() ? "正在同步私有记录…" : privateHistory->unsaved() ? "待保存，见对话设置" :
        QString("短期记忆 · 最近 %1 条").arg(historyMessageLimit));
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

    ui->quickToggle->setChecked(false);
    ui->privateSettingsButton->setChecked(false);
    requestElapsed.restart();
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
            restorePrompt(failedPrompt);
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
            const auto question = queuedPrompt;
            cancelCurrent();
            restorePrompt(question);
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
        queuedPrompt.clear();
        restorePrompt(cleanPrompt);
        resolvePendingTranscript(assistantName, QStringLiteral("AI 请求创建失败。"));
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
        queuedPrompt.clear();
        const bool timedOut = reply->property("timedOut").toBool();
        const QByteArray body = reply->readAll();
        requestInFlight = false;
        updateUiState();

        if (reply->error() != QNetworkReply::NoError) {
            restorePrompt(cleanPrompt);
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
            restorePrompt(cleanPrompt);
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
        if (!obj.value("ok").toBool() || obj.value("answer_status").toString().startsWith("invalid_") || obj.value("answer").toString().trimmed().isEmpty())
            restorePrompt(cleanPrompt);
        const QString answer = obj.value(QStringLiteral("answer")).toString().trimmed();
        const QString provider = obj.value(QStringLiteral("provider")).toString().trimmed();
        const QString model = obj.value(QStringLiteral("model")).toString().trimmed();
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
            const auto modelLabel = QStringList{provider,model}.filter(QRegularExpression(".+")).join(" / ");
            if (!modelLabel.isEmpty()) details.tools.prepend("<p>"+plainHtml(modelLabel)+"</p>");
            answerDetails[detailId].tools = details.tools + plainHtml(traces.join('\n'));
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
        resolvePendingTranscript(assistantName,finalAnswer,true,detailId);
        if (eligible && savePrivateHistory->isChecked() && !answer.isEmpty()) privateHistory->save(threadId,cleanPrompt,archivedAnswer,provider,model);
}

QString AiAssistantDialog::renderAnswerDetails(const QString& identity) const
{
    const auto& details = answerDetails[identity];
    QString html = QStringLiteral("<p class='meta'>%1</p>").arg(plainHtml(details.status));
    if (!details.coverage.isEmpty()) html += QStringLiteral("<p class='meta'>%1<br>仅统计已保存的记录，转写可能遗漏或识别有误。</p>").arg(plainHtml(details.coverage));
    html += "<p>";
    if (!details.sources.isEmpty()) html += QStringLiteral("<a href='assistant-detail:%1/sources'>%2来源引用</a> &nbsp; ").arg(identity,details.showSources ? "收起" : "展开");
    if (!details.tools.isEmpty()) html += QStringLiteral("<a href='assistant-detail:%1/tools'>%2执行详情</a>").arg(identity,details.showTools ? "收起" : "展开");
    html += "</p>";
    if (details.showSources) html += details.sources;
    if (details.showTools) html += details.tools;
    return html;
}
