#include "../../sharedrecordercontroller.h"
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

class ControllerTest : public QObject {
    Q_OBJECT
private:
    QJsonObject grant(const QJsonObject& request) {
        return {{"type","recorder_grant"},{"request_id",request.value("request_id")},{"run_id","unit-run"},
                {"room","room"},{"session_id","session"},{"url","ws://127.0.0.1:7880"},{"token","unit-only-token"}};
    }
private slots:
    void serviceFailureCanRetryWithoutRejoining() {
        SharedRecorderController controller;controller.setContext(true,"room","session","ws://127.0.0.1:9001");
        QSignalSpy controls(&controller,&SharedRecorderController::sendControl), messages(&controller,&SharedRecorderController::message);
        controller.start();auto failure=controls.first().first().toJsonObject();failure["type"]="recorder_error";failure["code"]="server_recorder_unavailable";controller.receive(failure);
        QVERIFY(!controller.pending());QVERIFY(messages.last().first().toString().contains(QStringLiteral("基础会议")));QVERIFY(messages.last().first().toString().contains(QStringLiteral("不会自动补录")));
        controller.start();QCOMPARE(controls.size(),2);QVERIFY(controller.pending());QVERIFY(controls.last().first().toJsonObject().value("request_id")!=failure.value("request_id"));
    }
    void lateErrorFromOldSessionDoesNotTouchNewStart() {
        SharedRecorderController controller;controller.setContext(true,"room","session","ws://127.0.0.1:9001");
        QSignalSpy controls(&controller,&SharedRecorderController::sendControl), messages(&controller,&SharedRecorderController::message);
        controller.start();auto old=controls.first().first().toJsonObject();old["type"]="recorder_error";old["code"]="server_recorder_unavailable";
        controller.setContext(true,"next-room","next-session","ws://127.0.0.1:9001");controller.start();controller.receive(old);
        QVERIFY(controller.pending());QCOMPARE(messages.size(),0);
        controller.receive(QJsonObject{{"type","recorder_error"},{"code","server_recorder_unavailable"}});QCOMPARE(messages.size(),0);
    }
    void lateStopAckCannotFinishANewerStart() {
        SharedRecorderController controller;controller.setContext(true,"room","session","ws://127.0.0.1:9001");
        QSignalSpy controls(&controller,&SharedRecorderController::sendControl), messages(&controller,&SharedRecorderController::message);
        controller.start();controller.stop();auto stopped=controls.last().first().toJsonObject();stopped["type"]="recorder_result";stopped["state"]="off";
        controller.start();controller.receive(stopped);QVERIFY(controller.pending());QCOMPARE(messages.size(),0);
        controller.stop();auto current=controls.last().first().toJsonObject();current["type"]="recorder_result";current["state"]="off";controller.receive(current);QCOMPARE(messages.size(),1);
        controller.receive(current);QCOMPARE(messages.size(),1);
    }
    void serverManagedLaunchNeedsNoLocalEndpoint() {
        SharedRecorderController controller;
        controller.setServiceUrl(QUrl());
        controller.setContext(true,"room","session","ws://127.0.0.1:9001");
        QSignalSpy controls(&controller,&SharedRecorderController::sendControl), messages(&controller,&SharedRecorderController::message);
        controller.start();
        QJsonObject response{{"type","recorder_result"},{"state","starting"},{"managed",true},{"room","room"},{"session_id","session"},{"request_id",controls.first().first().toJsonObject().value("request_id")}};
        controller.receive(response);
        QVERIFY(!controller.pending());
        QCOMPARE(controls.size(),1);
        QVERIFY(messages.last().first().toString().contains(QStringLiteral("服务器已接管")));
        controller.receive(response);
        QCOMPARE(messages.size(),1);
    }
    void authorizationAndLateReplies() {
        SharedRecorderController controller;
        QSignalSpy controls(&controller,&SharedRecorderController::sendControl);
        controller.start();
        QCOMPARE(controls.size(),0);
        controller.setContext(true,"room","session","ws://127.0.0.1:9001");
        controller.start();
        QCOMPARE(controls.size(),1);
        const auto request = controls.first().first().toJsonObject();
        QVERIFY(controller.pending());
        controller.stop();
        QVERIFY(!controller.pending());
        QCOMPARE(controls.size(),2);
        controller.receive(grant(request));
        QCOMPARE(controls.size(),2);
        QVERIFY(!controller.pending());
    }
    void localEndpointRestriction() {
        SharedRecorderController controller;
        QSignalSpy controls(&controller,&SharedRecorderController::sendControl);
        controller.setServiceUrl(QUrl("http://example.com:18081"));
        controller.setContext(true,"room","session","ws://127.0.0.1:9001");
        controller.start();
        controller.receive(grant(controls.first().first().toJsonObject()));
        QCOMPARE(controls.size(),2);
        QCOMPARE(controls.last().first().toJsonObject().value("run_id").toString(),"unit-run");
        QVERIFY(!controller.pending());
    }
    void launchFailureUsesScopedCleanup() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server,&QTcpServer::newConnection,&server,[&server]{
            auto* socket = server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[socket]{
                socket->readAll();
                socket->write("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
                socket->disconnectFromHost();
            });
        });
        SharedRecorderController controller;
        QSignalSpy controls(&controller,&SharedRecorderController::sendControl);
        controller.setServiceUrl(QUrl(QString("http://127.0.0.1:%1").arg(server.serverPort())));
        controller.setContext(true,"room","session","ws://127.0.0.1:9001");
        controller.start();
        controller.receive(grant(controls.first().first().toJsonObject()));
        QTRY_COMPARE(controls.size(),2);
        const auto cleanup = controls.last().first().toJsonObject();
        QCOMPARE(cleanup.value("action").toString(),"stop");
        QCOMPARE(cleanup.value("run_id").toString(),"unit-run");
        QVERIFY(!controller.pending());
    }
    void successfulLaunchDoesNotClaimMediaConnected() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server,&QTcpServer::newConnection,&server,[&server]{
            auto* socket = server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[socket]{
                socket->readAll();
                const QByteArray body = "{\"run_id\":\"unit-run\",\"state\":\"starting\"}";
                socket->write("HTTP/1.1 202 Accepted\r\nContent-Length: "+QByteArray::number(body.size())+"\r\nConnection: close\r\nContent-Type: application/json\r\n\r\n"+body);
                socket->disconnectFromHost();
            });
        });
        SharedRecorderController controller;
        QSignalSpy controls(&controller,&SharedRecorderController::sendControl), messages(&controller,&SharedRecorderController::message);
        controller.setServiceUrl(QUrl(QString("http://127.0.0.1:%1").arg(server.serverPort())));
        controller.setContext(true,"room","session","ws://127.0.0.1:9001");
        controller.start();
        controller.receive(grant(controls.first().first().toJsonObject()));
        QTRY_VERIFY(!controller.pending());
        QCOMPARE(controls.size(),1);
        QCOMPARE(messages.size(),1);
        QVERIFY(messages.first().first().toString().contains(QStringLiteral("等待媒体连接")));
    }
};

QTEST_GUILESS_MAIN(ControllerTest)
#include "test_controller.moc"
