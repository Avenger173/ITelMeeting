#include "../../aiassistantdialog.h"
#include "../../localvisionservice.h"
#include "../../meetingsummarydialog.h"
#include "../../meetingminutesdialog.h"
#include <QPlainTextEdit>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QFile>
#include <QTabWidget>
#include <QDir>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QComboBox>
#include <QCheckBox>
#include <QTextBrowser>
#include <QTextEdit>
#include <QSettings>
#include <QPushButton>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QJsonArray>
#include <QBuffer>
#include <QImage>
#include <QListWidget>
#include <QtTest>

class AgentDialogTest : public QObject {
    Q_OBJECT
private:
    QVariant savedMode;
    bool modeExisted = false;
    void configure(AiAssistantDialog& dialog, int port) {
        dialog.configureAssistant(true,QString("http://127.0.0.1:%1").arg(port),"AI",10000);
        dialog.setSessionContext("local","room","alice","room_alice");
        dialog.setMeetingContext(true,"session");
    }
    void ask(AiAssistantDialog& dialog) {
        auto* prompt = dialog.findChild<QTextEdit*>("promptTextEdit");
        QVERIFY(prompt);
        prompt->setPlainText(QStringLiteral("明天安排什么？"));
        QVERIFY(QMetaObject::invokeMethod(&dialog,"onSendClicked"));
    }
    QJsonObject grant(const QSignalSpy& requests) {
        return {{"type","agent_grant"},{"request_id",requests.last().first().toString()},{"room","room"},{"user","alice"},{"session_id","session"},{"token",QString(52,'A')}};
    }
    QJsonObject savedSummary() {
        const QJsonObject point{{"text","shared-only-record"},{"refs",QJsonArray{"C1"}}};
        return {{"id",1},{"ts",1000},{"actor_user","alice"},{"provider","fixture"},{"model","fixture"},
                {"summary",QJsonObject{{"topics",QJsonArray{point}},{"progress",QJsonArray{}},{"decisions",QJsonArray{}},{"open_questions",QJsonArray{}}}},
                {"coverage",QJsonArray{QJsonObject{{"source","chat"},{"through_seq",25},{"read_records",20},{"text_complete",false}},QJsonObject{{"source","transcript"},{"through_seq",0},{"read_records",0},{"text_complete",true}}}},
                {"sources",QJsonArray{QJsonObject{{"id","C1"},{"user","alice"},{"time_ms",1},{"text","source <img src='file:///C:/private'>"}}}}};
    }
    QJsonObject savedMinutes(const QJsonObject& document,int revision = 1) {
        return {{"minutes",QJsonObject{{"revision",revision},{"summary_id",1},{"actor_user","alice"},{"ts",1000},{"document",document}}},{"source",savedSummary()}};
    }
    QJsonObject minutesDocument() {
        return {{"title",QStringLiteral("组会纪要")},{"progress",QStringLiteral("已完成基础测试 [C1]")},{"problems",""},{"decisions",""},{"tasks",""},{"open_questions",""}};
    }
private slots:
    void optionalRealVisionProcessLifecycle() {
        if (!qEnvironmentVariableIsSet("SMARTMEET_TEST_VISION")) QSKIP("Set SMARTMEET_TEST_VISION=1 to run the installed local vision runtime check");
        LocalVisionService first, second;
        const QString logs = QCoreApplication::applicationDirPath()+"/vision-runtime-check";
        const QUrl firstAddress = first.start(logs), secondAddress = second.start(logs);
        QVERIFY(firstAddress.isValid() && !firstAddress.isEmpty());
        QVERIFY(secondAddress.isValid() && firstAddress != secondAddress);
        QNetworkAccessManager network;
        auto health = [&](const QUrl& base){
            QUrl endpoint = base;
            endpoint.setPath("/healthz");
            QNetworkRequest request(endpoint);
            request.setTransferTimeout(200);
            auto* reply = network.get(request);
            QSignalSpy finished(reply,&QNetworkReply::finished);
            if (!reply->isFinished()) finished.wait(300);
            const auto response = reply->isOpen() ? QJsonDocument::fromJson(reply->readAll()).object() : QJsonObject();
            if (!reply->isFinished()) reply->abort();
            reply->deleteLater();
            return response;
        };
        QElapsedTimer deadline;
        deadline.start();
        while ((health(firstAddress).value("service").toString() != "smartmeet-ai" || health(secondAddress).value("service").toString() != "smartmeet-ai") && deadline.elapsed() < 15000) QTest::qWait(50);
        QCOMPARE(health(firstAddress).value("service").toString(),QString("smartmeet-ai"));
        QCOMPARE(health(secondAddress).value("service").toString(),QString("smartmeet-ai"));
        QVERIFY(!health(firstAddress).value("llm_ready").toBool());
        QVERIFY(health(firstAddress).value("segment_ready").toBool());
        QImage sample(64,64,QImage::Format_RGB888);
        sample.fill(Qt::black);
        QByteArray encoded;
        QBuffer buffer(&encoded);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(sample.save(&buffer,"JPEG"));
        QUrl segmentAddress = firstAddress;
        segmentAddress.setPath("/segment");
        QNetworkRequest segmentRequest(segmentAddress);
        segmentRequest.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        segmentRequest.setTransferTimeout(5000);
        auto* segmentation = network.post(segmentRequest,QJsonDocument(QJsonObject{{"image_base64",QString::fromLatin1(encoded.toBase64())}}).toJson(QJsonDocument::Compact));
        QSignalSpy segmented(segmentation,&QNetworkReply::finished);
        if (!segmentation->isFinished()) QVERIFY(segmented.wait(6000));
        QCOMPARE(segmentation->error(),QNetworkReply::NoError);
        const auto mask = QJsonDocument::fromJson(segmentation->readAll()).object();
        QCOMPARE(mask.value("width").toInt(),64);
        QVERIFY(!mask.value("mask_png_base64").toString().isEmpty());
        segmentation->deleteLater();
        first.stop();
        QVERIFY(health(firstAddress).isEmpty());
        QVERIFY(health(secondAddress).value("segment_ready").toBool());
        second.stop();
        QVERIFY(health(secondAddress).isEmpty());
    }
    void initTestCase() {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QCoreApplication::applicationDirPath()+"/settings-fixture");
        QSettings settings("SmartMeet","SmartMeet");
        modeExisted = settings.contains("ai/mode");
        savedMode = settings.value("ai/mode");
    }
    void cleanupTestCase() {
        QSettings settings("SmartMeet","SmartMeet");
        if (modeExisted) settings.setValue("ai/mode",savedMode);
        else settings.remove("ai/mode");
    }
    void permissionAndCitationWorkflow_data() {
        QTest::addColumn<bool>("persist");
        QTest::newRow("private-by-default") << false;
        QTest::newRow("explicit-opt-in") << true;
    }
    void permissionAndCitationWorkflow() {
        QFETCH(bool,persist);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QJsonObject received;
        connect(&server,&QTcpServer::newConnection,&server,[&]{
            auto* socket = server.nextPendingConnection();
            auto bytes = QSharedPointer<QByteArray>::create();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket,bytes]{
                bytes->append(socket->readAll());
                const int separator = bytes->indexOf("\r\n\r\n");
                if (separator < 0) return;
                const auto body = bytes->mid(separator+4);
                const auto document = QJsonDocument::fromJson(body);
                if (!document.isObject()) return;
                received = document.object();
                const QByteArray response = QJsonDocument(QJsonObject{{"ok",true},{"answer_status","answered"},{"memory_eligible",true},{"validation",QJsonObject{{"citation_status","valid"}}},{"answer",QStringLiteral("明天汇报进度 [C1]。")},{"thread_id",received.value("thread_id")},{"sources",QJsonArray{QJsonObject{{"id","C1"},{"user","alice"},{"text",QStringLiteral("明天汇报进度")},{"time_ms",1}}}}}).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+QByteArray::number(response.size())+"\r\n\r\n"+response);
                socket->disconnectFromHost();
            });
        });
        AiAssistantDialog dialog;
        configure(dialog,server.serverPort());
        auto* consent = dialog.findChild<QCheckBox*>("savePrivateHistory");
        QVERIFY(consent);
        QVERIFY(!consent->isChecked());
        consent->setChecked(persist);
        QSignalSpy saves(&dialog,&AiAssistantDialog::sendPrivateRequest);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestMeetingAccess);
        ask(dialog);
        QCOMPARE(requests.size(),1);
        dialog.receiveMeetingAccess(grant(requests));
        if (persist) {
            QTRY_COMPARE(saves.size(),1);
            QJsonObject saved = saves.last().first().toJsonObject();
            QCOMPARE(saved.value("type").toString(),QString("assistant_private_save"));
            QCOMPARE(saved.value("question").toString(),QStringLiteral("明天安排什么？"));
            QVERIFY(saved.value("answer").toString().contains("[C1]"));
            QVERIFY(!dialog.findChild<QPushButton*>("sendButton")->isEnabled());
            saved["type"] = "assistant_private_saved";
            dialog.receivePrivateMessage(saved);
        }
        QTRY_VERIFY(dialog.findChild<QPushButton*>("sendButton")->isEnabled());
        QCOMPARE(saves.size(),persist ? 1 : 0);
        QVERIFY(received.contains("access_token"));
        QVERIFY(!received.contains("room_id"));
        QVERIFY(!received.contains("user_id"));
        const QString text = dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText();
        QVERIFY(text.contains("[C1]"));
        QVERIFY(text.contains(QStringLiteral("明天汇报进度")));
    }
    void cancellationAndSessionChangeDiscardPendingWork() {
        AiAssistantDialog dialog;
        configure(dialog,18080);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestMeetingAccess), revoked(&dialog,&AiAssistantDialog::revokeMeetingAccess);
        ask(dialog);
        const auto stale = grant(requests);
        QVERIFY(QMetaObject::invokeMethod(&dialog,"onClearClicked"));
        dialog.receiveMeetingAccess(stale);
        QVERIFY(dialog.findChild<QPushButton*>("sendButton")->isEnabled());
        QVERIFY(revoked.size()>0);
        ask(dialog);
        dialog.setMeetingContext(false,QString());
        const auto count = requests.size();
        ask(dialog);
        QCOMPARE(requests.size(),count);
        QVERIFY(dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText().contains(QStringLiteral("需要先入会")));
    }
    void remoteAiCannotReceiveMeetingCapability() {
        AiAssistantDialog dialog;
        configure(dialog,18080);
        dialog.configureAssistant(true,"http://example.com", "AI",10000);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestMeetingAccess);
        ask(dialog);
        QCOMPARE(requests.size(),0);
    }
    void providerAuthenticationFailureIsActionable() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server,&QTcpServer::newConnection,&server,[&]{
            auto* socket = server.nextPendingConnection();
            auto bytes = QSharedPointer<QByteArray>::create();
            connect(socket,&QTcpSocket::readyRead,socket,[socket,bytes]{
                bytes->append(socket->readAll());
                const int separator = bytes->indexOf("\r\n\r\n");
                if (separator < 0 || !QJsonDocument::fromJson(bytes->mid(separator+4)).isObject()) return;
                const QByteArray response = "{\"detail\":\"agent_llm_auth_failed\",\"provider_debug\":\"never-echo-this-secret\"}";
                socket->write("HTTP/1.1 502 Bad Gateway\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+QByteArray::number(response.size())+"\r\n\r\n"+response);
                socket->disconnectFromHost();
            });
        });
        AiAssistantDialog dialog;
        configure(dialog,server.serverPort());
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestMeetingAccess);
        ask(dialog);
        dialog.receiveMeetingAccess(grant(requests));
        QTRY_VERIFY(dialog.findChild<QPushButton*>("sendButton")->isEnabled());
        const QString message = dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText();
        QVERIFY(message.contains("401"));
        QVERIFY(message.contains("API Key"));
        QVERIFY(!message.contains(QStringLiteral("本机 AI 问答服务（18080）未启动")));
        QVERIFY(!message.contains("never-echo-this-secret"));
    }
    void privateRetryIsIdempotentAndScopeChangesDiscardLateReplies() {
        PrivateAssistantClient client;
        client.setContext(true,"room","session");
        QSignalSpy requests(&client,&PrivateAssistantClient::sendRequest);
        const QString thread(32,'a');
        client.save(thread,"question","answer","provider","model");
        QCOMPARE(requests.size(),1);
        QVERIFY(client.busy());
        QVERIFY(client.unsaved());
        QJsonObject failed = requests.last().first().toJsonObject();
        failed["type"] = "assistant_private_save_error";
        failed["code"] = "storage_unavailable";
        client.receive(failed);
        QVERIFY(!client.busy());
        QVERIFY(client.unsaved());
        client.restore();
        QCOMPARE(requests.size(),1);
        client.retry();
        QCOMPARE(requests.size(),2);
        QJsonObject saved = requests.last().first().toJsonObject();
        QCOMPARE(saved.value("turn_id"),failed.value("turn_id"));
        QVERIFY(saved.value("request_id") != failed.value("request_id"));
        saved["type"] = "assistant_private_saved";
        client.receive(saved);
        QVERIFY(!client.unsaved());
        client.restore();
        QJsonObject stale = requests.last().first().toJsonObject();
        QSignalSpy history(&client,&PrivateAssistantClient::historyReady);
        client.setContext(false,"room","session");
        client.setContext(true,"room","session");
        client.receive(stale);
        QCOMPARE(history.size(),0);
    }
    void serverManagedAnswersDoNotRequireLocalPython() {
        AiAssistantDialog dialog;
        configure(dialog,9);
        dialog.setServerManaged(true);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestServerAnswer);
        QSignalSpy localGrants(&dialog,&AiAssistantDialog::requestMeetingAccess);
        ask(dialog);
        QCOMPARE(requests.size(),1);
        QCOMPARE(localGrants.size(),0);
        QCOMPARE(requests.last().first().toJsonObject().value("mode").toString(),QString("meeting"));
        QJsonObject answer = requests.last().first().toJsonObject();
        QVERIFY(!answer.contains("access_token"));
        answer["type"] = "ai_answer";
        answer["answer"] = "server answer [C1]";
        dialog.receiveServerAnswer(answer);
        QVERIFY(dialog.findChild<QPushButton*>("sendButton")->isEnabled());
        QVERIFY(dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText().contains("server answer"));
        ask(dialog);
        answer = requests.last().first().toJsonObject();
        answer["type"] = "ai_answer";
        answer["answer"] = "stale private answer";
        dialog.setMeetingContext(false,QString());
        dialog.receiveServerAnswer(answer);
        QVERIFY(!dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText().contains("stale private answer"));
    }
    void failedValidationDoesNotSaveOrEnterMemory() {
        AiAssistantDialog dialog;
        configure(dialog,9);
        dialog.setServerManaged(true);
        dialog.findChild<QCheckBox*>("savePrivateHistory")->setChecked(true);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestServerAnswer);
        QSignalSpy saves(&dialog,&AiAssistantDialog::sendPrivateRequest);
        ask(dialog);
        QJsonObject answer = requests.last().first().toJsonObject();
        answer["type"] = "ai_answer";
        answer["ok"] = false;
        answer["answer_status"] = "invalid_citations";
        answer["memory_eligible"] = false;
        answer["answer"] = QStringLiteral("本次引用校验失败。");
        dialog.receiveServerAnswer(answer);
        QCOMPARE(saves.size(),0);
        QVERIFY(dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText().contains(QStringLiteral("不进入记忆")));
        ask(dialog);
        QVERIFY(requests.last().first().toJsonObject().value("history").toArray().isEmpty());
    }
    void oneAssistantIgnoresOldModeAndQuickPromptsDoNotAutoSend() {
        QSettings settings("SmartMeet","SmartMeet");
        settings.setValue("ai/mode","project");
        AiAssistantDialog dialog;
        configure(dialog,9);
        dialog.setServerManaged(true);
        QVERIFY(!dialog.findChild<QComboBox*>("modeComboBox"));
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestServerAnswer);
        auto* prompt = dialog.findChild<QTextEdit*>("promptTextEdit");
        for (const QString& name : {QString("recapButton"),QString("analysisButton"),QString("questionsButton")}) {
            auto* button = dialog.findChild<QPushButton*>(name);
            QVERIFY(button && button->isEnabled());
            button->click();
            QVERIFY(!prompt->toPlainText().isEmpty());
            QCOMPARE(requests.size(),0);
        }
        dialog.findChild<QPushButton*>("analysisButton")->click();
        QVERIFY(prompt->toPlainText().contains(QStringLiteral("不要只重复转写")));
        QVERIFY(QMetaObject::invokeMethod(&dialog,"onSendClicked"));
        QCOMPARE(requests.size(),1);
        QCOMPARE(requests.last().first().toJsonObject().value("mode").toString(),QString("meeting"));
        QVERIFY(!dialog.findChild<QPushButton*>("analysisButton")->isEnabled());
        dialog.setMeetingContext(false,QString());
        QVERIFY(!dialog.findChild<QPushButton*>("sendButton")->isEnabled());
    }
    void markdownSourcesAndToolsAreSeparatedAndSafe() {
        AiAssistantDialog dialog;
        configure(dialog,9);
        dialog.setServerManaged(true);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestServerAnswer);
        ask(dialog);
        QJsonObject answer = requests.last().first().toJsonObject();
        answer["type"] = "ai_answer";
        answer["ok"] = true;
        answer["answer_status"] = "answered";
        answer["memory_eligible"] = true;
        answer["validation"] = QJsonObject{{"citation_status","valid"}};
        answer["answer"] = "**Summary** [T1]\n\n![private](file:///C:/private.png)\n\n<script>not executable</script>";
        answer["sources"] = QJsonArray{QJsonObject{{"id","T1"},{"user","alice"},{"text","source-only-text <img src='file:///C:/secret'>"},{"time_ms",1}}};
        answer["steps"] = QJsonArray{QJsonObject{{"source","transcript"},{"status","succeeded"},{"records",1},{"after_seq",0},{"next_seq",1},{"through_seq",1}}};
        answer["coverage"] = QJsonArray{QJsonObject{{"source","transcript"},{"read_records",1},{"through_seq",25},{"text_complete",false}}};
        dialog.receiveServerAnswer(answer);
        auto* display = dialog.findChild<QTextBrowser*>("historyPlainTextEdit");
        QVERIFY(!display->toPlainText().contains("**Summary**"));
        QVERIFY(display->toPlainText().contains("Summary"));
        QVERIFY(display->toPlainText().contains(QStringLiteral("部分覆盖")));
        QVERIFY(display->toPlainText().contains(QStringLiteral("图片未加载")));
        QVERIFY(!display->toPlainText().contains("source-only-text"));
        QVERIFY(!display->toPlainText().contains(QStringLiteral("查询转写")));
        QVERIFY(!display->openLinks());
        QVERIFY(!display->openExternalLinks());
        QVERIFY(display->document()->resource(QTextDocument::ImageResource,QUrl("file:///C:/private.png")).isNull());
        const QRegularExpression link("assistant-source:([a-f0-9]{32})/T1");
        const auto match = link.match(display->toHtml());
        QVERIFY(match.hasMatch());
        const QUrl source("assistant-source:"+match.captured(1)+"/T1");
        QVERIFY(QMetaObject::invokeMethod(display,"anchorClicked",Q_ARG(QUrl,source)));
        QVERIFY(display->toPlainText().contains("source-only-text <img"));
        const QUrl tools("assistant-detail:"+match.captured(1)+"/tools");
        QVERIFY(QMetaObject::invokeMethod(display,"anchorClicked",Q_ARG(QUrl,tools)));
        QVERIFY(display->toPlainText().contains(QStringLiteral("查询转写")));
        if (qEnvironmentVariableIsSet("SMARTMEET_AGENT_CAPTURE")) {
            dialog.resize(880,900);
            dialog.show();
            QTest::qWait(100);
            QVERIFY(dialog.grab().save(qEnvironmentVariable("SMARTMEET_AGENT_CAPTURE")));
        }
    }
    void sharedSummaryDoesNotReadOrSavePrivateConversation() {
        AiAssistantDialog dialog;
        configure(dialog,9);
        dialog.setServerManaged(true);
        dialog.setMeetingContext(true,"session",true);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestServerAnswer);
        QSignalSpy histories(&dialog,&AiAssistantDialog::requestSharedDocument);
        QSignalSpy privateSaves(&dialog,&AiAssistantDialog::sendPrivateRequest);
        ask(dialog);
        auto personal = requests.last().first().toJsonObject();
        personal["type"] = "ai_answer";
        personal["ok"] = true;
        personal["answer_status"] = "answered";
        personal["memory_eligible"] = true;
        personal["validation"] = QJsonObject{{"citation_status","valid"}};
        personal["answer"] = "private-only-answer [C1]";
        dialog.receiveServerAnswer(personal);
        dialog.findChild<QCheckBox*>("savePrivateHistory")->setChecked(true);
        dialog.findChild<QPushButton*>("stageSummaryButton")->click();
        QCOMPARE(histories.size(),1);
        auto page = histories.last().first().toJsonObject();
        page["type"] = "meeting_summary_history";
        page["summaries"] = QJsonArray{};
        dialog.receiveSummaryMessage(page);
        auto* summary = dialog.findChild<MeetingSummaryDialog*>();
        QVERIFY(summary);
        auto* generate = summary->findChild<QPushButton*>("summaryGenerateButton");
        QVERIFY(generate->isEnabled());
        generate->click();
        QCOMPARE(requests.size(),2);
        auto result = requests.last().first().toJsonObject();
        QCOMPARE(result.value("operation").toString(),QString("summary"));
        QVERIFY(result.value("history").toArray().isEmpty());
        QVERIFY(!QJsonDocument(result).toJson().contains("private-only-answer"));
        result["type"] = "ai_summary";
        result["summary"] = savedSummary();
        dialog.receiveServerAnswer(result);
        QCOMPARE(privateSaves.size(),0);
        QVERIFY(summary->findChild<QTextBrowser*>("summaryContent")->toPlainText().contains("shared-only-record"));
        QVERIFY(!dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText().contains("shared-only-record"));
        ask(dialog);
        const auto next = requests.last().first().toJsonObject();
        QCOMPARE(next.value("history").toArray().size(),2);
        QVERIFY(!QJsonDocument(next).toJson().contains("shared-only-record"));
    }

    void summaryReadersAndStaleScopeAreSafe() {
        MeetingSummaryDialog dialog;
        dialog.setContext(true,"room","session",false,false);
        QSignalSpy requests(&dialog,&MeetingSummaryDialog::requestHistory);
        dialog.openSummary();
        QCOMPARE(requests.size(),1);
        auto page = requests.last().first().toJsonObject();
        page["type"] = "meeting_summary_history";
        page["summaries"] = QJsonArray{savedSummary()};
        dialog.receive(page);
        QVERIFY(!dialog.findChild<QPushButton*>("summaryGenerateButton")->isEnabled());
        auto* display = dialog.findChild<QTextBrowser*>("summaryContent");
        QVERIFY(display->toPlainText().contains(QStringLiteral("仅部分覆盖")));
        QVERIFY(!display->toPlainText().contains("source <img"));
        const QUrl reference("#C1");
        QVERIFY(QMetaObject::invokeMethod(display,"anchorClicked",Q_ARG(QUrl,reference)));
        QVERIFY(display->toPlainText().contains("source <img"));
        QVERIFY(!display->toHtml().contains("<img src="));
        if (qEnvironmentVariableIsSet("SMARTMEET_SUMMARY_CAPTURE")) {
            QTest::qWait(50);
            QVERIFY(dialog.grab().save(qEnvironmentVariable("SMARTMEET_SUMMARY_CAPTURE")));
        }
        dialog.setContext(false,"room","session",false,false);
        dialog.receive(page);
        QVERIFY(display->toPlainText().isEmpty());
        QVERIFY(!dialog.findChild<QPushButton*>("summaryRefreshButton")->isEnabled());
    }

    void revokedSummaryRequestDoesNotAppearInNewScope() {
        AiAssistantDialog dialog;
        configure(dialog,9);
        dialog.setServerManaged(true);
        dialog.setMeetingContext(true,"session",true);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestServerAnswer);
        QSignalSpy histories(&dialog,&AiAssistantDialog::requestSharedDocument);
        dialog.findChild<QPushButton*>("stageSummaryButton")->click();
        auto page = histories.last().first().toJsonObject();
        page["type"] = "meeting_summary_history";
        page["summaries"] = QJsonArray{};
        dialog.receiveSummaryMessage(page);
        auto* summary = dialog.findChild<MeetingSummaryDialog*>();
        summary->findChild<QPushButton*>("summaryGenerateButton")->click();
        QCOMPARE(requests.size(),1);
        auto stale = requests.last().first().toJsonObject();
        stale["type"] = "ai_summary";
        stale["summary"] = savedSummary();
        dialog.setMeetingContext(true,"session",false);
        dialog.receiveServerAnswer(stale);
        QVERIFY(!summary->findChild<QPushButton*>("summaryGenerateButton")->isEnabled());
        QVERIFY(!summary->findChild<QTextBrowser*>("summaryContent")->toPlainText().contains("shared-only-record"));
    }

    void minutesDraftSaveAndSafeExport() {
        MeetingMinutesDialog dialog;
        dialog.setContext(true,"room","session",true);
        QSignalSpy requests(&dialog,&MeetingMinutesDialog::requestDocument);
        dialog.openMinutes(savedSummary());
        QCOMPARE(requests.size(),1);
        auto response = requests.last().first().toJsonObject();
        response["type"] = "meeting_minutes";
        response["record"] = QJsonValue(QJsonValue::Null);
        dialog.receive(response);
        dialog.findChild<QPushButton*>("minutesDraftButton")->click();
        QVERIFY(dialog.findChild<QPlainTextEdit*>("minutes_problems")->toPlainText().contains("shared-only-record"));
        QVERIFY(dialog.findChild<QPlainTextEdit*>("minutes_tasks")->toPlainText().isEmpty());
        dialog.findChild<QPlainTextEdit*>("minutes_tasks")->setPlainText(QStringLiteral("人工确认待办；负责人待定"));
        const QString directory = QCoreApplication::applicationDirPath()+"/minutes-export-check";
        QVERIFY(QDir().mkpath(directory));
        QTemporaryDir temporary(directory+"/check-XXXXXX");
        QVERIFY(temporary.isValid());
        QString error;
        QVERIFY(dialog.exportToFile(temporary.path()+"/draft.txt",&error));
        QFile draft(temporary.path()+"/draft.txt");
        QVERIFY(draft.open(QIODevice::ReadOnly));
        QVERIFY(QString::fromUtf8(draft.readAll()).contains(QStringLiteral("本地未确认保存草稿")));
        dialog.findChild<QPushButton*>("minutesSaveButton")->click();
        QCOMPARE(requests.size(),2);
        response = requests.last().first().toJsonObject();
        QCOMPARE(response.value("type").toString(),QString("meeting_minutes_save"));
        const auto update = response.value("update").toObject();
        QCOMPARE(update.value("base_revision").toInt(),0);
        QCOMPARE(update.value("summary_id").toInt(),1);
        QVERIFY(!update.contains("source"));
        response["type"] = "meeting_minutes_saved";
        response["record"] = savedMinutes(update.value("document").toObject());
        dialog.receive(response);
        QVERIFY(!dialog.findChild<QPushButton*>("minutesSaveButton")->isEnabled());
        QVERIFY(dialog.exportToFile(temporary.path()+"/saved.md",&error));
        QFile exported(temporary.path()+"/saved.md");
        QVERIFY(exported.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(exported.readAll());
        QVERIFY(text.contains(QStringLiteral("已保存共享纪要 v1")));
        QVERIFY(text.contains(QStringLiteral("人工确认待办")));
        QVERIFY(text.contains(QStringLiteral("仅部分覆盖")));
        QVERIFY(!text.contains("<img"));
        QVERIFY(text.contains("source &lt;img"));
        QVERIFY(!dialog.exportToFile(temporary.path()+"/unsupported.html",&error));
        if (qEnvironmentVariableIsSet("SMARTMEET_MINUTES_CAPTURE")) {
            dialog.findChild<QTabWidget*>()->setCurrentIndex(3);
            QTest::qWait(50);
            QVERIFY(dialog.grab().save(qEnvironmentVariable("SMARTMEET_MINUTES_CAPTURE")));
        }
    }

    void minutesConflictAndRoleLossPreserveLocalDraft() {
        MeetingMinutesDialog dialog;
        dialog.setContext(true,"room","session",true);
        QSignalSpy requests(&dialog,&MeetingMinutesDialog::requestDocument);
        dialog.openMinutes(savedSummary());
        auto response = requests.last().first().toJsonObject();
        response["type"] = "meeting_minutes";
        response["record"] = savedMinutes(minutesDocument());
        dialog.receive(response);
        auto* task = dialog.findChild<QPlainTextEdit*>("minutes_tasks");
        task->setPlainText("local-unshared-change");
        dialog.findChild<QPushButton*>("minutesSaveButton")->click();
        auto stale = requests.last().first().toJsonObject();
        response = stale;
        response["type"] = "meeting_minutes_error";
        response["code"] = "minutes_conflict";
        dialog.receive(response);
        QCOMPARE(task->toPlainText(),QString("local-unshared-change"));
        const int count = requests.size();
        dialog.receive(QJsonObject{{"type","meeting_minutes_updated"},{"room","room"},{"session_id","session"},{"revision",2}});
        QCOMPARE(requests.size(),count);
        QCOMPARE(task->toPlainText(),QString("local-unshared-change"));
        dialog.setContext(true,"room","session",false);
        QVERIFY(task->isReadOnly());
        QVERIFY(!dialog.findChild<QPushButton*>("minutesSaveButton")->isEnabled());
        QVERIFY(dialog.findChild<QPushButton*>("minutesExportButton")->isEnabled());
        dialog.setContext(true,"new-room","new-session",true);
        stale["type"] = "meeting_minutes_saved";
        stale["record"] = savedMinutes(minutesDocument(),2);
        dialog.receive(stale);
        QVERIFY(task->toPlainText().isEmpty());
    }

    void minutesAmbiguousSaveRetriesExactlyTheSamePayload() {
        MeetingMinutesDialog dialog;
        dialog.setContext(true,"room","session",true);
        QSignalSpy requests(&dialog,&MeetingMinutesDialog::requestDocument);
        dialog.openMinutes(savedSummary());
        auto response = requests.last().first().toJsonObject();
        response["type"] = "meeting_minutes";
        auto body = minutesDocument();
        QString unicodeTitle;
        for (int index = 0; index < 120; ++index) unicodeTitle += QString::fromUcs4(U"\U0001F4DD");
        body["title"] = unicodeTitle;
        response["record"] = savedMinutes(body);
        dialog.receive(response);
        QCOMPARE(dialog.findChild<QLineEdit*>("minutesTitle")->text(),unicodeTitle);
        dialog.findChild<QPlainTextEdit*>("minutes_tasks")->setPlainText("a reviewed task");
        auto* save = dialog.findChild<QPushButton*>("minutesSaveButton");
        save->click();
        const auto original = requests.last().first().toJsonObject();
        response = original;
        response["type"] = "meeting_minutes_error";
        response["code"] = "minutes_storage_unavailable";
        dialog.receive(response);
        QVERIFY(dialog.findChild<QPlainTextEdit*>("minutes_tasks")->isReadOnly());
        QVERIFY(save->isEnabled());
        save->click();
        QCOMPARE(requests.last().first().toJsonObject(),original);
        response = original;
        response["type"] = "meeting_minutes_saved";
        response["record"] = savedMinutes(original.value("update").toObject().value("document").toObject(),2);
        dialog.receive(response);
        QVERIFY(!save->isEnabled());
    }

    void minutesAreRoutedSeparatelyFromPrivateQuestions() {
        AiAssistantDialog dialog;
        configure(dialog,9);
        dialog.setServerManaged(true);
        QSignalSpy documents(&dialog,&AiAssistantDialog::requestSharedDocument);
        QSignalSpy questions(&dialog,&AiAssistantDialog::requestServerAnswer);
        dialog.findChild<QPushButton*>("stageSummaryButton")->click();
        auto response = documents.last().first().toJsonObject();
        response["type"] = "meeting_summary_history";
        response["summaries"] = QJsonArray{savedSummary()};
        dialog.receiveSummaryMessage(response);
        dialog.findChild<QPushButton*>("summaryMinutesButton")->click();
        response = documents.last().first().toJsonObject();
        QCOMPARE(response.value("type").toString(),QString("meeting_minutes_read"));
        response["type"] = "meeting_minutes";
        response["record"] = savedMinutes(minutesDocument());
        dialog.receiveSummaryMessage(response);
        auto* minutes = dialog.findChild<MeetingMinutesDialog*>();
        QVERIFY(minutes);
        QVERIFY(minutes->findChild<QPlainTextEdit*>("minutes_progress")->isReadOnly());
        QVERIFY(!minutes->findChild<QPushButton*>("minutesSaveButton")->isEnabled());
        QCOMPARE(questions.size(),0);
        QVERIFY(!dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText().contains(QStringLiteral("已完成基础测试")));
    }

    void privateRestorePaginationAndNewConversation() {
        AiAssistantDialog dialog;
        configure(dialog,18080);
        auto* client = dialog.findChild<PrivateAssistantClient*>();
        QVERIFY(client);
        QSignalSpy requests(&dialog,&AiAssistantDialog::sendPrivateRequest);
        client->restore();
        QJsonObject page = requests.last().first().toJsonObject();
        const QString thread(32,'a');
        auto turn = [&](int number){ return QJsonObject{{"id",number},{"thread_id",thread},{"turn_id",QString(31,'b')+QString::number(number)},{"question",QString("history-question-%1").arg(number)},{"answer",QString("history-answer-%1").arg(number)},{"ts",1}}; };
        page["thread_id"] = thread;
        page["turns"] = QJsonArray{turn(2),turn(3)};
        page["next_before_id"] = 2;
        page["has_more"] = true;
        dialog.receivePrivateMessage(page);
        auto* display = dialog.findChild<QTextBrowser*>("historyPlainTextEdit");
        QVERIFY(display->toPlainText().contains("history-answer-3"));
        QVERIFY(display->toPlainText().contains(QStringLiteral("历史")));
        client->restore(true);
        page = requests.last().first().toJsonObject();
        QCOMPARE(page.value("before_id").toInt(),2);
        page["thread_id"] = thread;
        page["turns"] = QJsonArray{turn(1)};
        page["next_before_id"] = 1;
        page["has_more"] = false;
        dialog.receivePrivateMessage(page);
        const QString restored = display->toPlainText();
        QVERIFY(restored.indexOf("history-question-1") < restored.indexOf("history-question-2"));
        QVERIFY(!client->hasEarlier());
        client->restore();
        page = requests.last().first().toJsonObject();
        page["thread_id"] = thread;
        page["turns"] = QJsonArray{turn(3),turn(2)};
        page["next_before_id"] = 3;
        page["has_more"] = false;
        dialog.receivePrivateMessage(page);
        QCOMPARE(display->toPlainText(),restored);
        client->restore();
        page = requests.last().first().toJsonObject();
        page["thread_id"] = "";
        page["turns"] = QJsonArray{};
        page["next_before_id"] = 0;
        dialog.receivePrivateMessage(page);
        QCOMPARE(display->toPlainText(),restored);
        if (qEnvironmentVariableIsSet("SMARTMEET_AGENT_CAPTURE")) {
            dialog.resize(860,850);
            dialog.show();
            QTest::qWait(100);
            QVERIFY(dialog.grab().save(qEnvironmentVariable("SMARTMEET_AGENT_CAPTURE")));
        }
        auto* consent = dialog.findChild<QCheckBox*>("savePrivateHistory");
        consent->setChecked(true);
        dialog.setSessionContext("local","room","bob","room_bob");
        QVERIFY(!consent->isChecked());
        QVERIFY(!display->toPlainText().contains("history-answer-3"));
        const auto count = requests.size();
        QVERIFY(QMetaObject::invokeMethod(&dialog,"onClearClicked"));
        QCOMPARE(requests.size(),count);
        dialog.receivePrivateMessage(page);
        QVERIFY(!display->toPlainText().contains("history-answer-1"));
    }
};

QTEST_MAIN(AgentDialogTest)
#include "test_dialog.moc"
