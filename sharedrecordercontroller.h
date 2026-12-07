#pragma once
#include <QObject>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QNetworkReply>
#include <QUrl>

class SharedRecorderController : public QObject {
    Q_OBJECT
public:
    explicit SharedRecorderController(QObject* parent = nullptr);
    ~SharedRecorderController() override;
    void setServiceUrl(const QUrl& url);
    void setContext(bool connected, const QString& room, const QString& session, const QString& signalUrl);
    void start();
    void stop();
    void receive(const QJsonObject& message);
    bool pending() const { return !requestId.isEmpty() || !launchReply.isNull(); }
signals:
    void sendControl(const QJsonObject& message);
    void message(const QString& text);
    void changed();
private:
    void cancelLaunch(const QString& run);
    void reset();
    QNetworkAccessManager network;
    QPointer<QNetworkReply> launchReply;
    QString roomId, sessionId, signalAddress, requestId, launchingRun, stopRequestId;
    bool connected = false;
    QUrl serviceAddress = QUrl(QStringLiteral("http://127.0.0.1:18081"));
};
