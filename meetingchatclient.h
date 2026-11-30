#pragma once
#include <QObject>
#include <QJsonObject>
#include <QMap>
#include <QTimer>

class MeetingChatClient : public QObject {
    Q_OBJECT
public:
    explicit MeetingChatClient(QObject* parent = nullptr, const QString& recordType = QStringLiteral("chat"));
    void join(const QString& room, const QString& session);
    void disconnect();
    void synchronize();
    void receive(const QJsonObject& message);
    qint64 cursor() const { return lastSequence; }
    QString session() const { return sessionId; }

signals:
    void sendRequest(const QJsonObject& request);
    void messageReady(const QJsonObject& message);
    void sessionChanged();
    void statusChanged(const QString& status);

private:
    void requestPage(qint64 through = -1);
    void flushMessages();
    void fail(const QString& detail);
    QString roomId;
    QString sessionId;
    QString requestId;
    qint64 lastSequence = 0;
    qint64 highestObserved = 0;
    qint64 requestedAfter = 0;
    qint64 requestedThrough = -1;
    bool connected = false;
    QMap<qint64,QJsonObject> buffered;
    QTimer timeout;
    QString recordType;
};
