#include "workbenchwindow.h"
#include "mainwindow.h"
#include "apppaths.h"
#include "meetingarchivewidget.h"
#include "clientsession.h"
#include "meetinginvite.h"
#include "avatarstore.h"
#include <QDialog>
#include <QFileDialog>
#include <QGridLayout>
#include <QToolButton>
#include <QLineEdit>
#include <QClipboard>
#include <QRandomGenerator>
#include <QSettings>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace {
QLabel* label(const QString& text, const QString& name, QWidget* parent)
{
    auto* widget = new QLabel(text,parent);
    widget->setObjectName(name);
    widget->setWordWrap(true);
    return widget;
}

QPushButton* button(const QString& text, const QString& name, QWidget* parent)
{
    auto* widget = new QPushButton(text,parent);
    widget->setObjectName(name);
    widget->setAccessibleName(text);
    widget->setCursor(Qt::PointingHandCursor);
    widget->setMinimumHeight(36);
    return widget;
}
}

WorkbenchWindow::WorkbenchWindow(QWidget* parent) : QMainWindow(parent)
{
    setObjectName("workbenchWindow");
    setWindowTitle(QStringLiteral("SmartMeet 音视频工作台"));
    resize(1080,700);
    setMinimumSize(760,540);
    session=new ClientSession(this);
    auto* root = new QWidget(this);
    root->setObjectName("workbenchRoot");
    setCentralWidget(root);
    root->setStyleSheet(QStringLiteral(R"(
        QWidget#workbenchRoot { background:#0c1423; color:#e9effa; font-family:'Microsoft YaHei UI'; font-size:14px; }
        QWidget#workbenchContent { background:transparent; }
        QLabel { color:#e9effa; background:transparent; }
        QFrame#sidebar { background:#101b2d; border-right:1px solid #26354c; }
        QLabel#brand { font-size:24px; font-weight:700; }
        QLabel#muted, QLabel#recordingPath { color:#a4b4cd; font-size:13px; }
        QLabel#pageTitle { font-size:27px; font-weight:700; }
        QLabel#heroTitle { font-size:26px; font-weight:700; }
        QLabel#cardTitle { font-size:21px; font-weight:700; }
        QLabel#description { color:#bdcbe0; font-size:15px; }
        QLabel#badge { color:#b6d1ff; font-size:12px; }
        QLineEdit { background:#132137; color:#e9effa; border:1px solid #39557c; border-radius:7px; padding:10px; }
        QFrame#meetingCard { background:qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #1d3559,stop:1 #15243b); border:1px solid #39557c; border-radius:18px; }
        QFrame#recordingCard { background:#131f32; border:1px solid #2a3b55; border-radius:18px; }
        QPushButton { background:#1b2b43; color:#e9effa; border:1px solid #354967; border-radius:9px; padding:9px 16px; text-align:left; }
        QPushButton:hover { background:#273d5d; border-color:#668cc0; }
        QPushButton:pressed { background:#13223a; }
        QPushButton:focus { border:2px solid #a9ccff; }
        QPushButton#enterMeetingButton { background:#578fff; color:#081326; font-weight:700; border-color:#578fff; }
        QPushButton#enterMeetingButton:hover { background:#80abff; }
        QPushButton#exitWorkbenchButton { background:transparent; color:#b2c0d6; }
        QScrollArea, QScrollArea > QWidget { border:0; background:transparent; }
        QScrollBar:vertical { background:#101b2d; width:12px; }
        QScrollBar::handle:vertical { background:#5d7599; border-radius:5px; min-height:30px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
    )"));
    auto* columns = new QHBoxLayout(root);
    columns->setContentsMargins(0,0,0,0);
    columns->setSpacing(0);
    auto* sidebar = new QFrame(root);
    sidebar->setObjectName("sidebar");
    sidebar->setFixedWidth(205);
    auto* navigation = new QVBoxLayout(sidebar);
    navigation->setContentsMargins(23,34,23,25);
    navigation->setSpacing(15);
    navigation->addWidget(label("SmartMeet","brand",sidebar));
    navigation->addWidget(label(QStringLiteral("音视频工作台"),"muted",sidebar));
    navigation->addSpacing(34);
    navigation->addWidget(label(QStringLiteral("我的应用"),"muted",sidebar));
    auto* meetingNavigation = button(QStringLiteral("智能组会"),"navMeetingButton",sidebar);
    auto* recordingsNavigation = button(QStringLiteral("本地录制"),"navRecordingsButton",sidebar);
    navigation->addWidget(meetingNavigation);
    navigation->addWidget(recordingsNavigation);
    auto* archiveNavigation=button(QStringLiteral("会议记录"),"navArchivesButton",sidebar);
    navigation->addWidget(archiveNavigation);
    navigation->addStretch();
    accountButton=button({},"navProfileButton",sidebar);accountButton->setIconSize(QSize(36,36));accountButton->setFixedSize(48,48);accountButton->setStyleSheet("QPushButton{border-radius:24px;padding:4px;} QPushButton:focus{border:2px solid #a9ccff;}");accountButton->setToolTip(QStringLiteral("打开账号与头像设置"));navigation->addWidget(accountButton,0,Qt::AlignLeft);
    auto* exitButton = button(QStringLiteral("退出软件"),"exitWorkbenchButton",sidebar);
    navigation->addWidget(exitButton);
    columns->addWidget(sidebar);
    auto* scroll = new QScrollArea(root);
    scroll->setWidgetResizable(true);
    auto* content = new QWidget(scroll);
    content->setObjectName("workbenchContent");
    auto* page = new QVBoxLayout(content);
    page->setContentsMargins(24,24,24,24);
    page->setSpacing(12);
    page->addWidget(label(QStringLiteral("工作台"),"pageTitle",content));
    page->addWidget(label(QStringLiteral("从一次有序的讨论开始。"),"muted",content));
    auto* meetingCard = new QFrame(content);
    meetingCard->setObjectName("meetingCard");
    auto* meetingLayout = new QVBoxLayout(meetingCard);
    meetingLayout->setContentsMargins(24,20,24,20);
    meetingLayout->setSpacing(12);
    meetingLayout->addWidget(label(QStringLiteral("智能组会"),"heroTitle",meetingCard));
    meetingLayout->addWidget(label(QStringLiteral("视频沟通、共享汇报、白板协作。\n个人 AI 助手在独立窗口中提供问答。"),"description",meetingCard));
    roomEntry=new QLineEdit(meetingCard);roomEntry->setObjectName("workspaceRoomEntry");roomEntry->setPlaceholderText(QStringLiteral("输入自定的6位会议码，或粘贴 smartmeet 邀请链接"));
    roomEntry->setMaxLength(512);meetingLayout->addWidget(roomEntry);
    inviteHint=label(QStringLiteral("创建时可自定会议码；加入会议不会自动开启摄像头或麦克风。"),"inviteHint",meetingCard);meetingLayout->addWidget(inviteHint);
    auto* joinActions=new QHBoxLayout;
    auto* createButton=button(QStringLiteral("创建会议"),"createMeetingButton",meetingCard);
    auto* randomButton=button(QStringLiteral("随机会议码"),"randomRoomButton",meetingCard);
    auto* inviteButton=button(QStringLiteral("复制会议链接"),"copyMeetingLinkButton",meetingCard);
    auto* enterButton = button(QStringLiteral("加入会议"),"enterMeetingButton",meetingCard);
    enterButton->setToolTip(QStringLiteral("确认会议码后加入；请先登录软件账号"));
    enterButton->setMaximumWidth(210);
    createButton->setMaximumWidth(180);randomButton->setMaximumWidth(160);inviteButton->setMaximumWidth(180);roomEntry->setMaximumWidth(540);
    joinActions->addWidget(createButton);joinActions->addWidget(enterButton);joinActions->addWidget(randomButton);joinActions->addStretch();meetingLayout->addLayout(joinActions);
    meetingLayout->addWidget(inviteButton);
    connect(inviteButton,&QPushButton::clicked,this,[this]{if(!meetingWindow||!meetingWindow->workspaceInMeeting()){inviteHint->setText(QStringLiteral("请先创建或加入会议，再复制邀请链接。"));return;}lastInvite=MeetingInvite::link(meetingWindow->workspaceRoom());QApplication::clipboard()->setText(lastInvite);inviteHint->setText(QStringLiteral("已复制会议邀请。对方打开同一部署的软件后会识别会议码，并确认加入。"));});
    connect(createButton,&QPushButton::clicked,this,[this]{joinMeeting(true);});
    connect(randomButton,&QPushButton::clicked,this,[this]{roomEntry->setText(QString::number(QRandomGenerator::global()->bounded(100000,1000000)));});
    page->addWidget(meetingCard);
    auto* recordings = new QFrame(content);
    recordings->setObjectName("recordingCard");
    auto* recordingsLayout = new QVBoxLayout(recordings);
    recordingsLayout->setContentsMargins(26,21,26,23);
    recordingsLayout->setSpacing(12);
    auto* recordingsHeader = new QHBoxLayout;
    recordingsHeader->addWidget(label(QStringLiteral("本地录制"),"cardTitle",recordings));
    recordingsHeader->addStretch();
    auto* openButton = button(QStringLiteral("打开录制文件夹"),"openRecordingsButton",recordings);
    recordingsHeader->addWidget(openButton);
    recordingsLayout->addLayout(recordingsHeader);
    recordingsLayout->addWidget(label(QStringLiteral("查找会议录像与本地录制文件。"),"muted",recordings));
    recordingPath = label({},"recordingPath",recordings);
    recordingPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    recordingsLayout->addWidget(recordingPath);
    page->addWidget(recordings);
    page->addWidget(label(QStringLiteral("会议内可使用美颜、虚拟背景、协作白板与个人 AI 问答。"),"muted",content));
    page->addStretch();
    scroll->setWidget(content);
    pages=new QStackedWidget(root);pages->addWidget(scroll);archives=new MeetingArchiveWidget(pages);archives->setWorkspaceOnly();pages->addWidget(archives);columns->addWidget(pages,1);
    profileDialog=new QDialog(this);auto* profilePage=profileDialog;profileDialog->setObjectName("accountDialog");profileDialog->setWindowTitle(QStringLiteral("账号与头像"));profileDialog->setSizeGripEnabled(false);
    profileDialog->setStyleSheet(QStringLiteral("QDialog{background:#111e32;color:#e9effa;} QLabel{color:#ccd8eb;} QPushButton,QToolButton{background:#20334e;color:#e9effa;border:1px solid #456084;border-radius:7px;padding:7px;} QPushButton:disabled{color:#72829d;} QLineEdit{background:#0c1729;color:#edf2fb;border:1px solid #456084;border-radius:7px;padding:9px;} QLabel#pageTitle{font-size:21px;font-weight:600;}"));
    auto* profileLayout=new QVBoxLayout(profilePage);profileLayout->setContentsMargins(24,20,24,20);profileLayout->setSpacing(12);profileLayout->setSizeConstraint(QLayout::SetFixedSize);
    auto* identityRow=new QHBoxLayout;avatarPreview=button({},"accountAvatarPreview",profilePage);avatarPreview->setFixedSize(68,68);avatarPreview->setIconSize(QSize(56,56));avatarPreview->setStyleSheet("QPushButton{border-radius:34px;padding:5px;}");avatarPreview->setToolTip(QStringLiteral("在下方选择系统头像或上传照片"));identityRow->addWidget(avatarPreview);
    auto* identityText=new QVBoxLayout;accountHeading=label(QStringLiteral("登录 SmartMeet"),"pageTitle",profilePage);identityText->addWidget(accountHeading);accountSummary=label(QStringLiteral("登录一次，会议和记录随账号同步"),"accountSummary",profilePage);identityText->addWidget(accountSummary);identityRow->addLayout(identityText,1);profileLayout->addLayout(identityRow);
    accountName=new QLineEdit(profilePage);accountName->setObjectName("workspaceUsername");accountName->setPlaceholderText(QStringLiteral("账号"));
    accountPassword=new QLineEdit(profilePage);accountPassword->setObjectName("workspacePassword");accountPassword->setEchoMode(QLineEdit::Password);accountPassword->setPlaceholderText(QStringLiteral("密码（仅保存在本次运行的内存中）"));
    profileLayout->addWidget(accountName);profileLayout->addWidget(accountPassword);
    loginButton=button(QStringLiteral("登录"),"workspaceLoginButton",profilePage);registerButton=button(QStringLiteral("注册账号"),"workspaceRegisterButton",profilePage);logoutButton=button(QStringLiteral("退出软件账号"),"workspaceLogoutButton",profilePage);
    auto* accountActions=new QHBoxLayout;for(auto* action:{loginButton,registerButton,logoutButton})accountActions->addWidget(action);profileLayout->addLayout(accountActions);
    avatarPicker=new QWidget(profilePage);auto* avatarLayout=new QVBoxLayout(avatarPicker);avatarLayout->setContentsMargins(0,0,0,0);avatarLayout->addWidget(label(QStringLiteral("选择头像"),"avatarHeading",avatarPicker));auto* choices=new QHBoxLayout;
    auto saveAvatar=[this](const QString& value){if(value.isEmpty()||!session->ready()||session->savingAvatar())return;session->setAvatar(value);avatarPicker->setEnabled(false);accountStatus->setText(QStringLiteral("正在保存头像…"));};
    for(int index=0;index<6;++index){auto* choice=new QPushButton(avatarPicker);choice->setObjectName("presetAvatar"+QString::number(index));choice->setFixedSize(48,48);choice->setIconSize(QSize(34,34));choice->setIcon(QIcon(QPixmap::fromImage(AvatarStore::preset(index))));choice->setAccessibleName(QStringLiteral("系统头像 %1").arg(index+1));choice->setToolTip(choice->accessibleName());choices->addWidget(choice);connect(choice,&QPushButton::clicked,this,[saveAvatar,index]{saveAvatar("preset:"+QString::number(index));});}avatarLayout->addLayout(choices);
    auto* upload=button(QStringLiteral("选择照片…"),"uploadAvatarButton",avatarPicker);avatarLayout->addWidget(upload);connect(upload,&QPushButton::clicked,this,[this,saveAvatar]{const QString path=QFileDialog::getOpenFileName(profileDialog,QStringLiteral("选择头像照片"),QString(),QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp)"));if(path.isEmpty())return;QString error;const QString value=AvatarStore::photo(path,&error);if(value.isEmpty()){accountStatus->setText(error);return;}saveAvatar(value);});profileLayout->addWidget(avatarPicker);
    accountStatus=label(QStringLiteral("登录后可选择头像；关闭会议不会退出账号。"),"workspaceAccountStatus",profilePage);accountStatus->setTextFormat(Qt::PlainText);profileLayout->addWidget(accountStatus);
    auto* advancedToggle=new QToolButton(profilePage);advancedToggle->setText(QStringLiteral("连接与邀请设置"));advancedToggle->setCheckable(true);advancedToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);advancedToggle->setArrowType(Qt::RightArrow);profileLayout->addWidget(advancedToggle);
    auto* advanced=new QWidget(profilePage);auto* advancedLayout=new QVBoxLayout(advanced);advancedLayout->setContentsMargins(0,0,0,0);advancedLayout->addWidget(label(QStringLiteral("业务地址：%1\n配置文件：%2").arg(session->endpoint(),AppPaths::configFile()),"connectionDetails",advanced));
    auto* linkHandler=button(QStringLiteral("启用会议链接唤起（当前用户）"),"installInviteHandlerButton",advanced);advancedLayout->addWidget(linkHandler);profileLayout->addWidget(advanced);advanced->hide();connect(advancedToggle,&QToolButton::toggled,this,[advanced,advancedToggle](bool shown){advanced->setVisible(shown);advancedToggle->setArrowType(shown?Qt::DownArrow:Qt::RightArrow);});
    connect(linkHandler,&QPushButton::clicked,this,[this]{
#ifdef Q_OS_WIN
        QSettings handler(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\smartmeet"),QSettings::NativeFormat);
        const QString executable=QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        handler.setValue(".","URL:SmartMeet Meeting");handler.setValue("URL Protocol",QString());handler.setValue("shell/open/command/.","\""+executable+"\" \"%1\"");handler.sync();
        accountStatus->setText(handler.status()==QSettings::NoError?QStringLiteral("已启用 smartmeet 会议链接。链接只会打开入会确认，不自动开启设备。移动程序目录后需重新启用。"):QStringLiteral("无法写入当前用户的链接打开设置。"));
#else
        accountStatus->setText(QStringLiteral("当前平台可通过复制链接或命令行打开；系统唤起注册仅提供 Windows 实现。"));
#endif
    });
    connect(accountButton,&QPushButton::clicked,profileDialog,&QDialog::show);
    connect(avatarPreview,&QPushButton::clicked,this,[this]{if(session->ready())avatarPicker->setFocus();else accountName->setFocus();});
    connect(loginButton,&QPushButton::clicked,this,[this]{authenticate(false);});
    connect(registerButton,&QPushButton::clicked,this,[this]{authenticate(true);});
    connect(accountPassword,&QLineEdit::returnPressed,loginButton,&QPushButton::click);
    connect(logoutButton,&QPushButton::clicked,this,&WorkbenchWindow::logoutAccount);
    connect(session,&ClientSession::status,accountStatus,&QLabel::setText);
    connect(session,&ClientSession::stateChanged,this,&WorkbenchWindow::updateAccount);
    connect(session,&ClientSession::loginFailed,profileDialog,&QDialog::show);
    connect(session,&ClientSession::message,archives,&MeetingArchiveWidget::receive);
    connect(archiveNavigation,&QPushButton::clicked,this,&WorkbenchWindow::openArchives);
    connect(archives,&MeetingArchiveWidget::request,this,[this](const QJsonObject& request){
        if(session->ready())session->send(request);
        else {QJsonObject failure=request;failure["type"]="archive_error";failure["code"]="connection_lost";archives->receive(failure);}
    });
    connect(enterButton,&QPushButton::clicked,this,&WorkbenchWindow::openMeeting);
    connect(meetingNavigation,&QPushButton::clicked,this,[this]{pages->setCurrentIndex(0);});
    connect(archives,&MeetingArchiveWidget::loginRequested,profileDialog,&QDialog::show);
    connect(openButton,&QPushButton::clicked,this,&WorkbenchWindow::openRecordings);
    connect(recordingsNavigation,&QPushButton::clicked,this,&WorkbenchWindow::openRecordings);
    connect(exitButton,&QPushButton::clicked,this,&QWidget::close);
    refreshRecordingPath();
    updateAccount();
    connect(AvatarStore::instance(),&AvatarStore::changed,this,[this](const QString&){accountButton->setIcon(AvatarStore::instance()->icon(session->user(),32));avatarPreview->setIcon(AvatarStore::instance()->icon(session->user(),56));});
    connect(session,&ClientSession::avatarSaveFinished,this,[this](bool,const QString& text){avatarPicker->setEnabled(session->ready());accountStatus->setText(text);});
    QTimer::singleShot(0,this,[this]{if(!session->restore())profileDialog->show();});
    connect(QApplication::clipboard(),&QClipboard::dataChanged,this,&WorkbenchWindow::checkClipboard);
    connect(qApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state){if(state==Qt::ApplicationActive)checkClipboard();});
    QTimer::singleShot(0,this,&WorkbenchWindow::checkClipboard);
}

WorkbenchWindow::~WorkbenchWindow() { shutdownMeeting(); }

void WorkbenchWindow::openMeeting()
{
    joinMeeting(false);
}

void WorkbenchWindow::ensureMeetingWindow()
{
    if (applicationClosing) return;
    if (!meetingWindow) {
        meetingWindow = new MainWindow;
        meetingWindow->bindWorkspace(session);
        connect(meetingWindow,&MainWindow::showArchiveRequested,this,&WorkbenchWindow::openArchives);
        connect(meetingWindow,&MainWindow::recordingArchived,archives,&MeetingArchiveWidget::addRecording);
        auto* recordsAction=meetingWindow->menuBar()->addAction(QStringLiteral("会议记录"));
        connect(recordsAction,&QAction::triggered,this,&WorkbenchWindow::openArchives);
        meetingWindow->setAttribute(Qt::WA_DeleteOnClose,false);
        auto* returnAction = meetingWindow->menuBar()->addAction(QStringLiteral("返回首页"));
        returnAction->setObjectName("returnToWorkbenchAction");
        returnAction->setShortcut(QKeySequence("Alt+Home"));
        returnAction->setToolTip(QStringLiteral("显示首页，不结束参会，也不隐藏会议窗口"));
        connect(returnAction,&QAction::triggered,this,[this]{pages->setCurrentIndex(0);show();raise();activateWindow();});
        auto* copyInvite=meetingWindow->menuBar()->addAction(QStringLiteral("复制会议链接"));
        connect(copyInvite,&QAction::triggered,this,[this]{const QString link=MeetingInvite::link(meetingWindow->workspaceRoom());if(!link.isEmpty()){lastInvite=link;QApplication::clipboard()->setText(link);}});
        connect(meetingWindow,&MainWindow::workspaceJoined,this,[this](const QString& room){inviteHint->setText(QStringLiteral("已加入会议 %1；首页与会议窗口可同时使用。").arg(room));meetingWindow->show();meetingWindow->raise();meetingWindow->activateWindow();});
        connect(meetingWindow,&MainWindow::workspaceStatus,inviteHint,&QLabel::setText);
        connect(meetingWindow,&MainWindow::workspaceLogoutRequested,this,&WorkbenchWindow::logoutAccount,Qt::QueuedConnection);
        connect(meetingWindow,&MainWindow::workspaceLeft,this,[this]{inviteHint->setText(QStringLiteral("已离开会议，软件账号仍保持登录。"));});
        connect(meetingWindow.data(),&QObject::destroyed,this,[this]{
            meetingWindow = nullptr;
            QTimer::singleShot(0,this,[this]{
                if (applicationClosing) return;
                show(); raise(); activateWindow();
            });
        });
    }
}

void WorkbenchWindow::openArchives()
{
    archives->setExternal(session->ready(),session->user());
    pages->setCurrentIndex(1);show();raise();activateWindow();
}

void WorkbenchWindow::joinMeeting(bool create)
{
    if(applicationClosing)return;
    if(!session->ready()){profileDialog->show();profileDialog->raise();accountStatus->setText(QStringLiteral("请先登录软件账号，再创建或加入会议。"));return;}
    const QString room=MeetingInvite::roomFromText(roomEntry->text());
    if(room.isEmpty()){inviteHint->setText(QStringLiteral("请填写6位数字会议码，或有效的 smartmeet 邀请链接。"));pages->setCurrentIndex(0);return;}
    if(meetingWindow&&meetingWindow->workspaceInMeeting()&&meetingWindow->workspaceRoom()!=room&&QMessageBox::question(this,QStringLiteral("切换会议"),QStringLiteral("需先离开当前会议再加入另一场会议，是否继续？"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
    ensureMeetingWindow();meetingWindow->joinWorkspaceRoom(room,create);
}
void WorkbenchWindow::updateAccount()
{
    const bool ready=session->ready();
    accountHeading->setText(ready?QStringLiteral("个人资料"):QStringLiteral("登录 SmartMeet"));
    accountSummary->setText(ready?session->user():QStringLiteral("登录一次，会议和记录随账号同步"));accountSummary->setTextFormat(Qt::PlainText);
    accountButton->setToolTip(ready?session->user()+QStringLiteral(" · 账号与头像"):QStringLiteral("登录 / 个人资料"));
    accountButton->setAccessibleName(ready?QStringLiteral("账号与头像 · ")+session->user():QStringLiteral("登录 / 个人资料"));
    accountButton->setIcon(AvatarStore::instance()->icon(session->user(),32));avatarPreview->setIcon(AvatarStore::instance()->icon(session->user(),56));
    accountName->setVisible(!ready);accountPassword->setVisible(!ready);loginButton->setVisible(!ready);registerButton->setVisible(!ready);logoutButton->setVisible(ready);avatarPicker->setVisible(ready);avatarPicker->setEnabled(ready&&!session->savingAvatar());
    accountName->setEnabled(!ready);accountPassword->setEnabled(!ready);loginButton->setEnabled(!ready);registerButton->setEnabled(!ready);logoutButton->setEnabled(ready);
    archives->setExternal(ready,ready?session->user():QString());
    if(!session->user().isEmpty())accountName->setText(session->user());
    if(ready){accountPassword->clear();if(!accountWasReady){profileDialog->hide();pages->setCurrentIndex(0);}}accountWasReady=ready;
}
void WorkbenchWindow::logoutAccount()
{
    if(meetingWindow){auto* previous=meetingWindow.data();meetingWindow=nullptr;previous->close();delete previous;}session->logout();accountPassword->clear();profileDialog->show();
}
void WorkbenchWindow::authenticate(bool registerFirst)
{
    const QString user=accountName->text(),password=accountPassword->text();
    if(!registerFirst&&password.isEmpty()&&session->restore(user.trimmed()))return;
    if(meetingWindow){auto* previous=meetingWindow.data();meetingWindow=nullptr;previous->close();delete previous;}
    session->login(user,password,registerFirst);
}
void WorkbenchWindow::acceptInvite(const QString& link)
{
    if(applicationClosing)return;
    if(!link.trimmed().startsWith("smartmeet://",Qt::CaseInsensitive))return;
    const QString room=MeetingInvite::roomFromText(link);if(room.isEmpty())return;
    roomEntry->setText(room);inviteHint->setText(QStringLiteral("已识别邀请：会议 %1。请确认后点击加入；不会自动开启设备。").arg(room));
    if(session->ready())pages->setCurrentIndex(0);show();raise();activateWindow();
}
void WorkbenchWindow::checkClipboard(){const QString link=QApplication::clipboard()->text();if(lastInvite==link)return;lastInvite=link;acceptInvite(link);}

void WorkbenchWindow::refreshRecordingPath()
{
    QString error;
    const QString directory = AppPaths::recordingsDirectory(&error);
    recordingPath->setText(directory.isEmpty() ? error : QDir::toNativeSeparators(directory));
}

void WorkbenchWindow::openRecordings()
{
    refreshRecordingPath();
    QString error;
    const QString directory = AppPaths::recordingsDirectory(&error);
    if (directory.isEmpty()) { QMessageBox::warning(this,QStringLiteral("录制目录"),error); return; }
    if (!QDir().mkpath(directory) || !QDesktopServices::openUrl(QUrl::fromLocalFile(directory)))
        QMessageBox::warning(this,QStringLiteral("打开文件夹"),QStringLiteral("无法打开录制目录，请检查磁盘和目录权限。\n%1").arg(QDir::toNativeSeparators(directory)));
}

void WorkbenchWindow::shutdownMeeting()
{
    applicationClosing = true;
    if (auto* meeting = meetingWindow.data()) {
        meetingWindow = nullptr;
        meeting->close();
        delete meeting;
    }
}

void WorkbenchWindow::closeEvent(QCloseEvent* event)
{
    if(meetingWindow&&meetingWindow->workspaceInMeeting()&&!applicationClosing&&QMessageBox::question(this,QStringLiteral("退出软件"),QStringLiteral("会议仍在运行，退出软件会结束本机参会。是否退出？"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes){event->ignore();return;}
    shutdownMeeting();
    event->accept();
    QMetaObject::invokeMethod(qApp,"quit",Qt::QueuedConnection);
}

void WorkbenchWindow::showEvent(QShowEvent* event)
{
    refreshRecordingPath();
    QMainWindow::showEvent(event);
}
