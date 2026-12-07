#pragma once
#include <QObject>
#include <QWebSocket>
#include <QJsonObject>
#include <QTimer>
#include <QSet>

class ClientSession : public QObject {
 Q_OBJECT
public:
 explicit ClientSession(QObject* parent=nullptr);
 ~ClientSession() override;
 bool ready() const {return authenticated;}
 QString user() const {return username;}
 QString endpoint() const {return url;}
 QWebSocket* transport() {return &socket;}
 void login(const QString& user,const QString& password,bool registerFirst=false);
 void logout();
 void send(const QJsonObject& message);
 void setAvatar(const QString& avatar);
 bool savingAvatar() const {return !avatarRequest.isEmpty();}
signals:
 void stateChanged();
 void message(const QJsonObject& message);
 void status(const QString& message);
 void avatarSaveFinished(bool success,const QString& message);
private:
 void open();
 void receive(const QString& text);
 QWebSocket socket;
 QTimer heartbeat,reconnect,deadline;
 QString username,password,url;
 bool authenticated=false,manual=true,registering=false;
 int attempts=0;
 QSet<QString> profileQueue;
 bool profilesScheduled=false;
 QString avatarRequest;
};
