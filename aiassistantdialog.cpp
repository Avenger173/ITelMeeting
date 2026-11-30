#include "aiassistantdialog.h"
#include "ui_aiassistantdialog.h"

#include <QDateTime>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QScrollBar>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QUuid>

AiAssistantDialog::AiAssistantDialog(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::AiAssistantDialog)
    , networkManager(new QNetworkAccessManager(this))
{
    ui->setupUi(this);
    setWindowTitle(QStringLiteral("AI助手"));
    setModal(false);
    setMinimumSize(680, 560);

    ui->promptTextEdit->installEventFilter(this);
    ui->modeComboBox->setItemData(0, QStringLiteral("general"));
    ui->modeComboBox->setItemData(1, QStringLiteral("project"));
    ui->modeComboBox->addItem(QStringLiteral("会议助手（只读）"),QStringLiteral("meeting"));
    threadId = QUuid::createUuid().toString(QUuid::Id128);

    {
        QSettings settings(QStringLiteral("SmartMeet"), QStringLiteral("SmartMeet"));
        const QString savedMode = settings.value(QStringLiteral("ai/mode"), QStringLiteral("general")).toString();
        const int idx = ui->modeComboBox->findData(savedMode);
        ui->modeComboBox->setCurrentIndex(idx >= 0 ? idx : 0);
    }

    connect(ui->sendButton, &QPushButton::clicked, this, &AiAssistantDialog::onSendClicked, Qt::UniqueConnection);
    connect(ui->clearButton, &QPushButton::clicked, this, &AiAssistantDialog::onClearClicked, Qt::UniqueConnection);
    connect(ui->modeComboBox, &QComboBox::currentIndexChanged, this, [this](int) {
        cancelCurrent();
        threadId = QUuid::createUuid().toString(QUuid::Id128);
        QSettings settings(QStringLiteral("SmartMeet"), QStringLiteral("SmartMeet"));
        settings.setValue(QStringLiteral("ai/mode"), currentAssistantMode());
        historyTurns.clear();
        transcriptLines.clear();
        pendingTranscriptIndex = -1;
        pendingSpeaker.clear();
        appendTranscript(QStringLiteral("系统"), QStringLiteral("助手模式已切换，短期记忆已重置。"));
        updateUiState();
    });

    appendTranscript(QStringLiteral("系统"), QStringLiteral("欢迎使用 AI 助手。这里的问答仅当前客户端可见，不会广播到房间。"));
    updateUiState();
}

AiAssistantDialog::~AiAssistantDialog()
{
    if (activeReply) { activeReply->disconnect(this); activeReply->abort(); }
    delete ui;
}

void AiAssistantDialog::cancelCurrent()
{
    accessRequestId.clear();
    queuedPrompt.clear();
    if (activeReply) { activeReply->disconnect(this); activeReply->abort(); activeReply->deleteLater(); activeReply = nullptr; }
    requestInFlight = false;
    emit revokeMeetingAccess();
}

void AiAssistantDialog::setMeetingContext(bool connected, const QString& session)
{
    if (meetingConnected != connected || meetingSessionId != session) onClearClicked();
    meetingConnected = connected;
    meetingSessionId = session;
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
    if (activeProfile != profile || roomId != roomIdValue || userId != userIdValue || streamId != streamIdValue) onClearClicked();
    activeProfile = profile;
    roomId = roomIdValue;
    userId = userIdValue;
    streamId = streamIdValue;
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
    pendingTranscriptIndex = -1;
    pendingSpeaker.clear();
    appendTranscript(QStringLiteral("系统"), QStringLiteral("问答记录已清空，短期记忆也一起重置了。"));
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

QString AiAssistantDialog::makeTranscriptLine(const QString &speaker, const QString &content) const
{
    return QStringLiteral("[%1] %2: %3")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss")),
             speaker,
             content.trimmed());
}

void AiAssistantDialog::refreshTranscriptView()
{
    ui->historyPlainTextEdit->setPlainText(transcriptLines.join(QLatin1Char('\n')));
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

void AiAssistantDialog::resolvePendingTranscript(const QString &speaker, const QString &content)
{
    if (content.trimmed().isEmpty()) {
        return;
    }

    if (pendingTranscriptIndex >= 0 && pendingTranscriptIndex < transcriptLines.size()) {
        transcriptLines[pendingTranscriptIndex] = makeTranscriptLine(speaker, content);
    } else {
        transcriptLines.append(makeTranscriptLine(speaker, content));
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
    if (base.endsWith(QStringLiteral("/assistant"), Qt::CaseInsensitive)) {
        return base;
    }
    return QStringLiteral("%1/assistant").arg(base);
}

QString AiAssistantDialog::normalizedUrlBase(QString value) const
{
    value = value.trimmed();
    while (value.endsWith(QLatin1Char('/'))) {
        value.chop(1);
    }
    return value;
}

QString AiAssistantDialog::currentAssistantMode() const
{
    if (!ui->modeComboBox) {
        return QStringLiteral("general");
    }
    const QString mode = ui->modeComboBox->currentData().toString().trimmed();
    return mode.isEmpty() ? QStringLiteral("general") : mode;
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
    ui->sendButton->setEnabled(assistantEnabled && !requestInFlight);
    ui->promptTextEdit->setEnabled(assistantEnabled && !requestInFlight);
    ui->modeComboBox->setEnabled(!requestInFlight);

    if (!assistantEnabled) {
        ui->assistantHintLabel->setText(QStringLiteral("AI 助手未启用，请检查 smartmeet.ini 的 [ai] 配置。"));
    } else if (currentAssistantMode() == QStringLiteral("meeting")) {
        ui->assistantHintLabel->setText(QStringLiteral("会议助手：按权限查询本场公开聊天/转写，附来源。所选记录及问题会发给配置的大模型；问答仅本机可见，不写入共享记录。"));
    } else if (currentAssistantMode() == QStringLiteral("project")) {
        ui->assistantHintLabel->setText(
            QStringLiteral("项目助手：优先回答 SmartMeet 的功能、部署和架构问题。"));
    } else {
        ui->assistantHintLabel->setText(
            QStringLiteral("通用助手：普通问题也可以直接问。"));
    }

    ui->statusLabel->setText(requestInFlight
                                 ? QStringLiteral("状态：AI 正在思考中，请稍等…")
                                 : QStringLiteral("状态：就绪 | 短期记忆最近 %1 条消息").arg(historyMessageLimit));
    ui->clearButton->setText(requestInFlight ? QStringLiteral("取消并清空") : QStringLiteral("清空对话"));
}

bool AiAssistantDialog::submitPrompt(const QString &prompt)
{
    const QString cleanPrompt = prompt.trimmed();
    if (cleanPrompt.isEmpty()) {
        ui->statusLabel->setText(QStringLiteral("状态：请先输入问题"));
        return false;
    }
    if (!assistantEnabled || buildAssistantUrl().isEmpty()) {
        appendTranscript(assistantName, QStringLiteral("AI 服务未启用，请检查 smartmeet.ini 的 [ai] 配置。"));
        updateUiState();
        return false;
    }
    if (requestInFlight) {
        appendTranscript(assistantName, QStringLiteral("上一条问题还在思考中，先等等我呀。"));
        return false;
    }

    appendTranscript(QStringLiteral("我"), cleanPrompt);

    if (currentAssistantMode() == QStringLiteral("meeting")) {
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
        setPendingTranscript(assistantName,QStringLiteral("正在申请本场只读权限，随后由模型选择查询记录…"));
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
    return postPrompt(cleanPrompt);
}

bool AiAssistantDialog::postPrompt(const QString& cleanPrompt, const QString& token)
{
    QUrl address(buildAssistantUrl());
    if (!token.isEmpty()) address.setPath("/meeting-agent");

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

    QJsonObject payload;
    payload[QStringLiteral("message")] = cleanPrompt;
    payload[QStringLiteral("room_id")] = roomId;
    payload[QStringLiteral("user_id")] = userId;
    payload[QStringLiteral("stream")] = streamId;
    payload[QStringLiteral("profile")] = activeProfile;
    payload[QStringLiteral("assistant_mode")] = currentAssistantMode();
    payload[QStringLiteral("history")] = historyArray;
    if (!token.isEmpty()) payload = QJsonObject{{"message",cleanPrompt},{"access_token",token},{"thread_id",threadId},{"history",historyArray}};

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
    setPendingTranscript(assistantName,token.isEmpty() ? QStringLiteral("思考中…这题我得认真想一下。") : QStringLiteral("模型正在选择只读工具、查询本场记录并整理来源…"));
    updateUiState();

    auto *timeoutTimer = new QTimer(reply);
    timeoutTimer->setSingleShot(true);
    connect(timeoutTimer, &QTimer::timeout, reply, [reply]() {
        reply->setProperty("timedOut", true);
        reply->abort();
    });
    timeoutTimer->start(timeoutMs);

    connect(reply, &QNetworkReply::finished, this, [this, reply, cleanPrompt, isMeeting = !token.isEmpty()]() {
        activeReply = nullptr;
        const bool timedOut = reply->property("timedOut").toBool();
        const QByteArray body = reply->readAll();
        requestInFlight = false;
        updateUiState();

        if (reply->error() != QNetworkReply::NoError) {
            if (isMeeting) {
                const QString code = QJsonDocument::fromJson(body).object().value("detail").toString();
                QString reason = QStringLiteral("请检查 AI 服务与大模型的工具调用能力");
                if (reply->error() == QNetworkReply::ConnectionRefusedError) reason = QStringLiteral("本机 AI 服务未启动，请先运行 18080 服务");
                else if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404) reason = QStringLiteral("AI 服务尚未加载会议接口，请重启 18080 服务");
                else if (code == "meeting_access_expired") reason = QStringLiteral("本场访问权限已失效，请确认仍在会议中后重试");
                else if (code == "agent_llm_unavailable") reason = QStringLiteral("会议助手需要可用的大模型，请检查 llm 配置和 provider_mode");
                else if (code == "agent_timeout") reason = QStringLiteral("查询已超时，可缩小问题范围后重试");
                else if (code == "agent_busy") reason = QStringLiteral("会议助手当前繁忙，请稍后重试");
                resolvePendingTranscript(assistantName,QStringLiteral("会议助手未完成：%1。没有回退为固定项目答案，也不会广播提问。").arg(reason));
                reply->deleteLater();
                return;
            }
            resolvePendingTranscript(currentPendingSpeaker(),
                                     timedOut
                                         ? QStringLiteral("我这边思考超时了。可以再问一次，或者把 smartmeet.ini 里的 AI 超时再调大一点。")
                                         : QStringLiteral("这次回答失败了：%1").arg(reply->errorString()));
            reply->deleteLater();
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            resolvePendingTranscript(currentPendingSpeaker(), QStringLiteral("我收到了异常返回，暂时没法正确组织回答。"));
            reply->deleteLater();
            return;
        }

        const QJsonObject obj = doc.object();
        if (isMeeting && (!meetingConnected || obj.value("thread_id").toString() != threadId)) {
            resolvePendingTranscript(assistantName,QStringLiteral("会话已变化，本次旧回答不再显示。"));
            reply->deleteLater();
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
        if (isMeeting) {
            QStringList details;
            for (const auto& value : obj.value("steps").toArray()) {
                const QJsonObject step = value.toObject();
                details.append(QStringLiteral("查询%1：%2（%3 条）").arg(step.value("source").toString() == "chat" ? QStringLiteral("聊天") : QStringLiteral("转写"),step.value("status").toString() == "succeeded" ? QStringLiteral("成功") : QStringLiteral("失败")).arg(step.value("records").toInt()));
                if (step.value("records").toInt() > 0) details.last() += QStringLiteral("；序号 %1–%2 / 当前共 %3 条%4").arg(step.value("after_seq").toInteger()+1).arg(step.value("next_seq").toInteger()).arg(step.value("through_seq").toInteger()).arg(step.value("has_more").toBool() ? QStringLiteral("，还有后续记录") : QString());
            }
            if (!details.isEmpty()) finalAnswer += QStringLiteral("\n\n工具执行：\n")+details.join('\n');
            for (const auto& value : obj.value("sources").toArray()) {
                const QJsonObject source = value.toObject();
                finalAnswer += QStringLiteral("\n[%1] %2 · %3\n%4%5").arg(source.value("id").toString(),source.value("user").toString(),QDateTime::fromMSecsSinceEpoch(source.value("time_ms").toVariant().toLongLong()).toString("HH:mm:ss"),source.value("text").toString(),source.value("truncated").toBool() ? QStringLiteral("（片段已截断）") : QString());
            }
        }

        rememberTurn(QStringLiteral("user"), cleanPrompt);
        rememberTurn(QStringLiteral("assistant"), finalAnswer);
        resolvePendingTranscript(speaker, finalAnswer);
        reply->deleteLater();
    });

    return true;
}
