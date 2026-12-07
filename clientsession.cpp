#include "clientsession.h"
#include "apppaths.h"
#include <QHostAddress>
#include <QNetworkProxy>
#include <QJsonDocument>
#include <QJsonArray>
#include <QUuid>
#include "avatarstore.h"

ClientSession::ClientSession(QObject* parent):QObject(parent),url(AppPaths::signalUrl())
{
 connect(AvatarStore::instance(),&AvatarStore::needed,this,[this](const QString& user){
  if(!authenticated)return;profileQueue.insert(user);if(profilesScheduled)return;profilesScheduled=true;
  QTimer::singleShot(0,this,[this]{profilesScheduled=false;while(authenticated&&!profileQueue.isEmpty()){QJsonArray users;while(!profileQueue.isEmpty()&&users.size()<8){const auto identity=*profileQueue.begin();profileQueue.remove(identity);users.append(identity);}send(QJsonObject{{"type","profile_get"},{"users",users}});}});
 });
 socket.setMaxAllowedIncomingMessageSize(1024*1024);
 deadline.setSingleShot(true);deadline.setInterval(12000);
 reconnect.setSingleShot(true);heartbeat.setInterval(20000);
 connect(&socket,&QWebSocket::connected,this,[this]{
  QJsonObject request{{"type",registering?"auth_register":"auth_login"},{"user",username},{"password",password}};
  socket.sendTextMessage(QJsonDocument(request).toJson(QJsonDocument::Compact));
  emit status(registering?QStringLiteral("正在注册账号…"):QStringLiteral("正在登录…"));
 });
 connect(&socket,&QWebSocket::textMessageReceived,this,&ClientSession::receive);
 connect(&socket,&QWebSocket::disconnected,this,[this]{
  deadline.stop();heartbeat.stop();authenticated=false;avatarRequest.clear();profileQueue.clear();AvatarStore::instance()->reset();emit stateChanged();
  if(!manual&&!password.isEmpty()&&attempts<12){reconnect.start(qMin(15000,600*(1<<qMin(attempts++,5))));emit status(QStringLiteral("连接中断，正在重连账号服务…"));}
 });
 connect(&socket,&QWebSocket::errorOccurred,this,[this](QAbstractSocket::SocketError){emit status(QStringLiteral("账号服务连接失败：%1；地址 %2").arg(socket.errorString(),url));});
 connect(&deadline,&QTimer::timeout,this,[this]{emit status(QStringLiteral("连接/登录超时，请确认服务器已启动及地址正确：%1").arg(url));socket.abort();});
 connect(&reconnect,&QTimer::timeout,this,&ClientSession::open);
 connect(&heartbeat,&QTimer::timeout,this,[this]{send(QJsonObject{{"type","ping"}});});
}
ClientSession::~ClientSession(){socket.disconnect(this);socket.abort();}
void ClientSession::login(const QString& user,const QString& secret,bool registerFirst)
{
 logout();username=user.trimmed();password=secret;registering=registerFirst;attempts=0;
 if(username.isEmpty()||password.isEmpty()){emit status(QStringLiteral("请填写账号与密码。"));return;}
 manual=false;open();
}
void ClientSession::open()
{
 const QUrl address(url);if((address.scheme()!="ws"&&address.scheme()!="wss")||address.host().isEmpty()||!address.userInfo().isEmpty()){manual=true;emit status(QStringLiteral("业务地址无效，请检查 smartmeet.ini。"));return;}
 if(socket.state()!=QAbstractSocket::UnconnectedState)return;
 const QHostAddress host(address.host());
 const bool local=address.host()=="localhost"||host.isLoopback()||host.isInSubnet(QHostAddress("10.0.0.0"),8)||host.isInSubnet(QHostAddress("172.16.0.0"),12)||host.isInSubnet(QHostAddress("192.168.0.0"),16);
 socket.setProxy(local?QNetworkProxy::NoProxy:QNetworkProxy::DefaultProxy);
 deadline.start();emit status(QStringLiteral("连接账号服务：%1").arg(url));socket.open(address);
}
void ClientSession::logout()
{
 manual=true;reconnect.stop();deadline.stop();heartbeat.stop();authenticated=false;
 password.clear();username.clear();socket.abort();emit stateChanged();
 avatarRequest.clear();profileQueue.clear();AvatarStore::instance()->reset();
}
void ClientSession::send(const QJsonObject& value)
{
 if(authenticated)socket.sendTextMessage(QJsonDocument(value).toJson(QJsonDocument::Compact));
}
void ClientSession::receive(const QString& text)
{
 const auto value=QJsonDocument::fromJson(text.toUtf8()).object();const QString type=value.value("type").toString();
 if(type=="auth_registered"){registering=false;socket.sendTextMessage(QJsonDocument(QJsonObject{{"type","auth_login"},{"user",username},{"password",password}}).toJson(QJsonDocument::Compact));return;}
 if(type=="auth_ok"){
  deadline.stop();authenticated=true;registering=false;attempts=0;username=value.value("user").toString();AvatarStore::instance()->enable();AvatarStore::instance()->ensure(username);heartbeat.start();emit status(QStringLiteral("已登录：%1").arg(username));emit stateChanged();return;
 }
 if(type=="auth_fail"||type=="auth_required"){
  const QString reason=value.value("msg").toString(QStringLiteral("账号认证失败"));manual=true;password.clear();deadline.stop();socket.close();authenticated=false;emit stateChanged();emit status(reason);return;
 }
 if(authenticated){
  if(type=="profiles"||type=="profile_saved")AvatarStore::instance()->receive(value);
  if(!avatarRequest.isEmpty()&&value.value("request_id").toString()==avatarRequest&&(type=="profile_saved"||type=="profile_error")){avatarRequest.clear();emit avatarSaveFinished(type=="profile_saved",type=="profile_saved"?QStringLiteral("头像已保存，参会成员和记录会同步显示。"):QStringLiteral("头像保存失败：")+value.value("code").toString());}
  emit message(value);
 }
}

void ClientSession::setAvatar(const QString& avatar){
 if(!authenticated||!avatarRequest.isEmpty())return;avatarRequest=QUuid::createUuid().toString(QUuid::Id128);const QString identity=avatarRequest;
 send(QJsonObject{{"type","profile_set"},{"request_id",identity},{"avatar",avatar}});
 QTimer::singleShot(12000,this,[this,identity]{if(avatarRequest!=identity)return;avatarRequest.clear();emit avatarSaveFinished(false,QStringLiteral("头像保存超时，请稍后重试；当前仍展示已确认头像。"));});
}
