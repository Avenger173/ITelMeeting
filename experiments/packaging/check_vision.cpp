#include "../../localvisionservice.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThread>
#include <QTextStream>

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    if (application.arguments().size() < 2 || application.arguments().size() > 3) return 2;
    const QString logs = application.arguments().at(1);
    LocalVisionService first, second;
    const QUrl firstAddress = first.start(logs), secondAddress = second.start(logs);
    if (application.arguments().contains("--expect-unavailable")) {
        return firstAddress.isEmpty() && secondAddress.isEmpty() ? 0 : 6;
    }
    if (firstAddress.isEmpty() || secondAddress.isEmpty() || firstAddress == secondAddress) return 3;
    QNetworkAccessManager network;
    auto health = [&](QUrl address) {
        address.setPath("/healthz");
        QNetworkRequest request(address);
        request.setTransferTimeout(300);
        auto* reply = network.get(request);
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        if (!reply->isFinished()) loop.exec();
        const QJsonObject result = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();
        return result;
    };
    QElapsedTimer deadline;
    deadline.start();
    bool ready = false;
    while (deadline.elapsed() < 30000) {
        const QJsonObject firstHealth = health(firstAddress), secondHealth = health(secondAddress);
        ready = firstHealth.value("segment_ready").toBool() && firstHealth.value("detect_ready").toBool()
                && secondHealth.value("segment_ready").toBool() && !firstHealth.value("llm_ready").toBool();
        if (ready) break;
        QCoreApplication::processEvents();
        QThread::msleep(100);
    }
    if (!ready) return 4;
    first.stop();
    if (!health(secondAddress).value("segment_ready").toBool()) return 5;
    second.stop();
    QTextStream(stdout) << "Qt packaged vision launch, dual ownership and shutdown passed\n";
    return 0;
}
