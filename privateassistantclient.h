#pragma once
#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QTimer>

class PrivateAssistantClient : public QObject {
    Q_OBJECT
public:
    explicit PrivateAssistantClient(QObject* parent = nullptr);
    void setContext(bool connected, const QString& room, const QString& session);
    void resetThread();
    void save(const QString& thread, const QString& question, const QString& answer, const QString& provider, const QString& model);
    void retry();
    void restore(bool earlier = false);
    void receive(const QJsonObject& response);
    bool busy() const { return !requestId.isEmpty(); }
    bool unsaved() const { return !pendingSave.isEmpty(); }
    bool hasEarlier() const { return more; }
signals:
    void sendRequest(const QJsonObject& request);
    void historyReady(const QJsonArray& turns, const QString& thread, bool earlier);
    void statusChanged(const QString& status);
    void changed();
private:
    void send(QJsonObject request);
    QString roomId, sessionId, requestId, selectedThread;
    QJsonObject pendingSave;
    QTimer timeout;
    qint64 beforeId = 0;
    bool connected = false, loadingEarlier = false, saving = false, more = false;
};
