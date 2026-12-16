#include "../../aiassistantdialog.h"
#include "../../localvisionservice.h"
#include "../../meetingsummarydialog.h"
#include "../../meetingminutesdialog.h"
#include "../../meetingarchivewidget.h"
#include "../../clientsession.h"
#include "../../meetinginvite.h"
#include "../../assistanttext.h"
#include "../../avatarstore.h"
#include <QPlainTextEdit>
#include <QInputMethodEvent>
#include <QStyleHints>
#include <QScrollBar>
#include <QScreen>
#include <QLineEdit>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QtCore/qscopeguard.h>
#include <QTemporaryDir>
#include <QFile>
#include <QTabWidget>
#include <QWebSocketServer>
#include <QWebSocket>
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
    static void resizeToFit(QWidget& window, const QSize& requested) {
        window.resize(requested.boundedTo(window.screen()->availableGeometry().size()-QSize(32,76)));
    }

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
    void avatarsAreCircularBoundedAndSafeResources() {
        auto* store=AvatarStore::instance();store->reset();
        const auto fallback=store->image("fixture",32);QCOMPARE(fallback.pixelColor(0,0).alpha(),0);QVERIFY(fallback.pixelColor(16,16).alpha()>0);
        QSet<QRgb> colors;for(int index=0;index<6;++index)colors.insert(AvatarStore::preset(index).pixel(48,8));QCOMPARE(colors.size(),6);
        QTemporaryDir temporary(QCoreApplication::applicationDirPath()+"/avatar-test-XXXXXX");QVERIFY(temporary.isValid());
        const auto path=temporary.filePath("test.png");QImage photo(160,100,QImage::Format_RGB32);photo.fill(Qt::red);QVERIFY(photo.save(path));QString error;const auto avatar=AvatarStore::photo(path,&error);QVERIFY(error.isEmpty());QVERIFY(avatar.startsWith("png:"));
        store->receive(QJsonObject{{"profile",QJsonObject{{"user","fixture"},{"avatar",avatar}}}});QCOMPARE(store->image("fixture",32).pixelColor(16,16),QColor(Qt::red));
        AssistantDocument document;const auto html=store->html(&document,"fixture");document.setHtml(html+"<p>&lt;unsafe&gt;</p>");QVERIFY(document.toHtml().contains("avatar:"));QVERIFY(document.toPlainText().contains("<unsafe>"));
        const QUrl resource(QRegularExpression("src='([^']+)'").match(html).captured(1));QCOMPARE(document.resource(QTextDocument::ImageResource,resource).value<QImage>().pixelColor(28,28),QColor(Qt::red));QVERIFY(!document.resource(QTextDocument::ImageResource,QUrl("file:///private/avatar.png")).isValid());
        store->receive(QJsonObject{{"profile",QJsonObject{{"user","fixture"},{"avatar","preset:1"}}}});QVERIFY(store->image("fixture",32).pixelColor(16,16)!=QColor(Qt::red));QVERIFY(document.resource(QTextDocument::ImageResource,resource).value<QImage>().pixelColor(28,28)!=QColor(Qt::red));
        QVERIFY(AvatarStore::photo(temporary.filePath("missing.png"),&error).isEmpty());QVERIFY(!error.isEmpty());store->reset();
    }
    void invitationParsingAndEscapedAnswerFormatting() {
        QCOMPARE(MeetingInvite::roomFromText("smartmeet://join?room=123456"),QString("123456"));
        QCOMPARE(MeetingInvite::link("123456"),QString("smartmeet://join?room=123456"));
        for(const auto& invalid:{QString("https://evil.test/join?room=123456"),QString("smartmeet://join?room=123456&server=evil"),QString("smartmeet://user:secret@join?room=123456"),QString("smartmeet://join?room=123456&room=654321"),QString("smartmeet://join?room=abc"),QString("smartmeet://join?room=123456#fragment")})QVERIFY(MeetingInvite::roomFromText(invalid).isEmpty());
        const QString malformed=QStringLiteral("**分析**\\n1. 第一项\\n\\n2. 第二项 [T1]");
        const QString formatted=AssistantText::normalize(malformed);
        QVERIFY(formatted.contains('\n'));QVERIFY(!formatted.contains("\\n"));
        QCOMPARE(AssistantText::normalize("```python\\nprint('\\n')\\n```"),QString("```python\\nprint('\\n')\\n```"));
        QCOMPARE(AssistantText::normalize("C:\\new\\notes"),QString("C:\\new\\notes"));
        AiAssistantDialog dialog;configure(dialog,9);QVERIFY(!dialog.findChild<QLabel*>("promptLabel"));
    }
    void oneSoftwareLoginCanReadArchivesWithoutJoining() {
        QWebSocketServer endpoint("session fixture",QWebSocketServer::NonSecureMode);QVERIFY(endpoint.listen(QHostAddress::LocalHost,0));
        int connections=0,logins=0,listings=0;QPointer<QWebSocket> peer;
        connect(&endpoint,&QWebSocketServer::newConnection,this,[&]{
            ++connections;peer=endpoint.nextPendingConnection();
            connect(peer,&QWebSocket::textMessageReceived,this,[&](const QString& text){
                const auto request=QJsonDocument::fromJson(text.toUtf8()).object();
                if(request.value("type").toString()=="auth_login"){++logins;peer->sendTextMessage("{\"type\":\"auth_ok\",\"user\":\"fixture\"}");}
                if(request.value("type").toString()=="archive_list"){++listings;peer->sendTextMessage(QJsonDocument(QJsonObject{{"type","archive_list"},{"request_id",request.value("request_id")},{"meetings",QJsonArray{}}}).toJson(QJsonDocument::Compact));}
            });
        });
        const bool existed=qEnvironmentVariableIsSet("SMARTMEET_SIGNAL_URL");const auto previous=qgetenv("SMARTMEET_SIGNAL_URL");qputenv("SMARTMEET_SIGNAL_URL",QString("ws://127.0.0.1:%1").arg(endpoint.serverPort()).toUtf8());
        ClientSession session;MeetingArchiveWidget archive;archive.setWorkspaceOnly();
        if(existed)qputenv("SMARTMEET_SIGNAL_URL",previous);else qunsetenv("SMARTMEET_SIGNAL_URL");
        connect(&session,&ClientSession::message,&archive,&MeetingArchiveWidget::receive);
        connect(&session,&ClientSession::stateChanged,&archive,[&]{archive.setExternal(session.ready(),session.user());});
        connect(&archive,&MeetingArchiveWidget::request,&session,&ClientSession::send);
        const auto previousProxy=QNetworkProxy::applicationProxy();
        auto restoreProxy=qScopeGuard([previousProxy]{QNetworkProxy::setApplicationProxy(previousProxy);});
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy,"127.0.0.1",1));
        session.login("fixture","unit-only-password");QTRY_VERIFY_WITH_TIMEOUT(session.ready(),3000);QTest::qWait(100);
        QTRY_COMPARE(listings,1);archive.setExternal(true,session.user());QTRY_COMPARE(listings,2);
        QCOMPARE(connections,1);QCOMPARE(logins,1);QVERIFY(archive.findChild<QLineEdit*>("archiveUsername")->isHidden());
        session.logout();QVERIFY(!session.ready());if(peer)peer->deleteLater();
    }
    void standaloneArchiveLoginAndDestructionAreSafe() {
        QWebSocketServer endpoint("archive fixture",QWebSocketServer::NonSecureMode);
        QVERIFY(endpoint.listen(QHostAddress::LocalHost,0));
        QPointer<QWebSocket> peer;
        connect(&endpoint,&QWebSocketServer::newConnection,this,[&]{
            peer=endpoint.nextPendingConnection();
            connect(peer,&QWebSocket::textMessageReceived,this,[&](const QString& text){
                const auto request=QJsonDocument::fromJson(text.toUtf8()).object();
                QJsonObject reply;
                if(request.value("type").toString()=="auth_login")reply=QJsonObject{{"type","auth_ok"},{"user","fixture"}};
                else if(request.value("type").toString()=="archive_list")reply=QJsonObject{{"type","archive_list"},{"request_id",request.value("request_id")},{"meetings",QJsonArray{QJsonObject{{"session_id","FIXTURE"},{"room","room"},{"started_ms",1000},{"state","ended"}}}}};
                if(!reply.isEmpty())peer->sendTextMessage(QJsonDocument(reply).toJson(QJsonDocument::Compact));
            });
        });
        const bool existed=qEnvironmentVariableIsSet("SMARTMEET_SIGNAL_URL");const QByteArray previous=qgetenv("SMARTMEET_SIGNAL_URL");
        qputenv("SMARTMEET_SIGNAL_URL",QString("ws://127.0.0.1:%1").arg(endpoint.serverPort()).toUtf8());
        auto* page=new MeetingArchiveWidget;
        if(existed)qputenv("SMARTMEET_SIGNAL_URL",previous);else qunsetenv("SMARTMEET_SIGNAL_URL");
        page->findChild<QLineEdit*>("archiveUsername")->setText("fixture");page->findChild<QLineEdit*>("archivePassword")->setText("unit-only-password");
        page->findChild<QPushButton*>("archiveLogin")->click();
        QTRY_COMPARE_WITH_TIMEOUT(page->findChild<QListWidget*>("archiveMeetings")->count(),1,3000);
        QVERIFY(page->findChild<QLineEdit*>("archivePassword")->text().isEmpty());
        QVERIFY(!page->findChild<QLineEdit*>("archiveUsername")->isEnabled());
        delete page;
        QTRY_VERIFY_WITH_TIMEOUT(!peer||peer->state()==QAbstractSocket::UnconnectedState,3000);
        if(peer)peer->deleteLater();
    }
    void archivePageIsIndependentAndDoesNotRestoreAnotherMeeting() {
        MeetingArchiveWidget page;
        QSignalSpy recent(&page,&MeetingArchiveWidget::recentChanged);
        QSignalSpy requests(&page,&MeetingArchiveWidget::request);
        page.setExternal(true,"alice");
        auto response=requests.last().first().toJsonObject();
        response["type"]="archive_list";
        response["meetings"]=QJsonArray{QJsonObject{{"session_id","FIRST"},{"room","same-room"},{"started_ms",1000},{"state","ended"}},QJsonObject{{"session_id","SECOND"},{"room","same-room"},{"started_ms",1000},{"state","ended"}}};
        page.receive(response);
        auto* list=page.findChild<QListWidget*>("archiveMeetings");
        QCOMPARE(list->count(),2);
        QCOMPARE(recent.last().first().toJsonArray().size(),2);
        QVERIFY(!page.selectSession("MISSING"));
        QVERIFY(page.selectSession("FIRST"));
        auto old=requests.last().first().toJsonObject();
        QVERIFY(page.selectSession("SECOND"));
        QCOMPARE(list->currentRow(),1);
        old["type"]="archive_detail";old["data"]=QJsonObject{{"owner","stale-owner"}};
        page.receive(old);
        QVERIFY(!page.findChildren<QTextBrowser*>().first()->toPlainText().contains("stale-owner"));
        QCOMPARE(requests.last().first().toJsonObject().value("session_id").toString(),QString("SECOND"));
        auto current=requests.last().first().toJsonObject();current["type"]="archive_detail";current["data"]=QJsonObject{{"owner","alice"},{"members",QJsonArray{"alice","silent"}}};page.receive(current);
        const QString overview=page.findChildren<QTextBrowser*>().first()->toPlainText();
        page.refreshRecent();
        auto refresh=requests.last().first().toJsonObject();
        QCOMPARE(refresh.value("type").toString(),QString("archive_list"));
        refresh["meetings"]=QJsonArray{QJsonObject{{"session_id","NEW"},{"room","same-room"},{"started_ms",2000},{"state","active"}},
                                       response.value("meetings").toArray().first()};
        refresh["has_more"]=true;
        const auto sent=requests.count();
        page.receive(refresh);
        QCOMPARE(requests.count(),sent);
        QCOMPARE(list->count(),3);
        QCOMPARE(list->currentRow(),2);
        QCOMPARE(page.findChildren<QTextBrowser*>().first()->toPlainText(),overview);
        QCOMPARE(recent.last().first().toJsonArray().first().toObject().value("session_id").toString(),QString("NEW"));
        QVERIFY(page.selectSession("NEW"));
        QCOMPARE(requests.last().first().toJsonObject().value("session_id").toString(),QString("NEW"));
        page.resize(1050,720);page.show();
        if(qEnvironmentVariableIsSet("SMARTMEET_ARCHIVE_CAPTURE")){QTest::qWait(50);QVERIFY(page.grab().save(qEnvironmentVariable("SMARTMEET_ARCHIVE_CAPTURE")));}
        page.setExternal(false);
        QCOMPARE(list->count(),0);
        QVERIFY(!page.selectSession("SECOND"));
    }
    void assistantToolbarOpensArchivesWithoutCallingTheModel() {
        AiAssistantDialog dialog;configure(dialog,9);dialog.setServerManaged(true);
        QSignalSpy archives(&dialog,&AiAssistantDialog::openArchiveRequested);
        QSignalSpy model(&dialog,&AiAssistantDialog::requestServerAnswer);
        dialog.findChild<QPushButton*>("stageSummaryButton")->click();
        QCOMPARE(archives.size(),1);QCOMPARE(model.size(),0);
        QVERIFY(dialog.findChild<QPushButton*>("retryPrivateButton")->isHidden());
        QVERIFY(!dialog.findChild<QPushButton*>("privateSettingsButton")->isChecked());
    }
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
    void serviceFailurePreservesQuestionWithoutAutomaticRetryOrSave() {
        for(const QString& code:{QString("ai_service_unavailable"),QString("ai_service_invalid_response"),QString("agent_timeout"),QString("agent_upstream_unavailable")}){
            AiAssistantDialog dialog;configure(dialog,9);dialog.setServerManaged(true);dialog.findChild<QCheckBox*>("savePrivateHistory")->setChecked(true);
            QSignalSpy requests(&dialog,&AiAssistantDialog::requestServerAnswer),saves(&dialog,&AiAssistantDialog::sendPrivateRequest);
            ask(dialog);const auto original=requests.last().first().toJsonObject();auto failure=original;failure["type"]="ai_error";failure["code"]=code;dialog.receiveServerAnswer(failure);
            auto* prompt=dialog.findChild<QTextEdit*>("promptTextEdit");QCOMPARE(prompt->toPlainText(),original.value("message").toString());QVERIFY(dialog.findChild<QPushButton*>("sendButton")->isEnabled());
            QCOMPARE(requests.size(),1);QCOMPARE(saves.size(),0);QVERIFY(!dialog.findChild<QTextBrowser*>("historyPlainTextEdit")->toPlainText().contains(QStringLiteral("请先运行 18080")));
            QVERIFY(QMetaObject::invokeMethod(&dialog,"onSendClicked"));QCOMPARE(requests.size(),2);QVERIFY(requests.last().first().toJsonObject().value("history").toArray().isEmpty());QVERIFY(requests.last().first().toJsonObject().value("request_id")!=original.value("request_id"));
            dialog.setMeetingContext(false,{});dialog.receiveServerAnswer(failure);QVERIFY(!dialog.findChild<QPushButton*>("sendButton")->isEnabled());
        }
    }
    void unavailableSummaryDoesNotReplaceExistingVersion() {
        MeetingSummaryDialog dialog;dialog.setContext(true,"room","session",true,false);QSignalSpy requests(&dialog,&MeetingSummaryDialog::requestHistory);dialog.openSummary();
        auto history=requests.last().first().toJsonObject();history["type"]="meeting_summary_history";history["summaries"]=QJsonArray{savedSummary()};dialog.receive(history);
        auto* display=dialog.findChild<QTextBrowser*>();const auto original=display->toPlainText();QVERIFY(original.contains("shared-only-record"));
        dialog.finishGeneration(QJsonObject{{"type","ai_error"},{"code","ai_service_unavailable"}});QCOMPARE(display->toPlainText(),original);
    }
    void assistantCompositionCancellationAndNarrowLayout() {
        AiAssistantDialog dialog;
        configure(dialog,9);
        dialog.setServerManaged(true);
        dialog.resize(460,420);
        dialog.show();
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestServerAnswer);
        auto* edit=dialog.findChild<QTextEdit*>("promptTextEdit");
        auto* quick=dialog.findChild<QWidget*>("quickPrompts");
        auto* cancel=dialog.findChild<QPushButton*>("cancelButton");
        auto* history=dialog.findChild<QTextBrowser*>("historyPlainTextEdit");
        auto* settings=dialog.findChild<QPushButton*>("privateSettingsButton");
        QVERIFY(quick->isVisible());
        settings->click();
        QVERIFY(!quick->isVisible());
        QVERIFY(!dialog.findChild<QCheckBox*>("savePrivateHistory")->isChecked());
        QTest::qWait(60);
        QVERIFY(!edit->isVisible());
        auto* restore=dialog.findChild<QPushButton*>("restorePrivateButton");
        auto* note=dialog.findChild<QLabel*>("privateHistoryStatus");
        QVERIFY(restore->geometry().bottom()<note->geometry().top());
        QVERIFY(dialog.grab().save("ui3-settings.png"));
        settings->click();
        edit->setFocus();
        const int normal=edit->height();
        edit->setPlainText("问题一\n问题二\n问题三\n问题四\n问题五\n问题六");
        QTRY_VERIFY(edit->height()>normal);
        const int expanded=edit->height();
        edit->append("问题七\n问题八\n问题九");
        QCOMPARE(edit->height(),expanded);
        QVERIFY(!quick->isVisible());
        QVERIFY(dialog.rect().contains(dialog.findChild<QPushButton*>("sendButton")->geometry()));
        edit->setPlainText("刚刚确定了哪些任务？");
        QTRY_COMPARE(edit->height(),normal);
        QInputMethodEvent preedit("ren", {});
        QApplication::sendEvent(edit,&preedit);
        QTest::keyClick(edit,Qt::Key_Return);
        QCOMPARE(requests.count(),0);
        QInputMethodEvent commit;
        commit.setCommitString("人");
        QApplication::sendEvent(edit,&commit);
        QTest::keyClick(edit,Qt::Key_Return,Qt::ShiftModifier);
        QCOMPARE(requests.count(),0);
        const auto prompt=edit->toPlainText().trimmed();
        QTest::keyClick(edit,Qt::Key_Return);
        QCOMPARE(requests.count(),1);
        QVERIFY(cancel->isVisible());
        QVERIFY(!quick->isVisible());
        cancel->click();
        QCOMPARE(edit->toPlainText(),prompt);
        auto reply=requests.last().first().toJsonObject();
        reply["type"]="ai_answer";
        reply["answer"]="late-response";
        dialog.receiveServerAnswer(reply);
        QVERIFY(!history->toPlainText().contains("late-response"));
        QTest::keyClick(edit,Qt::Key_Return);
        QCOMPARE(requests.size(),2);
        reply=requests.last().first().toJsonObject();
        reply["type"]="ai_answer";
        reply["ok"]=true;
        reply["answer_status"]="answered";
        reply["answer"]="**下一步**\n\n- 对照实验结果 [T1]\n- 确认评测时间\n\n这是建议，不是会议决定。";
        reply["coverage"]=QJsonArray{QJsonObject{{"source","transcript"},{"read_records",8},{"through_seq",16},{"gap_records",1}}};
        dialog.receiveServerAnswer(reply);
        QVERIFY(history->toPlainText().contains("缺口"));
        resizeToFit(dialog,{680,640});
        QTest::qWait(60);
        QVERIFY(dialog.grab().save("ui3-assistant.png"));
        dialog.setMeetingContext(true,"different-session");
        QVERIFY(edit->toPlainText().isEmpty());
        QVERIFY(!history->toPlainText().contains("对照实验"));
    }

    void archiveNarrowNavigationAndScopedActions() {
        MeetingArchiveWidget page;
        page.setWorkspaceOnly();
        QSignalSpy requests(&page,&MeetingArchiveWidget::request);
        page.setExternal(true,"owner");
        auto response=requests.last().first().toJsonObject();
        response["type"]="archive_list";
        response["has_more"]=true;
        response["meetings"]=QJsonArray{
            QJsonObject{{"room","192170"},{"owner","林夏"},{"session_id","session-a"},{"state","active"},{"started_ms",1773654236013LL}},
            QJsonObject{{"room","192170"},{"owner","陈明"},{"session_id","session-b"},{"state","ended"},{"started_ms",1773653236013LL}}};
        page.receive(response);
        resizeToFit(page,{980,580});
        page.show();
        auto* list=page.findChild<QListWidget*>("archiveMeetings");
        auto* tabs=page.findChild<QTabWidget*>("archiveTabs");
        auto* back=page.findChild<QPushButton*>("archiveBack");
        auto* attach=page.findChild<QPushButton*>("archiveAttach");
        auto* more=page.findChild<QPushButton*>("archiveMore");
        auto* documents=page.findChild<QPushButton*>("archiveDocuments");
        QVERIFY(!page.findChild<QLineEdit*>("archiveUsername")->isVisible());
        QVERIFY(!tabs->isVisible());
        auto* older=page.findChild<QPushButton*>("archiveEarlier");
        older->click();
        auto olderPage=requests.last().first().toJsonObject();
        QCOMPARE(olderPage.value("before_session").toString(),QString("session-b"));
        const auto count=requests.count();
        older->click();
        QCOMPARE(requests.count(),count);
        QVERIFY(page.selectSession("session-a"));
        olderPage["meetings"]=QJsonArray{QJsonObject{{"room","192170"},{"session_id","session-c"},{"state","ended"},{"started_ms",1773652236013LL}}};
        page.receive(olderPage);
        QCOMPARE(list->count(),3);
        QCOMPARE(list->currentRow(),0);
        QVERIFY(!older->isVisible());
        QVERIFY(!back->isVisible());
        QVERIFY(tabs->isVisible() && list->isVisible());
        tabs->setCurrentIndex(1);
        auto stale=requests.last().first().toJsonObject();
        tabs->setCurrentIndex(2);
        response=requests.last().first().toJsonObject();
        response["type"]="archive_detail";
        QJsonArray messages;
        for(int index=1;index<=24;++index)
            messages.append(QJsonObject{{"seq",index},{"user",index%2?"陈明":"林夏"},{"start_ms",1773654236013LL+index*1000},{"content","对照实验记录 <图片>"}});
        response["data"]=QJsonObject{{"messages",messages},{"has_more",true},{"next_seq",24}};
        page.receive(response);
        QTRY_VERIFY(more->isVisible());
        QVERIFY(!attach->isVisible());
        QVERIFY(!documents->isVisible());
        QTest::qWait(50);
        QVERIFY(page.grab().save("ui3-archives.png"));
        page.resize(480,420);
        QTRY_VERIFY(back->isVisible());
        QVERIFY(!list->isVisible());
        auto* view=page.findChild<QTextBrowser*>("archiveSection2");
        auto* scroll=view->verticalScrollBar();
        QTRY_VERIFY(scroll->maximum()>100);
        scroll->setValue(90);
        back->click();
        QTRY_VERIFY(list->isVisible());
        QCOMPARE(list->currentRow(),0);
        const int before=requests.size();
        QTest::mouseClick(list->viewport(),Qt::LeftButton,{},list->visualItemRect(list->item(0)).center());
        QTRY_VERIFY(tabs->isVisible());
        QCOMPARE(tabs->currentIndex(),2);
        QCOMPARE(requests.size(),before);
        QCOMPARE(scroll->value(),90);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        const auto text=view->toPlainText();
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
        QTest::qWait(60);
        QGuiApplication::styleHints()->unsetColorScheme();
        QTest::qWait(60);
        QCOMPARE(view->toPlainText(),text);
        QCOMPARE(scroll->value(),90);
        QCOMPARE(requests.size(),before);
#endif
        more->click();
        QCOMPARE(requests.last().first().toJsonObject().value("after").toInt(),24);
        tabs->setCurrentIndex(5);
        QVERIFY(attach->isVisible());
        QVERIFY(!more->isVisible());
        tabs->setCurrentIndex(1);
        stale["type"]="archive_detail";
        stale["data"]=QJsonObject{{"messages",QJsonArray{QJsonObject{{"content","stale chat"}}}}};
        page.receive(stale);
        auto* chat=page.findChild<QTextBrowser*>("archiveSection1");
        QVERIFY(!chat->toPlainText().contains("stale chat"));
        response=requests.last().first().toJsonObject();
        response["type"]="archive_error";
        response["code"]="storage_unavailable";
        page.receive(response);
        QVERIFY(chat->placeholderText().contains("刷新"));
        tabs->setCurrentIndex(3);
        QVERIFY(documents->isVisible());
        QVERIFY(!attach->isVisible());
        QVERIFY(!documents->isEnabled());
        response=requests.last().first().toJsonObject();
        response["type"]="archive_detail";
        response["data"]=QJsonObject{{"summaries",QJsonArray{savedSummary()}},{"can_edit",false}};
        page.receive(response);
        QVERIFY(documents->isEnabled());
        QTest::qWait(40);
        QVERIFY(page.grab().save("ui3-narrow.png"));
        resizeToFit(page,{980,580});
        QTRY_VERIFY(list->isVisible());
        QCOMPARE(list->currentRow(),0);
        QCOMPARE(tabs->currentIndex(),3);
        page.setExternal(false);
        QVERIFY(!tabs->isVisible());
        QVERIFY(!view->toPlainText().contains("对照实验"));
    }

    void compactVersionPickerAndUnsavedMinutes() {
        MeetingSummaryDialog dialog;
        QSignalSpy requests(&dialog,&MeetingSummaryDialog::requestHistory);
        QSignalSpy minutes(&dialog,&MeetingSummaryDialog::requestMinutes);
        dialog.setContext(true,"192170","session",true,false);
        dialog.resize(480,420);
        dialog.openSummary();
        auto reply=requests.last().first().toJsonObject();
        reply["type"]="meeting_summary_history";
        auto latest=savedSummary();
        latest["id"]=2;
        reply["summaries"]=QJsonArray{latest,savedSummary()};
        dialog.receive(reply);
        auto* picker=dialog.findChild<QComboBox*>("summaryVersionPicker");
        QVERIFY(picker->isVisible());
        QCOMPARE(picker->count(),2);
        QVERIFY(QMetaObject::invokeMethod(picker,"activated",Q_ARG(int,1)));
        auto* body=dialog.findChild<QTextBrowser*>("summaryContent");
        QVERIFY(body->toPlainText().contains("版本 #1"));
        resizeToFit(dialog,{890,640});
        QTRY_VERIFY(!picker->isVisible());
        QCOMPARE(dialog.findChild<QListWidget*>("summaryVersions")->currentRow(),1);
        dialog.findChild<QPushButton*>("summaryMinutesButton")->click();
        auto* draft=dialog.findChild<MeetingMinutesDialog*>();
        auto record=minutes.last().first().toJsonObject();
        record["type"]="meeting_minutes";
        record["record"]=QJsonValue::Null;
        draft->receive(record);
        draft->findChild<QPushButton*>("minutesDraftButton")->click();
        QVERIFY(draft->findChild<QLabel*>("minutesRevision")->text().contains("未保存"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
        const auto resetTheme=qScopeGuard([] { QGuiApplication::styleHints()->unsetColorScheme(); });
#endif
        draft->resize(480,420);
        QTest::qWait(50);
        QVERIFY(draft->grab().save("ui3-draft.png"));
        auto* save=draft->findChild<QPushButton*>("minutesSaveButton");
        QVERIFY(save->isEnabled());
        QVERIFY(draft->rect().contains(save->geometry()));
        draft->receive(QJsonObject{{"type","meeting_minutes_updated"},{"room","192170"},{"session_id","session"},{"revision",1}});
        QVERIFY(!save->isEnabled());
        QVERIFY(draft->findChild<QLabel*>("minutesRevision")->text().contains("版本冲突"));
        const bool original=QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        const auto resetDialogs=qScopeGuard([original]{ QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs,original); });
        QTimer::singleShot(0,draft,[] {
            if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                box->button(QMessageBox::No)->click();
        });
        QVERIFY(!dialog.prepareSessionChange());
        QVERIFY(draft->isVisible());
        QCOMPARE(draft->findChild<QLineEdit*>()->text(),QString("组会纪要"));
        dialog.setContext(false,{}, {},false,false);
        QVERIFY(!save->isEnabled());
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
        dialog.openStageSummary();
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
        dialog.openStageSummary();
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
        dialog.openStageSummary();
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
