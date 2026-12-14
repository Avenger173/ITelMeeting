#include "../../loginvault.h"
#include "../../clientsession.h"
#include <QtTest>
#include <QTemporaryDir>
#include <QWebSocketServer>
#include <QJsonDocument>
#include <QPointer>
#include <QFile>
#include <QScopeGuard>
#include <memory>

class LoginChecks : public QObject {
    Q_OBJECT
    const QString token = QString(52, 'A');
private slots:
    void encryptedVaultIsBoundToEndpointAndDetectsTampering() {
        QTemporaryDir directory(QCoreApplication::applicationDirPath()+"/login-vault-XXXXXX");
        QVERIFY(directory.isValid());
        LoginVault vault(directory.path());
        const QString endpoint="ws://127.0.0.1:9001";
        QVERIFY(vault.save(endpoint,{"fixture-user",token}));
        QCOMPARE(vault.load(endpoint).token,token);
        QVERIFY(vault.load("ws://127.0.0.1:9002").token.isEmpty());
        QFile file(vault.filePath(endpoint));QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes=file.readAll();file.close();
        QVERIFY(!bytes.contains(token.toUtf8()));QVERIFY(!bytes.contains("fixture-user"));
        vault.clear(endpoint,QString(52,'B'));QCOMPARE(vault.load(endpoint).token,token);
        QFile copied(vault.filePath("ws://127.0.0.1:9002"));QVERIFY(copied.open(QIODevice::WriteOnly));copied.write(bytes);copied.close();
        QVERIFY(vault.load("ws://127.0.0.1:9002").token.isEmpty());
        QVERIFY(file.open(QIODevice::WriteOnly));file.write("corrupt");file.close();
        QVERIFY(vault.load(endpoint).token.isEmpty());
        QVERIFY(!vault.save(endpoint,{"fixture-user","invalid"}));
    }

    void restartDuplicateReconnectAndExplicitLogout() {
        QTemporaryDir directory(QCoreApplication::applicationDirPath()+"/login-session-XXXXXX");QVERIFY(directory.isValid());
        QWebSocketServer server("login fixture",QWebSocketServer::NonSecureMode);QVERIFY(server.listen(QHostAddress::LocalHost,0));
        const QString endpoint=QString("ws://127.0.0.1:%1").arg(server.serverPort());
        const auto previous=qgetenv("SMARTMEET_SIGNAL_URL");qputenv("SMARTMEET_SIGNAL_URL",endpoint.toUtf8());
        const auto restoreEnvironment=qScopeGuard([&]{if(previous.isNull())qunsetenv("SMARTMEET_SIGNAL_URL");else qputenv("SMARTMEET_SIGNAL_URL",previous);});
        QPointer<QWebSocket> owner;QJsonObject lastRequest;int logouts=0;
        connect(&server,&QWebSocketServer::newConnection,this,[&]{
            auto* peer=server.nextPendingConnection();
            connect(peer,&QWebSocket::disconnected,peer,[&,peer]{if(owner==peer)owner=nullptr;peer->deleteLater();});
            connect(peer,&QWebSocket::textMessageReceived,peer,[&,peer](const QString& text){
                const auto request=QJsonDocument::fromJson(text.toUtf8()).object();const auto type=request.value("type").toString();
                if(type=="auth_login"||type=="auth_resume"){
                    lastRequest=request;
                    QJsonObject response;
                    if(owner&&owner!=peer)response={{"type","auth_fail"},{"code","account_in_use"},{"msg","fixture account online"}};
                    else{owner=peer;response={{"type","auth_ok"},{"user","fixture-user"},{"resume_token",token}};}
                    peer->sendTextMessage(QJsonDocument(response).toJson(QJsonDocument::Compact));
                } else if(type=="auth_logout"){
                    ++logouts;peer->sendTextMessage("{\"type\":\"auth_logged_out\"}");peer->close();
                }
            });
        });
        auto first=std::make_unique<ClientSession>(nullptr,directory.path());
        first->login("fixture-user","fixture-password");QTRY_VERIFY_WITH_TIMEOUT(first->ready(),3000);
        QVERIFY(lastRequest.value("remember").toBool());
        LoginVault vault(directory.path());QCOMPARE(vault.load(endpoint).token,token);
        first.reset();QTRY_VERIFY(!owner);QCOMPARE(logouts,0);
        ClientSession restored(nullptr,directory.path());QVERIFY(!restored.restore("other-user"));QVERIFY(restored.restore());
        QTRY_VERIFY_WITH_TIMEOUT(restored.ready(),3000);
        QCOMPARE(lastRequest.value("type").toString(),QString("auth_resume"));QVERIFY(!lastRequest.contains("password"));
        ClientSession duplicate(nullptr,directory.path());QSignalSpy failures(&duplicate,&ClientSession::loginFailed);
        QVERIFY(duplicate.restore());QTRY_COMPARE(failures.count(),1);QVERIFY(!duplicate.ready());QCOMPARE(vault.load(endpoint).token,token);
        owner->close();QTRY_VERIFY_WITH_TIMEOUT(!restored.ready(),1000);QTRY_VERIFY_WITH_TIMEOUT(restored.ready(),4000);
        QCOMPARE(lastRequest.value("type").toString(),QString("auth_resume"));
        restored.logout();QTRY_COMPARE(logouts,1);QTRY_VERIFY(!owner);QVERIFY(vault.load(endpoint).token.isEmpty());
        ClientSession fresh(nullptr,directory.path());QVERIFY(!fresh.restore());
    }

    void invalidServerSessionClearsOnlyItsCachedCredential() {
        QTemporaryDir directory(QCoreApplication::applicationDirPath()+"/login-expired-XXXXXX");QVERIFY(directory.isValid());
        QWebSocketServer server("expired fixture",QWebSocketServer::NonSecureMode);QVERIFY(server.listen(QHostAddress::LocalHost,0));
        const QString endpoint=QString("ws://127.0.0.1:%1").arg(server.serverPort());
        const auto previous=qgetenv("SMARTMEET_SIGNAL_URL");qputenv("SMARTMEET_SIGNAL_URL",endpoint.toUtf8());
        const auto restoreEnvironment=qScopeGuard([&]{if(previous.isNull())qunsetenv("SMARTMEET_SIGNAL_URL");else qputenv("SMARTMEET_SIGNAL_URL",previous);});
        LoginVault vault(directory.path());QVERIFY(vault.save(endpoint,{"fixture-user",token}));
        connect(&server,&QWebSocketServer::newConnection,this,[&]{auto* peer=server.nextPendingConnection();connect(peer,&QWebSocket::disconnected,peer,&QObject::deleteLater);connect(peer,&QWebSocket::textMessageReceived,peer,[peer](const QString&){peer->sendTextMessage("{\"type\":\"auth_fail\",\"code\":\"invalid_session\",\"msg\":\"expired fixture\"}");});});
        ClientSession session(nullptr,directory.path());QSignalSpy failures(&session,&ClientSession::loginFailed);QVERIFY(session.restore());
        QTRY_COMPARE(failures.count(),1);QVERIFY(vault.load(endpoint).token.isEmpty());QVERIFY(!session.ready());
    }
};
QTEST_MAIN(LoginChecks)
#include "test_login.moc"
