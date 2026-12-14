#pragma once
#include <QObject>
#include <QWebSocket>
#include <QJsonObject>
#include <QTimer>
#include <QSet>
#include "loginvault.h"

class ClientSession : public QObject {
 Q_OBJECT
public:
 explicit ClientSession(QObject* parent=nullptr, const QString& credentialDirectory = {});
 ~ClientSession() override;
 bool ready() const {return authenticated;}
 QString user() const {return username;}
 QString endpoint() const {return url;}
 QWebSocket* transport() {return &socket;}
 void login(const QString& user,const QString& password,bool registerFirst=false);
 bool restore(const QString& expectedUser = {});
 void logout();
 void send(const QJsonObject& message);
 void setAvatar(const QString& avatar);
 bool savingAvatar() const {return !avatarRequest.isEmpty();}
signals:
 void stateChanged();
 void message(const QJsonObject& message);
 void status(const QString& message);
 void avatarSaveFinished(bool success,const QString& message);
 void loginFailed();
private:
 void open();
 void receive(const QString& text);
 void resetConnection();
 LoginVault vault;
 QWebSocket socket;
 QTimer heartbeat,reconnect,deadline;
 QString username,password,url,resumeToken;
 bool authenticated=false,manual=true,registering=false;
 int attempts=0;
 QSet<QString> profileQueue;
 bool profilesScheduled=false;
 QString avatarRequest;
};
