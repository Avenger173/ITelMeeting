#include "meetingarchivewidget.h"
#include "meetingsummarydialog.h"
#include "apppaths.h"
#include "assistanttext.h"
#include "avatarstore.h"
#include "desktopstyle.h"
#include <QScrollBar>
#include <QResizeEvent>
#include <QTabBar>
#include <QNetworkProxy>
#include <QHostAddress>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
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
#include <QStyleHints>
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
 auto* layout=new QVBoxLayout(this);
 layout->setContentsMargins(16,12,16,12);
 layout->setSpacing(10);
 auto* header=new QHBoxLayout;
 auto* heading=DesktopStyle::label("会议记录","heading",this);
 auto* refresh=DesktopStyle::button("刷新列表","archiveRefresh","link",this);
 back=DesktopStyle::button("返回列表","archiveBack","link",this);
 selectionLabel=DesktopStyle::label("","secondary",this);
 selectionLabel->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
 selectionLabel->setWordWrap(false);
 header->addWidget(back);
 header->addWidget(heading);
 header->addWidget(selectionLabel,1);
 header->addWidget(refresh);
 layout->addLayout(header);
 auto* auth=new QHBoxLayout;
 username=new QLineEdit(this);username->setPlaceholderText("账号");username->setObjectName("archiveUsername");
 password=new QLineEdit(this);password->setEchoMode(QLineEdit::Password);password->setPlaceholderText("密码（仅内存使用）");password->setObjectName("archivePassword");
 login=DesktopStyle::button("登录查看","archiveLogin","primary",this);
 auth->addWidget(username);auth->addWidget(password);auth->addWidget(login);layout->addLayout(auth);
 url=AppPaths::signalUrl();
 const QHostAddress host(QUrl(url).host());const bool local=QUrl(url).host()=="localhost"||host.isLoopback()||host.isInSubnet(QHostAddress("10.0.0.0"),8)||host.isInSubnet(QHostAddress("172.16.0.0"),12)||host.isInSubnet(QHostAddress("192.168.0.0"),16);
 socket.setProxy(local?QNetworkProxy::NoProxy:QNetworkProxy::DefaultProxy);
 server=DesktopStyle::label("业务服务器："+url,"hint",this);
 layout->addWidget(server);
 auto* splitter=new QSplitter(Qt::Horizontal,this);
 splitter->setHandleWidth(10);
 splitter->setChildrenCollapsible(false);
 listPane=new QWidget(splitter);
 auto* listLayout=new QVBoxLayout(listPane);
 listLayout->setContentsMargins(0,0,0,0);
 meetings=new QListWidget(listPane);
 meetings->setObjectName("archiveMeetings");
 meetings->setAccessibleName("我参加的会议，按开始时间排列");
 meetings->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
 meetings->setTextElideMode(Qt::ElideRight);
 meetings->setSpacing(2);
 next=DesktopStyle::button("更早的会议","archiveEarlier","outline",listPane);
 listLayout->addWidget(meetings,1);
 listLayout->addWidget(next);
 detailPane=new QFrame(splitter);
 detailPane->setProperty("role","sheet");
 auto* detailLayout=new QVBoxLayout(detailPane);
 detailLayout->setContentsMargins(8,6,8,8);
 emptyState=DesktopStyle::label("选择一场会议，查看讨论和纪要","secondary",detailPane);
 emptyState->setAlignment(Qt::AlignCenter);
 emptyState->setObjectName("archiveEmpty");
 detailLayout->addWidget(emptyState,1);
 splitter->setStretchFactor(0,0);
 splitter->setStretchFactor(1,1);
 splitter->setSizes({254,640});
 layout->addWidget(splitter,1);
 meetings->setIconSize(QSize(32,32));connect(AvatarStore::instance(),&AvatarStore::changed,meetings,[this](const QString& user){for(int index=0;index<meetings->count();++index){auto* item=meetings->item(index);const auto owner=item->data(Qt::UserRole).toString();if(user.isEmpty()||user==owner)item->setIcon(AvatarStore::instance()->icon(owner));}});
 tabs=new QTabWidget(detailPane);tabs->setObjectName("archiveTabs");
 for(const auto& title:{QStringLiteral("概览"),QStringLiteral("聊天"),QStringLiteral("转写"),QStringLiteral("总结与纪要"),QStringLiteral("我的AI问答"),QStringLiteral("本机录像")}){
  auto* view=new QTextBrowser(tabs);view->setOpenLinks(false);view->setOpenExternalLinks(false);views.append(view);tabs->addTab(view,title);
  view->setDocument(new AssistantDocument(view));
  view->setAccessibleName(title);
  view->setObjectName("archiveSection"+QString::number(views.size()-1));
 }
 connect(views[5],&QTextBrowser::anchorClicked,this,[this](const QUrl& link){
  if(link.scheme()!="local-recording")return;bool valid=false;const int index=link.path().toInt(&valid);
  const auto files=recordingData().value(user+"/"+selected.value("session_id").toString()).toArray();
  if(!valid||index<0||index>=files.size())return;const QString path=files[index].toString();
  if(!QStringList{"mp4","mkv","flv","mov","webm","avi"}.contains(QFileInfo(path).suffix().toLower())||!QFileInfo(path).isFile())return;
  QDesktopServices::openUrl(QUrl::fromLocalFile(path));
 });
 detailLayout->addWidget(tabs,1);
 auto* controls=new QHBoxLayout;
 moreRecords=DesktopStyle::button("加载更多","archiveMore","outline",detailPane);
 documents=DesktopStyle::button("打开总结与纪要","archiveDocuments","primary",detailPane);
 attach=DesktopStyle::button("关联本机录像","archiveAttach","outline",detailPane);
 refreshSection=DesktopStyle::button("刷新内容","archiveRefreshSection","link",detailPane);
 controls->addWidget(refreshSection);
 controls->addStretch();
 controls->addWidget(moreRecords);
 controls->addWidget(documents);
 controls->addWidget(attach);
 detailLayout->addLayout(controls);
 status=DesktopStyle::label("登录后可查看本人参与的会议。","hint",this);
 status->setObjectName("archiveStatus");
 layout->addWidget(status);
 DesktopStyle::setupReadingPane(this);
 connect(QGuiApplication::styleHints(),&QStyleHints::colorSchemeChanged,this,[this] {
    if(sectionHtml.isEmpty())return;
    auto* view=views[tabs->currentIndex()];
    auto* scroll=view->verticalScrollBar();
    const int position=scroll->value();
    view->setHtml(sectionHtml);
    scroll->setValue(position);
 });
 connect(back,&QPushButton::clicked,this,[this] {
    showDetail=false;
    updateLayout();
    meetings->setFocus();
 });
 const auto openRow=[this](QListWidgetItem* item) {
    if (item!=meetings->currentItem()) return;
    showDetail=!selected.isEmpty();
    updateLayout();
 };
 connect(meetings,&QListWidget::itemClicked,this,openRow);
 connect(meetings,&QListWidget::itemActivated,this,openRow);
 connect(refreshSection,&QPushButton::clicked,this,[this]{loadSection();});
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
 connect(refresh,&QPushButton::clicked,this,[this]{if(connected)refreshRecent();else list();});connect(next,&QPushButton::clicked,this,[this]{list(true);});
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
 updateLayout();
}
MeetingArchiveWidget::~MeetingArchiveWidget(){socket.disconnect(this);socket.abort();}

void MeetingArchiveWidget::setWorkspaceOnly()
{
    workspaceOnly=true;
    username->hide();
    password->hide();
    login->hide();
    server->hide();
}

void MeetingArchiveWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateLayout();
}

void MeetingArchiveWidget::updateLayout()
{
    const bool narrow=width()<qMax(800,DesktopStyle::bodySize()*55);
    const bool active=!selected.isEmpty();
    listPane->setMaximumWidth(narrow?QWIDGETSIZE_MAX:340);
    listPane->setMinimumWidth(narrow?0:230);
    listPane->setVisible(!narrow || !showDetail);
    detailPane->setVisible(!narrow || showDetail);
    back->setVisible(narrow && showDetail);
    selectionLabel->setVisible(active && (!narrow || showDetail));
    if (active) {
        const auto date=QDateTime::fromMSecsSinceEpoch(selected.value("started_ms").toInteger()).toString("MM-dd HH:mm");
        const auto title=selected.value("room").toString()+" · "+date;
        selectionLabel->setToolTip(title);
        selectionLabel->setText(width()<580?selected.value("room").toString():title);
    }
    emptyState->setVisible(!active);
    tabs->setVisible(active);
    updateActions();
}

void MeetingArchiveWidget::updateActions()
{
    const int index=tabs->currentIndex();
    const bool active=!selected.isEmpty();
    next->setVisible(next->isEnabled());
    moreRecords->setVisible(active && moreRecords->isEnabled() && (index==1 || index==2 || index==4));
    moreRecords->setText(index==4?"更早的问答":"加载下一页");
    documents->setVisible(active && index==3);
    documents->setEnabled(documentsReady);
    attach->setVisible(active && index==5);
    refreshSection->setVisible(active);
}

void MeetingArchiveWidget::refreshRecent()
{
    if (!connected || requests.values().contains("list")) return;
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
            showDetail=true;
            updateLayout();
        } else {
            meetings->setCurrentRow(index);
            if (meetings->currentRow()!=index) return false;
            tabs->setCurrentIndex(0);
        }
        return true;
    }
    return false;
}

void MeetingArchiveWidget::reset(){
 if(!summaryRequest.isEmpty())send(QJsonObject{{"type","ai_cancel"}});
 summaryRequest.clear();requests.clear();selected={};records={};sectionHtml.clear();meetings->clear();for(auto* view:views)view->clear();
 listBefore=after=beforePrivate=0;privateThread.clear();canEdit=false;next->setEnabled(false);documents->setEnabled(false);moreRecords->setEnabled(false);
 if(summary)summary->setContext(false,{}, {},false,false);
 documentsReady=showDetail=false;
 emptyState->setText("选择一场会议，查看讨论和纪要");
 updateLayout();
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
  status->setText(QStringLiteral("档案读取超时，请刷新重试。"));
  if(pending!="list" && pending!="recent") views[tabs->currentIndex()]->setPlaceholderText("读取超时，请刷新内容");
  if (pending=="list" && records.isEmpty()) emptyState->setText("读取超时，请刷新列表");
  if(pending=="list"&&records.isEmpty())emit recentChanged({},QStringLiteral("加载超时，点击“查看全部”重试。"));
 });
 send(value);
}
void MeetingArchiveWidget::list(bool more){
 if(requests.values().contains("list") || (more && requests.values().contains("recent")))return;
 if(!connected){status->setText(QStringLiteral("请先在个人页面登录软件账号，无需单独登录档案服务。"));if(workspaceOnly)emit loginRequested();return;}
 if(!more){reset();emptyState->setText("正在读取会议列表…");status->setText("正在同步本人参加的会议…");listBefore=0;listBoundary.clear();emit recentChanged({},QStringLiteral("正在读取会议记录…"));}
 const QString identity=QUuid::createUuid().toString(QUuid::Id128);
 track(QJsonObject{{"type","archive_list"},{"request_id",identity},{"before",more?listBefore:0},{"before_session",more?listBoundary:QString()}},"list");
}
bool MeetingArchiveWidget::prepareClose()
{
    return !summary || summary->prepareSessionChange();
}

void MeetingArchiveWidget::select(){
 const int row=meetings->currentRow();if(row<0||row>=records.size())return;
 if(!selected.isEmpty() && selected.value("session_id")==records[row].toObject().value("session_id")){
    showDetail=true;
    updateLayout();
    return;
 }
 if (!prepareClose()) {
    const QSignalBlocker block(meetings);
    for (int index=0;index<records.size();++index)
        if (records.at(index).toObject().value("session_id")==selected.value("session_id")) meetings->setCurrentRow(index);
    return;
 }
 if(!summaryRequest.isEmpty())send(QJsonObject{{"type","ai_cancel"}});
 summaryRequest.clear();selected=records[row].toObject();canEdit=false;after=beforePrivate=0;privateThread.clear();
 documentsReady=false;
 sectionHtml.clear();
 for(auto* view:views)view->clear();
 if(summary)summary->setContext(false,{}, {},false,false);
 showDetail=true;
 { const QSignalBlocker block(tabs);tabs->setCurrentIndex(0); }
 updateLayout();loadSection();
}
void MeetingArchiveWidget::loadSection(bool more){
 if(!connected||selected.isEmpty())return;
 const int index=tabs->currentIndex();
 for(auto entry=requests.begin();entry!=requests.end();) {
    if(entry.value()!="list" && entry.value()!="recent") entry=requests.erase(entry);
    else ++entry;
 }
 moreRecords->setEnabled(false);
 if(index==3)documentsReady=false;
 updateActions();
 if(index==5){renderRecordings();status->setText("录像只关联本机文件，不上传。");return;}
 status->setText("正在读取"+tabs->tabText(index)+"…");
 if(!more){
    after=beforePrivate=0;
    privateThread.clear();
    views[index]->clear();
    views[index]->setPlaceholderText("正在读取"+tabs->tabText(index)+"…");
    sectionHtml.clear();
 }
 const QString section=QStringList{"overview","chat","transcript","documents","private"}[index];
 const QString identity=QUuid::createUuid().toString(QUuid::Id128);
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
  status->setText("读取失败，请刷新重试："+value.value("code").toString());
  if(section!="list" && section!="recent") views[tabs->currentIndex()]->setPlaceholderText("读取失败，请刷新内容");
  if (section=="list" && records.isEmpty()) emptyState->setText("未能读取列表，请刷新重试");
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
  emptyState->setText(records.isEmpty()?"没有可查看的会议记录":"选择一场会议，查看讨论和纪要");
  updateLayout();
  emit recentChanged(records,{});
  if(section=="recent"){status->setText("会议列表已更新。");return;}
  status->setText(records.isEmpty()?"暂无会议，参会后可在这里回顾。":QString("已加载 %1 场会议 · 同一会议码的不同场次独立保存").arg(records.size()));return;
 }
 if(kind!="archive_detail"||value.value("session_id")!=selected.value("session_id"))return;
 if(section!=QStringList{"overview","chat","transcript","documents","private","recordings"}[tabs->currentIndex()])return;
 const auto data=value.value("data").toObject();
 if(section=="overview"){
    const auto owner=data.value("owner").toString();
    const auto members=data.value("members").toArray();
    const auto start=QDateTime::fromMSecsSinceEpoch(selected.value("started_ms").toInteger());
    const auto end=selected.value("ended_ms").toInteger();
    const auto finish=end>0?QDateTime::fromMSecsSinceEpoch(end).toString("MM-dd HH:mm"):
        selected.value("state")=="active"?QString("进行中"):QString("结束时间未知");
    auto* document=views[0]->document();
    QString html=QString("<h2>会议 %1</h2><p>%2 &nbsp;至&nbsp; %3</p><p class='meta'>场次 %4</p>")
        .arg(selected.value("room").toString().toHtmlEscaped(),start.toString("yyyy-MM-dd HH:mm"),finish,
             selected.value("session_id").toString().toHtmlEscaped());
    html+="<h3>发起人</h3><p>"+(owner.isEmpty()?QString("未记录"):AvatarStore::instance()->html(document,owner)+" "+owner.toHtmlEscaped())+"</p>";
    html+=QString("<h3>参会成员 · %1</h3>").arg(members.size());
    for(const auto& member:members)
        html+="<p>"+AvatarStore::instance()->html(document,member.toString())+" "+member.toString().toHtmlEscaped()+"</p>";
    sectionHtml=html+"<p class='meta'>头像显示账号当前设置。</p>";
    views[0]->setHtml(sectionHtml);
 }else if(section=="documents"){
    documentsReady=true;
    canEdit=data.value("can_edit").toBool();
    if(summary)summary->setContext(connected,selected.value("room").toString(),selected.value("session_id").toString(),canEdit,!summaryRequest.isEmpty());
    const auto minutes=data.value("record").toObject().value("minutes").toObject();
    const auto summaries=data.value("summaries").toArray();
    QString html="<h3>共享纪要</h3>";
    if(minutes.isEmpty()) html+="<p>尚未保存人工纪要。</p>";
    else {
        const auto doc=minutes.value("document").toObject();
        html+=QString("<p><b>%1</b> · v%2</p>").arg(doc.value("title").toString().toHtmlEscaped()).arg(minutes.value("revision").toInteger());
        const QStringList keys{"progress","problems","decisions","tasks","open_questions"};
        const QStringList labels{"研究进展","主要问题","已达成决策","待办事项","未决问题"};
        for(int index=0;index<keys.size();++index) {
            const auto paragraph=doc.value(keys[index]).toString().trimmed();
            if(!paragraph.isEmpty()) html+="<p><b>"+labels[index]+"</b><br>"+paragraph.toHtmlEscaped().replace('\n',"<br>")+"</p>";
        }
    }
    html+="<h3>AI 总结 · 待核对</h3>";
    if(summaries.isEmpty())html+="<p>暂无已保存的总结。</p>";
    for(const auto& summaryValue:summaries) {
        const auto record=summaryValue.toObject();
        html+=QString("<p><b>版本 #%1</b> · %2</p>").arg(record.value("id").toInteger())
            .arg(QDateTime::fromMSecsSinceEpoch(record.value("ts").toInteger()).toString("MM-dd HH:mm"));
        const auto body=record.value("summary").toObject();
        const QStringList keys{"topics","progress","decisions","open_questions"};
        const QStringList labels{"讨论主题","阶段进展","决定","未决问题"};
        for(int index=0;index<keys.size();++index)
            for(const auto& point:body.value(keys[index]).toArray())
                html+="<p>"+labels[index]+" · "+point.toObject().value("text").toString().toHtmlEscaped()+"</p>";
    }
    html+=canEdit?"<p class='meta'>打开后可核对来源、生成总结和编辑纪要。</p>":
                  "<p class='meta'>当前仅可查看和导出。会中由主持人或联席维护，会后由原发起人维护。</p>";
    sectionHtml=html;
    views[3]->setHtml(sectionHtml);
 }else{
    const bool personal=section=="private";
    const auto rows=data.value(personal?"turns":"messages").toArray();
    auto* view=views[tabs->currentIndex()];
    auto* bar=view->verticalScrollBar();
    const int previous=bar->value();
    const int maximum=bar->maximum();
    QString rendered;
    for(const auto& entry:rows) {
        const auto row=entry.toObject();
        const auto speaker=personal?user:row.value("user").toString();
        const auto stamp=QDateTime::fromMSecsSinceEpoch(row.value(section=="transcript"?"start_ms":"ts").toInteger());
        const auto title=personal?QString("我"):speaker.toHtmlEscaped();
        const auto time=personal?stamp.toString("MM-dd HH:mm"):stamp.toString("HH:mm:ss")+" · #"+QString::number(row.value("seq").toInteger());
        rendered+=QString("<p class='speaker'>%1 %2 &nbsp; <span class='meta'>%3</span></p><p>%4</p>")
            .arg(AvatarStore::instance()->html(view->document(),speaker),title,time,
                 row.value(personal?"question":"content").toString().toHtmlEscaped().replace('\n',"<br>"));
        if(personal) rendered+="<p class='speaker'>"+AvatarStore::instance()->html(view->document(),"@assistant")+
            " 会议助手 · 历史回答，未重新核验</p>"+AssistantText::markdown(row.value("answer").toString());
    }
    if(personal) {
        sectionHtml.prepend(rendered);
        view->setHtml(sectionHtml);
        bar->setValue(maximum>0?previous+bar->maximum()-maximum:0);
    }else if(!rendered.isEmpty()) {
        sectionHtml+=rendered;
        view->append(rendered);
        bar->setValue(previous);
    }
    after=data.value("next_seq").toInteger();
    beforePrivate=data.value("next_before_id").toInteger();
    privateThread=data.value("thread_id").toString();
    moreRecords->setEnabled(data.value("has_more").toBool());
    if(rows.isEmpty() && view->document()->isEmpty())
        view->setPlainText(personal?"本场没有本人已保存的问答。":section=="chat"?"本场没有公开聊天记录。":
                           "本场没有已保存转写，未开启转写的语音不能事后补录。");
 }
 updateActions();
 status->setText(section=="private"?"仅本人已保存的回答，不会带入当前助手。":"已打开所选场次，不影响当前会议。");
}
void MeetingArchiveWidget::openDocuments(){
 if(selected.isEmpty()||!connected||tabs->currentIndex()!=3||!documentsReady)return;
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
 if(tabs->currentIndex()==5 && selected.value("session_id").toString()==session && user==identity)renderRecordings();
}
void MeetingArchiveWidget::renderRecordings(){
 const auto files=recordingData().value(user+"/"+selected.value("session_id").toString()).toArray();QStringList lines{QStringLiteral("仅本机文件索引，不上传、不对其他成员提供下载；可通过工作台的本地录制目录查找文件。")};
 QString html=files.isEmpty()?"<h3>尚未关联录像</h3>":"<h3>本机录像</h3>";
 html+="<p>"+lines.join('\n').toHtmlEscaped()+"</p>";
 for(int index=0;index<files.size();++index){const QString path=files[index].toString();html+=QFileInfo::exists(path)?QStringLiteral("<p><a href='local-recording:%1'>打开录像：%2</a></p>").arg(index).arg(path.toHtmlEscaped()):"<p>文件不存在："+path.toHtmlEscaped()+"</p>";}
 sectionHtml=html;
 views[5]->setHtml(sectionHtml);
}
