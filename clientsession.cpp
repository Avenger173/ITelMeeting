#include "clientsession.h"
#include "apppaths.h"
#include <QHostAddress>
#include <QNetworkProxy>
#include <QJsonDocument>
#include <QJsonArray>
#include <QUuid>
#include "avatarstore.h"

ClientSession::ClientSession(QObject* parent,const QString& credentialDirectory):QObject(parent),vault(credentialDirectory),url(AppPaths::signalUrl())
{
 connect(AvatarStore::instance(),&AvatarStore::needed,this,[this](const QString& user){
  if(!authenticated)return;profileQueue.insert(user);if(profilesScheduled)return;profilesScheduled=true;
  QTimer::singleShot(0,this,[this]{profilesScheduled=false;while(authenticated&&!profileQueue.isEmpty()){QJsonArray users;while(!profileQueue.isEmpty()&&users.size()<8){const auto identity=*profileQueue.begin();profileQueue.remove(identity);users.append(identity);}send(QJsonObject{{"type","profile_get"},{"users",users}});}});
 });
 socket.setMaxAllowedIncomingMessageSize(1024*1024);
 deadline.setSingleShot(true);deadline.setInterval(12000);
 reconnect.setSingleShot(true);heartbeat.setInterval(20000);
 connect(&socket,&QWebSocket::connected,this,[this]{
  QJsonObject request = resumeToken.isEmpty()
      ? QJsonObject{{"type",registering?"auth_register":"auth_login"},{"user",username},{"password",password},{"remember",true}}
      : QJsonObject{{"type","auth_resume"},{"token",resumeToken}};
  socket.sendTextMessage(QJsonDocument(request).toJson(QJsonDocument::Compact));
  emit status(registering?QStringLiteral("正在注册账号…"):resumeToken.isEmpty()?QStringLiteral("正在登录…"):QStringLiteral("正在恢复上次登录…"));
 });
 connect(&socket,&QWebSocket::textMessageReceived,this,&ClientSession::receive);
 connect(&socket,&QWebSocket::disconnected,this,[this]{
  deadline.stop();heartbeat.stop();authenticated=false;avatarRequest.clear();profileQueue.clear();AvatarStore::instance()->reset();emit stateChanged();
  if(!manual&&(!password.isEmpty()||!resumeToken.isEmpty())&&attempts<12){reconnect.start(qMin(15000,600*(1<<qMin(attempts++,5))));emit status(QStringLiteral("连接中断，正在重连账号服务…"));}
 });
 connect(&socket,&QWebSocket::errorOccurred,this,[this](QAbstractSocket::SocketError){emit status(QStringLiteral("账号服务连接失败：%1；地址 %2").arg(socket.errorString(),url));if(!authenticated)emit loginFailed();});
 connect(&deadline,&QTimer::timeout,this,[this]{emit status(QStringLiteral("连接/登录超时，请确认服务器已启动及地址正确：%1").arg(url));socket.abort();emit loginFailed();});
 connect(&reconnect,&QTimer::timeout,this,&ClientSession::open);
 connect(&heartbeat,&QTimer::timeout,this,[this]{send(QJsonObject{{"type","ping"}});});
}
ClientSession::~ClientSession(){socket.disconnect(this);socket.abort();}
void ClientSession::login(const QString& user,const QString& secret,bool registerFirst)
{
 resetConnection();username=user.trimmed();password=secret;resumeToken.clear();registering=registerFirst;attempts=0;
 if(username.isEmpty()||password.isEmpty()){emit status(QStringLiteral("请填写账号与密码。"));return;}
 manual=false;open();
}
bool ClientSession::restore(const QString& expectedUser)
{
 const auto saved=vault.load(url);if(saved.token.isEmpty()||(!expectedUser.isEmpty()&&saved.user!=expectedUser))return false;
 resetConnection();username=saved.user;resumeToken=saved.token;password.clear();registering=false;attempts=0;
 manual=false;emit stateChanged();open();return true;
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
void ClientSession::resetConnection()
{
 manual=true;reconnect.stop();deadline.stop();heartbeat.stop();authenticated=false;
 password.clear();resumeToken.clear();username.clear();socket.abort();emit stateChanged();
 avatarRequest.clear();profileQueue.clear();AvatarStore::instance()->reset();
}
void ClientSession::logout()
{
 vault.clear(url,resumeToken);
 manual=true;reconnect.stop();deadline.stop();heartbeat.stop();
 if(socket.state()==QAbstractSocket::ConnectedState){socket.sendTextMessage(QStringLiteral("{\"type\":\"auth_logout\"}"));socket.flush();socket.close();}
 else socket.abort();
 authenticated=false;password.clear();resumeToken.clear();username.clear();avatarRequest.clear();profileQueue.clear();AvatarStore::instance()->reset();emit stateChanged();emit status(QStringLiteral("已退出账号，本机自动登录已清除。"));
}
void ClientSession::send(const QJsonObject& value)
{
 if(authenticated)socket.sendTextMessage(QJsonDocument(value).toJson(QJsonDocument::Compact));
}
void ClientSession::receive(const QString& text)
{
 const auto value=QJsonDocument::fromJson(text.toUtf8()).object();const QString type=value.value("type").toString();
 if(type=="auth_logged_out"){socket.close();return;}
 if(type=="auth_logout_failed"){emit status(QStringLiteral("本机登录已清除，但服务端注销未确认；请稍后重新登录后再退出。"));return;}
 if(type=="auth_registered"){registering=false;socket.sendTextMessage(QJsonDocument(QJsonObject{{"type","auth_login"},{"user",username},{"password",password},{"remember",true}}).toJson(QJsonDocument::Compact));return;}
 if(type=="auth_ok"){
  deadline.stop();authenticated=true;registering=false;attempts=0;username=value.value("user").toString();
  const QString token=value.value("resume_token").toString();
  bool saved=true;
  if(!token.isEmpty()){resumeToken=token;password.clear();saved=vault.save(url,{username,resumeToken});}
  AvatarStore::instance()->enable();AvatarStore::instance()->ensure(username);heartbeat.start();emit status(QStringLiteral("已登录：%1").arg(username));emit stateChanged();
  if(!saved)emit status(QStringLiteral("已登录，但无法保存加密凭证；请检查 D:/SmartMeetData/Accounts 的写入权限。"));
  else if(resumeToken.isEmpty())emit status(QStringLiteral("已登录；服务端尚不支持自动登录，请更新 Go 信令服务。"));return;
 }
 if(type=="auth_fail"||type=="auth_required"){
  QString reason=value.value("msg").toString(QStringLiteral("账号认证失败"));
  if(value.value("code").toString()=="account_in_use"&&!resumeToken.isEmpty())reason+=QStringLiteral(" 本机登录状态已保留，关闭原客户端后可留空密码，点击登录重试。");
  if(value.value("code").toString()=="invalid_session"){vault.clear(url,resumeToken);resumeToken.clear();}
  manual=true;password.clear();deadline.stop();socket.close();authenticated=false;emit stateChanged();emit status(reason);emit loginFailed();return;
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
