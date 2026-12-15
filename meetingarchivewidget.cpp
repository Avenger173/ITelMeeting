#include "meetingarchivewidget.h"
#include "meetingsummarydialog.h"
#include "apppaths.h"
#include "assistanttext.h"
#include "avatarstore.h"
#include <QNetworkProxy>
#include <QHostAddress>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLockFile>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSplitter>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

static QString recordingIndex(){return QStringLiteral("D:/SmartMeetData/Archives/local-recordings.json");}
static QJsonObject recordingData(){QFile file(recordingIndex());if(!file.open(QIODevice::ReadOnly))return {};return QJsonDocument::fromJson(file.readAll()).object();}

MeetingArchiveWidget::MeetingArchiveWidget(QWidget* parent):QWidget(parent)
{
 setObjectName("meetingArchivePage");
 auto baseFont=font();baseFont.setPointSize(10);setFont(baseFont);
 setStyleSheet(QStringLiteral("QWidget#meetingArchivePage {background:#0c1423;color:#e9effa;} QLabel {color:#d8e1ef;} QLineEdit,QTextBrowser,QListWidget {background:#111e32;color:#edf2fb;border:1px solid #395178;padding:8px;selection-background-color:#375a9e;} QPushButton {background:#1b2b43;color:#edf2fb;border:1px solid #395178;border-radius:5px;padding:8px;} QPushButton:disabled{color:#72829d;} QTabBar::tab {background:#1b2b43;color:#ccd8eb;padding:10px;} QTabBar::tab:selected{background:#375a9e;} QScrollBar:vertical{background:#101b2d;width:12px;} QScrollBar::handle:vertical{background:#6e86ad;min-height:30px;}"));
 auto* layout=new QVBoxLayout(this);
 auto* heading=new QLabel(QStringLiteral("会议记录 · 按场次独立保存"),this);layout->addWidget(heading);
 auto* auth=new QHBoxLayout;
 username=new QLineEdit(this);username->setPlaceholderText(QStringLiteral("账号"));username->setObjectName("archiveUsername");
 password=new QLineEdit(this);password->setEchoMode(QLineEdit::Password);password->setPlaceholderText(QStringLiteral("密码（仅内存使用）"));password->setObjectName("archivePassword");
 login=new QPushButton(QStringLiteral("登录查看"),this);login->setObjectName("archiveLogin");
 auth->addWidget(username);auth->addWidget(password);auth->addWidget(login);layout->addLayout(auth);
 url=AppPaths::signalUrl();
 const QHostAddress host(QUrl(url).host());const bool local=QUrl(url).host()=="localhost"||host.isLoopback()||host.isInSubnet(QHostAddress("10.0.0.0"),8)||host.isInSubnet(QHostAddress("172.16.0.0"),12)||host.isInSubnet(QHostAddress("192.168.0.0"),16);
 socket.setProxy(local?QNetworkProxy::NoProxy:QNetworkProxy::DefaultProxy);
 server=new QLabel(QStringLiteral("业务服务器：")+url,this);server->setTextFormat(Qt::PlainText);layout->addWidget(server);
 auto* actions=new QHBoxLayout;
 auto* refresh=new QPushButton(QStringLiteral("刷新会议列表"),this);next=new QPushButton(QStringLiteral("更早的会议"),this);
 moreRecords=new QPushButton(QStringLiteral("加载下一页记录"),this);documents=new QPushButton(QStringLiteral("会议总结与纪要"),this);
 auto* attach=new QPushButton(QStringLiteral("关联本机录像"),this);
 for(auto* button:{refresh,next,moreRecords,documents,attach})actions->addWidget(button);layout->addLayout(actions);
 auto* splitter=new QSplitter(this);meetings=new QListWidget(splitter);meetings->setObjectName("archiveMeetings");meetings->setMaximumWidth(330);
 meetings->setIconSize(QSize(32,32));connect(AvatarStore::instance(),&AvatarStore::changed,meetings,[this](const QString& user){for(int index=0;index<meetings->count();++index){auto* item=meetings->item(index);const auto owner=item->data(Qt::UserRole).toString();if(user.isEmpty()||user==owner)item->setIcon(AvatarStore::instance()->icon(owner));}});
 tabs=new QTabWidget(splitter);tabs->setObjectName("archiveTabs");
 for(const auto& title:{QStringLiteral("概览"),QStringLiteral("聊天"),QStringLiteral("转写"),QStringLiteral("总结与纪要"),QStringLiteral("我的AI问答"),QStringLiteral("本机录像")}){
  auto* view=new QTextBrowser(tabs);view->setOpenLinks(false);view->setOpenExternalLinks(false);views.append(view);tabs->addTab(view,title);
  view->setDocument(new AssistantDocument(view));
 }
 connect(views[5],&QTextBrowser::anchorClicked,this,[this](const QUrl& link){
  if(link.scheme()!="local-recording")return;bool valid=false;const int index=link.path().toInt(&valid);
  const auto files=recordingData().value(user+"/"+selected.value("session_id").toString()).toArray();
  if(!valid||index<0||index>=files.size())return;const QString path=files[index].toString();
  if(!QStringList{"mp4","mkv","flv","mov","webm","avi"}.contains(QFileInfo(path).suffix().toLower())||!QFileInfo(path).isFile())return;
  QDesktopServices::openUrl(QUrl::fromLocalFile(path));
 });
 splitter->addWidget(meetings);splitter->addWidget(tabs);splitter->setStretchFactor(1,1);layout->addWidget(splitter,1);
 status=new QLabel(QStringLiteral("登录后查看本人参与的会议；查看历史不会带入当前助手。录像仅关联本机文件，不上传。"),this);status->setObjectName("archiveStatus");status->setWordWrap(true);status->setTextFormat(Qt::PlainText);layout->addWidget(status);
 connect(login,&QPushButton::clicked,this,[this]{
  if(external)return;
  if(connected){disconnectAccount();return;}
  if(username->text().trimmed().isEmpty()||password->text().isEmpty()){status->setText(QStringLiteral("请填写账号与密码。"));return;}
  socket.abort();login->setEnabled(false);socket.open(QUrl(url));
 });
 connect(&socket,&QWebSocket::connected,this,[this]{socket.sendTextMessage(QJsonDocument(QJsonObject{{"type","auth_login"},{"user",username->text().trimmed()},{"password",password->text()}}).toJson(QJsonDocument::Compact));});
 connect(&socket,&QWebSocket::textMessageReceived,this,[this](const QString& text){receive(QJsonDocument::fromJson(text.toUtf8()).object());});
 connect(&socket,&QWebSocket::disconnected,this,[this]{if(!external){connected=false;reset();username->setEnabled(true);password->setEnabled(true);login->setEnabled(true);login->setText(QStringLiteral("登录查看"));}});
 connect(&socket,&QWebSocket::errorOccurred,this,[this](QAbstractSocket::SocketError){login->setEnabled(true);status->setText(QStringLiteral("连接失败：%1；地址 %2").arg(socket.errorString(),url));});
 connect(refresh,&QPushButton::clicked,this,[this]{list();});connect(next,&QPushButton::clicked,this,[this]{list(true);});
 connect(meetings,&QListWidget::currentRowChanged,this,[this]{select();});connect(tabs,&QTabWidget::currentChanged,this,[this]{loadSection();});
 connect(moreRecords,&QPushButton::clicked,this,[this]{loadSection(true);});connect(documents,&QPushButton::clicked,this,&MeetingArchiveWidget::openDocuments);
 connect(attach,&QPushButton::clicked,this,[this]{
  if(!connected||selected.isEmpty())return;
  QString error;const QString directory=AppPaths::recordingsDirectory(&error);
  const QString path=QFileDialog::getOpenFileName(this,QStringLiteral("关联本机录像（不上传）"),directory,QStringLiteral("视频 (*.mp4 *.mkv *.flv *.mov *.webm *.avi)"));
  if(!path.isEmpty())addRecording(user,selected.value("session_id").toString(),path);
 });
 auto* heartbeat=new QTimer(this);heartbeat->setInterval(20000);connect(heartbeat,&QTimer::timeout,this,[this]{if(!external&&connected)socket.sendTextMessage("{\"type\":\"ping\"}");});heartbeat->start();
 next->setEnabled(false);moreRecords->setEnabled(false);documents->setEnabled(false);
 socket.setMaxAllowedIncomingMessageSize(1024*1024);
}
MeetingArchiveWidget::~MeetingArchiveWidget(){socket.disconnect(this);socket.abort();}

void MeetingArchiveWidget::setWorkspaceOnly(){workspaceOnly=true;username->hide();password->hide();login->hide();}

void MeetingArchiveWidget::refreshRecent()
{
    if (!connected) return;
    if (selected.isEmpty()) {
        list();
        return;
    }
    requests.remove(requests.key("recent"));
    track(QJsonObject{{"type","archive_list"},{"request_id",QUuid::createUuid().toString(QUuid::Id128)}}, "recent");
}

bool MeetingArchiveWidget::selectSession(const QString& sessionId)
{
    if (!connected || sessionId.isEmpty()) return false;
    for (int index = 0; index < records.size(); ++index) {
        if (records.at(index).toObject().value("session_id").toString() != sessionId) continue;
        if (meetings->currentRow() == index) {
            tabs->setCurrentIndex(0);
        } else {
            const QSignalBlocker blocker(tabs);
            tabs->setCurrentIndex(0);
            meetings->setCurrentRow(index);
        }
        return true;
    }
    return false;
}

void MeetingArchiveWidget::reset(){
 if(!summaryRequest.isEmpty())send(QJsonObject{{"type","ai_cancel"}});
 summaryRequest.clear();requests.clear();selected={};records={};privateHtml.clear();meetings->clear();for(auto* view:views)view->clear();
 listBefore=after=beforePrivate=0;privateThread.clear();canEdit=false;next->setEnabled(false);documents->setEnabled(false);moreRecords->setEnabled(false);
 if(summary)summary->setContext(false,{}, {},false,false);
}
void MeetingArchiveWidget::setExternal(bool available,const QString& identity){
 if(external==available&&user==identity&&connected==available){if(available&&selected.isEmpty())list();return;}
 socket.abort();reset();external=available;connected=available;user=identity;
 username->setEnabled(!available);password->setEnabled(!available);password->clear();login->setEnabled(!available);
 login->setText(available?QStringLiteral("使用当前会议登录"):QStringLiteral("登录查看"));
 if(available){username->setText(identity);list();}
 else status->setText(QStringLiteral("请先在个人页面登录软件账号，无需单独登录档案服务。"));
}
void MeetingArchiveWidget::disconnectAccount(){reset();socket.abort();external=connected=false;user.clear();password->clear();username->setEnabled(true);password->setEnabled(true);login->setEnabled(true);login->setText(QStringLiteral("登录查看"));}
void MeetingArchiveWidget::send(QJsonObject value){
 if(!connected)return;
 if(external)emit request(value);else socket.sendTextMessage(QJsonDocument(value).toJson(QJsonDocument::Compact));
}
void MeetingArchiveWidget::track(QJsonObject value,const QString& section){
 if(requests.size()>=8){status->setText(QStringLiteral("已有记录正在读取，请稍候再刷新。"));return;}
 const QString identity=value.value("request_id").toString();requests[identity]=section;
 QTimer::singleShot(12000,this,[this,identity]{
  const auto pending=requests.take(identity);
  if(pending.isEmpty())return;
  status->setText(QStringLiteral("档案读取超时，可刷新重试；不会把失败当成无记录。"));openWhenReady=false;
  if(pending=="list"&&records.isEmpty())emit recentChanged({},QStringLiteral("加载超时，点击“查看全部”重试。"));
 });
 send(value);
}
void MeetingArchiveWidget::list(bool more){
 if(!connected){status->setText(QStringLiteral("请先在个人页面登录软件账号，无需单独登录档案服务。"));if(workspaceOnly)emit loginRequested();return;}
 if(!more){reset();listBefore=0;listBoundary.clear();emit recentChanged({},QStringLiteral("正在读取会议记录…"));}
 const QString identity=QUuid::createUuid().toString(QUuid::Id128);
 track(QJsonObject{{"type","archive_list"},{"request_id",identity},{"before",more?listBefore:0},{"before_session",more?listBoundary:QString()}},"list");
}
void MeetingArchiveWidget::select(){
 const int row=meetings->currentRow();if(row<0||row>=records.size())return;
 if(!summaryRequest.isEmpty())send(QJsonObject{{"type","ai_cancel"}});
 summaryRequest.clear();selected=records[row].toObject();requests.clear();canEdit=false;after=beforePrivate=0;privateThread.clear();
 documentsReady=openWhenReady=false;
 privateHtml.clear();
 for(auto* view:views)view->clear();
 if(summary)summary->setContext(false,{}, {},false,false);
 documents->setEnabled(true);loadSection();
}
void MeetingArchiveWidget::loadSection(bool more){
 if(!connected||selected.isEmpty())return;
 const int index=tabs->currentIndex();
 if(index==5){renderRecordings();return;}
 if(!more){after=beforePrivate=0;privateThread.clear();views[index]->clear();if(index==4)privateHtml.clear();}
 const QString section=QStringList{"overview","chat","transcript","documents","private"}[index];
 const QString identity=QUuid::createUuid().toString(QUuid::Id128);
 moreRecords->setEnabled(false);
 track(QJsonObject{{"type","archive_detail"},{"request_id",identity},{"session_id",selected.value("session_id")},{"section",section},{"after",after},{"before",beforePrivate},{"thread_id",privateThread}},section);
}
void MeetingArchiveWidget::receive(const QJsonObject& value){
 const QString kind=value.value("type").toString();
 if(kind=="auth_ok"&&!external){connected=true;user=value.value("user").toString();username->setEnabled(false);password->setEnabled(false);password->clear();login->setText(QStringLiteral("退出档案账号"));login->setEnabled(true);list();return;}
 if(kind=="auth_fail"){status->setText(QStringLiteral("登录失败：")+value.value("msg").toString());password->clear();socket.close();login->setEnabled(true);return;}
 if(kind=="ai_summary"||kind=="ai_error"){
  if(value.value("request_id").toString()!=summaryRequest||value.value("session_id")!=selected.value("session_id"))return;
  summaryRequest.clear();if(summary){summary->finishGeneration(value);summary->setContext(connected,selected.value("room").toString(),selected.value("session_id").toString(),canEdit,false);}if(kind=="ai_summary"&&tabs->currentIndex()==3)loadSection();return;
 }
 if(kind.startsWith("meeting_summary")||kind.startsWith("meeting_minutes")){if(summary)summary->receive(value);if(value.value("session_id")==selected.value("session_id")&&tabs->currentIndex()==3&&(kind=="meeting_minutes_saved"||kind=="meeting_minutes_updated"||kind=="meeting_summary_updated"))loadSection();return;}
 const QString identity=value.value("request_id").toString();if(!requests.contains(identity))return;
 const QString section=requests.take(identity);
 if(kind=="archive_error"){
  status->setText(QStringLiteral("档案请求未完成：")+value.value("code").toString());
  if(section=="list"&&records.isEmpty())emit recentChanged({},QStringLiteral("无法加载记录，点击“查看全部”重试。"));
  return;
 }
 if(kind=="archive_list"){
  const QSignalBlocker blocker(meetings);
  auto page=value.value("meetings").toArray();
  bool hasMore=value.value("has_more").toBool();
  if(section=="recent"){
   if(hasMore&&!page.isEmpty()){
    const auto boundary=page.last().toObject().value("session_id");
    for(int index=0;index<records.size();++index){
     if(records.at(index).toObject().value("session_id")!=boundary)continue;
     for(int older=index+1;older<records.size();++older)page.append(records.at(older));
     hasMore=next->isEnabled();
     break;
    }
   }
   records={};meetings->clear();listBefore=0;listBoundary.clear();
  }
  for(const auto& entry:page){
   const auto row=entry.toObject();records.append(row);const QString state=row.value("state").toString();
   const QString owner=row.value("owner").toString();auto* item=new QListWidgetItem(AvatarStore::instance()->icon(owner),QDateTime::fromMSecsSinceEpoch(row.value("started_ms").toInteger()).toString("yyyy-MM-dd HH:mm:ss")+"\n"+QStringLiteral("房间 ")+row.value("room").toString()+" · "+(state=="active"?QStringLiteral("进行中"):state=="ended"?QStringLiteral("已结束"):state=="legacy"?QStringLiteral("旧数据/结束未知"):QStringLiteral("服务中断")),meetings);item->setData(Qt::UserRole,owner);item->setToolTip(owner.isEmpty()?QStringLiteral("旧会议发起人未知"):QStringLiteral("发起人：")+owner);
  }
  if(!records.isEmpty()){listBefore=records.last().toObject().value("started_ms").toInteger();listBoundary=records.last().toObject().value("session_id").toString();}next->setEnabled(hasMore);
  if(section=="recent"){
   for(int index=0;index<records.size();++index){
    if(records.at(index).toObject().value("session_id")==selected.value("session_id")){
     selected=records.at(index).toObject();
     meetings->setCurrentRow(index);
     break;
    }
   }
  }
  emit recentChanged(records,{});
  if(section=="recent")return;
  status->setText(QStringLiteral("已加载 %1 场本人参与的会议。不同场次分别保存，历史不会自动进入当前问答。").arg(records.size()));return;
 }
 if(kind!="archive_detail"||value.value("session_id")!=selected.value("session_id"))return;
 if(section!=QStringList{"overview","chat","transcript","documents","private","recordings"}[tabs->currentIndex()])return;
 const auto data=value.value("data").toObject();QStringList text;
 if(section=="overview"){
  text<<QStringLiteral("房间：")+selected.value("room").toString()<<QStringLiteral("开始：")+QDateTime::fromMSecsSinceEpoch(selected.value("started_ms").toInteger()).toString("yyyy-MM-dd HH:mm:ss");
  text<<QStringLiteral("结束：")+(selected.value("ended_ms").toInteger()>0?QDateTime::fromMSecsSinceEpoch(selected.value("ended_ms").toInteger()).toString("yyyy-MM-dd HH:mm:ss"):QStringLiteral("进行中或旧数据未记录；以列表状态为准"));
  text<<QStringLiteral("场次：")+selected.value("session_id").toString()<<QStringLiteral("发起人：")+data.value("owner").toString()<<QStringLiteral("已确认参与成员：");for(const auto& member:data.value("members").toArray())text<<member.toString();
  QString overview=QStringLiteral("<h3>房间 %1</h3><p>%2</p><p>发起人：%3 %4</p><h4>参会成员</h4>").arg(selected.value("room").toString().toHtmlEscaped(),text.mid(1,3).join("<br>").toHtmlEscaped().replace("&lt;br&gt;","<br>"),AvatarStore::instance()->html(views[0]->document(),data.value("owner").toString()),data.value("owner").toString().toHtmlEscaped());
  for(const auto& member:data.value("members").toArray())overview+=QStringLiteral("<p>%1 %2</p>").arg(AvatarStore::instance()->html(views[0]->document(),member.toString()),member.toString().toHtmlEscaped());views[0]->setHtml(overview+QStringLiteral("<p>头像展示账号当前设置，不代表会议当时的照片。新场次不继承旧上下文；本机录像不上传。</p>"));
 }else if(section=="documents"){
  documentsReady=true;
  canEdit=data.value("can_edit").toBool();text<<QStringLiteral("总结是共享草稿；纪要为人工整理，不代表正式审批。");
  for(const auto& summaryValue:data.value("summaries").toArray()){
   const auto record=summaryValue.toObject();text<<QStringLiteral("\n会议总结 #%1").arg(record.value("id").toInteger());
   const auto body=record.value("summary").toObject();for(const QString& key:{QString("topics"),QString("progress"),QString("decisions"),QString("open_questions")})for(const auto& point:body.value(key).toArray())text<<"• "+point.toObject().value("text").toString();
  }
  const auto minutes=data.value("record").toObject().value("minutes").toObject();if(!minutes.isEmpty()){text<<QStringLiteral("\n人工纪要 v%1").arg(minutes.value("revision").toInteger());const auto doc=minutes.value("document").toObject();for(const QString& key:{QString("title"),QString("progress"),QString("problems"),QString("decisions"),QString("tasks"),QString("open_questions")})text<<doc.value(key).toString();}
  if(!canEdit)text<<QStringLiteral("会后由原发起人生成/编辑；其他参与者可查看与导出。进行中的会议请在会中操作。");views[3]->setPlainText(text.join('\n'));
  if(openWhenReady){openWhenReady=false;openDocuments();}
 }else{
  const bool personal=section=="private";const auto rows=data.value(personal?"turns":"messages").toArray();
  for(const auto& rowValue:rows){const auto row=rowValue.toObject();if(personal)text<<QDateTime::fromMSecsSinceEpoch(row.value("ts").toInteger()).toString("MM-dd HH:mm:ss")+QStringLiteral(" 我：")+row.value("question").toString()<<QStringLiteral("AI（历史，未重新核验）：")+row.value("answer").toString();else text<<QString("[%1] %2 · %3").arg(row.value("seq").toInteger()).arg(row.value("user").toString(),row.value("content").toString());}
  const int index=personal?4:section=="chat"?1:2;
  if(personal){QString rendered;for(const auto& rowValue:rows){const auto row=rowValue.toObject();rendered+=QStringLiteral("<p style='color:#a7bbd8'>%1 %2 · 我</p><p>%3</p><p style='color:#a7bbd8'>%4 AI · 历史回答，未重新核验</p>%5<hr>").arg(AvatarStore::instance()->html(views[index]->document(),user),QDateTime::fromMSecsSinceEpoch(row.value("ts").toInteger()).toString("MM-dd HH:mm:ss"),row.value("question").toString().toHtmlEscaped().replace('\n',"<br>"),AvatarStore::instance()->html(views[index]->document(),"@assistant"),AssistantText::markdown(row.value("answer").toString()));}privateHtml=rendered+privateHtml;views[index]->setHtml(privateHtml);}
  else for(const auto& rowValue:rows){const auto row=rowValue.toObject();const QString identity=row.value("user").toString();const qint64 stamp=row.value(section=="chat"?"ts":"start_ms").toInteger();views[index]->append(QStringLiteral("<p>%1 <b>%2</b> · %3 · #%4</p><p>%5</p>").arg(AvatarStore::instance()->html(views[index]->document(),identity),identity.toHtmlEscaped(),QDateTime::fromMSecsSinceEpoch(stamp).toString("HH:mm:ss"),QString::number(row.value("seq").toInteger()),row.value("content").toString().toHtmlEscaped().replace('\n',"<br>")));}
  after=data.value("next_seq").toInteger();beforePrivate=data.value("next_before_id").toInteger();privateThread=data.value("thread_id").toString();
  moreRecords->setEnabled(data.value("has_more").toBool());if(rows.isEmpty())views[index]->setPlainText(personal?QStringLiteral("本场没有本人已保存问答。这里不会展示他人的私人对话，也不会跨场恢复。"):QStringLiteral("本场尚无已保存记录。未开启转写的语音不能事后补录。"));
 }
 status->setText(QStringLiteral("已读取所选场次；不会改变当前助手的对话记忆。"));
}
void MeetingArchiveWidget::openDocuments(){
 if(selected.isEmpty()||!connected)return;
 if(tabs->currentIndex()!=3)tabs->setCurrentIndex(3);
 if(!documentsReady){openWhenReady=true;return;}
 if(!summary){summary=new MeetingSummaryDialog(this);
  auto forward=[this](QJsonObject value){value["archive"]=true;send(value);};
  connect(summary,&MeetingSummaryDialog::requestHistory,this,forward);connect(summary,&MeetingSummaryDialog::requestMinutes,this,forward);
  connect(summary,&MeetingSummaryDialog::generateRequested,this,[this]{
   if(!canEdit||!summaryRequest.isEmpty())return;
   summaryRequest=QUuid::createUuid().toString(QUuid::Id128);const QString expected=summaryRequest;
   summary->setContext(connected,selected.value("room").toString(),selected.value("session_id").toString(),canEdit,true);
   send(QJsonObject{{"type","ai_request"},{"operation","summary"},{"archive",true},{"mode","meeting"},{"room",selected.value("room")},{"session_id",selected.value("session_id")},{"request_id",summaryRequest},{"thread_id",QUuid::createUuid().toString(QUuid::Id128)},{"message","Generate meeting summary"},{"history",QJsonArray{}}});
   QTimer::singleShot(190000,this,[this,expected]{if(summaryRequest!=expected)return;summaryRequest.clear();send(QJsonObject{{"type","ai_cancel"}});summary->finishGeneration(QJsonObject{{"type","ai_error"},{"code","agent_timeout"}});summary->setContext(connected,selected.value("room").toString(),selected.value("session_id").toString(),canEdit,false);});
  });
 }
 summary->setContext(connected,selected.value("room").toString(),selected.value("session_id").toString(),canEdit,!summaryRequest.isEmpty());summary->openSummary();
}
void MeetingArchiveWidget::addRecording(const QString& identity,const QString& session,const QString& path){
 if(identity.isEmpty()||session.isEmpty()||!QFileInfo(path).isFile()||!QStringList{"mp4","mkv","flv","mov","webm","avi"}.contains(QFileInfo(path).suffix().toLower()))return;
 if(!QDir().mkpath(QFileInfo(recordingIndex()).absolutePath()))return;
 QLockFile guard(recordingIndex()+".lock");if(!guard.tryLock(50)){status->setText(QStringLiteral("本机录像索引繁忙；视频文件未受影响，可稍后手动关联。"));return;}
 auto data=recordingData();const QString key=identity+"/"+session;auto files=data.value(key).toArray();if(!files.contains(QFileInfo(path).absoluteFilePath()))files.append(QFileInfo(path).absoluteFilePath());data[key]=files;
 if(!QDir().mkpath(QFileInfo(recordingIndex()).absolutePath()))return;QSaveFile file(recordingIndex());if(file.open(QIODevice::WriteOnly)){const auto bytes=QJsonDocument(data).toJson();if(file.write(bytes)==bytes.size())file.commit();}
 if(selected.value("session_id").toString()==session&&user==identity)renderRecordings();
}
void MeetingArchiveWidget::renderRecordings(){
 const auto files=recordingData().value(user+"/"+selected.value("session_id").toString()).toArray();QStringList lines{QStringLiteral("仅本机文件索引，不上传、不对其他成员提供下载；可通过工作台的本地录制目录查找文件。")};
 QString html="<p>"+lines.join('\n').toHtmlEscaped()+"</p>";
 for(int index=0;index<files.size();++index){const QString path=files[index].toString();html+=QFileInfo::exists(path)?QStringLiteral("<p><a href='local-recording:%1'>打开录像：%2</a></p>").arg(index).arg(path.toHtmlEscaped()):"<p>文件不存在："+path.toHtmlEscaped()+"</p>";}
 views[5]->setHtml(html);moreRecords->setEnabled(false);
}
