#include "../../aiassistantdialog.h"
#include <QComboBox>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QSettings>
#include <QPushButton>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QJsonArray>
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
        auto* modes = dialog.findChild<QComboBox*>("modeComboBox");
        modes->setCurrentIndex(modes->findData("meeting"));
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
private slots:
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
    void permissionAndCitationWorkflow() {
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
                const QByteArray response = QJsonDocument(QJsonObject{{"answer",QStringLiteral("明天汇报进度 [C1]。")},{"thread_id",received.value("thread_id")},{"sources",QJsonArray{QJsonObject{{"id","C1"},{"user","alice"},{"text",QStringLiteral("明天汇报进度")},{"time_ms",1}}}}}).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+QByteArray::number(response.size())+"\r\n\r\n"+response);
                socket->disconnectFromHost();
            });
        });
        AiAssistantDialog dialog;
        configure(dialog,server.serverPort());
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestMeetingAccess);
        ask(dialog);
        QCOMPARE(requests.size(),1);
        dialog.receiveMeetingAccess(grant(requests));
        QTRY_VERIFY(dialog.findChild<QPushButton*>("sendButton")->isEnabled());
        QVERIFY(received.contains("access_token"));
        QVERIFY(!received.contains("room_id"));
        QVERIFY(!received.contains("user_id"));
        const QString text = dialog.findChild<QPlainTextEdit*>("historyPlainTextEdit")->toPlainText();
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
        QVERIFY(dialog.findChild<QPlainTextEdit*>("historyPlainTextEdit")->toPlainText().contains(QStringLiteral("需要先入会")));
    }
    void remoteAiCannotReceiveMeetingCapability() {
        AiAssistantDialog dialog;
        configure(dialog,18080);
        dialog.configureAssistant(true,"http://example.com", "AI",10000);
        QSignalSpy requests(&dialog,&AiAssistantDialog::requestMeetingAccess);
        ask(dialog);
        QCOMPARE(requests.size(),0);
    }
};

QTEST_MAIN(AgentDialogTest)
#include "test_dialog.moc"
