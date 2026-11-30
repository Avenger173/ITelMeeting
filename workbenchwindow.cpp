#include "workbenchwindow.h"
#include "mainwindow.h"
#include "apppaths.h"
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
    widget->setMinimumHeight(44);
    return widget;
}
}

WorkbenchWindow::WorkbenchWindow(QWidget* parent) : QMainWindow(parent)
{
    setObjectName("workbenchWindow");
    setWindowTitle(QStringLiteral("SmartMeet 音视频工作台"));
    resize(1080,700);
    setMinimumSize(760,540);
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
        QLabel#heroTitle { font-size:36px; font-weight:700; }
        QLabel#cardTitle { font-size:21px; font-weight:700; }
        QLabel#description { color:#bdcbe0; font-size:15px; }
        QLabel#badge { color:#b6d1ff; font-size:12px; }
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
    navigation->addStretch();
    navigation->addWidget(label(QStringLiteral("交流 · 协作 · 回顾"),"muted",sidebar));
    auto* exitButton = button(QStringLiteral("退出软件"),"exitWorkbenchButton",sidebar);
    navigation->addWidget(exitButton);
    columns->addWidget(sidebar);
    auto* scroll = new QScrollArea(root);
    scroll->setWidgetResizable(true);
    auto* content = new QWidget(scroll);
    content->setObjectName("workbenchContent");
    auto* page = new QVBoxLayout(content);
    page->setContentsMargins(34,34,34,30);
    page->setSpacing(19);
    page->addWidget(label(QStringLiteral("工作台"),"pageTitle",content));
    page->addWidget(label(QStringLiteral("从一次有序的讨论开始。"),"muted",content));
    auto* meetingCard = new QFrame(content);
    meetingCard->setObjectName("meetingCard");
    auto* meetingLayout = new QVBoxLayout(meetingCard);
    meetingLayout->setContentsMargins(29,25,29,26);
    meetingLayout->setSpacing(15);
    meetingLayout->addWidget(label(QStringLiteral("01    内置模块"),"badge",meetingCard));
    meetingLayout->addWidget(label(QStringLiteral("智能组会"),"heroTitle",meetingCard));
    meetingLayout->addWidget(label(QStringLiteral("视频沟通、共享汇报、白板协作。\n个人 AI 助手在独立窗口中提供问答。"),"description",meetingCard));
    auto* enterButton = button(QStringLiteral("进入会议"),"enterMeetingButton",meetingCard);
    enterButton->setToolTip(QStringLiteral("打开会议界面，登录账号并选择房间"));
    enterButton->setMaximumWidth(210);
    meetingLayout->addWidget(enterButton);
    page->addWidget(meetingCard,2);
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
    page->addWidget(recordings,1);
    page->addWidget(label(QStringLiteral("会议内可使用美颜、虚拟背景、协作白板与个人 AI 问答。"),"muted",content));
    scroll->setWidget(content);
    columns->addWidget(scroll,1);
    connect(enterButton,&QPushButton::clicked,this,&WorkbenchWindow::openMeeting);
    connect(meetingNavigation,&QPushButton::clicked,this,&WorkbenchWindow::openMeeting);
    connect(openButton,&QPushButton::clicked,this,&WorkbenchWindow::openRecordings);
    connect(recordingsNavigation,&QPushButton::clicked,this,&WorkbenchWindow::openRecordings);
    connect(exitButton,&QPushButton::clicked,this,&QWidget::close);
    refreshRecordingPath();
}

WorkbenchWindow::~WorkbenchWindow() { shutdownMeeting(); }

void WorkbenchWindow::openMeeting()
{
    if (applicationClosing) return;
    if (!meetingWindow) {
        meetingWindow = new MainWindow;
        meetingWindow->setAttribute(Qt::WA_DeleteOnClose);
        auto* returnAction = meetingWindow->menuBar()->addAction(QStringLiteral("返回首页"));
        returnAction->setObjectName("returnToWorkbenchAction");
        returnAction->setShortcut(QKeySequence("Alt+Home"));
        returnAction->setToolTip(QStringLiteral("结束当前会议并返回工作台"));
        connect(returnAction,&QAction::triggered,meetingWindow.data(),&QWidget::close);
        connect(meetingWindow.data(),&QObject::destroyed,this,[this]{
            meetingWindow = nullptr;
            QTimer::singleShot(0,this,[this]{
                if (applicationClosing) return;
                show(); raise(); activateWindow();
            });
        });
    }
    hide();
    meetingWindow->show();
    if (meetingWindow->isMinimized()) meetingWindow->showNormal();
    meetingWindow->raise();
    meetingWindow->activateWindow();
}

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
    shutdownMeeting();
    event->accept();
    QMetaObject::invokeMethod(qApp,"quit",Qt::QueuedConnection);
}

void WorkbenchWindow::showEvent(QShowEvent* event)
{
    refreshRecordingPath();
    QMainWindow::showEvent(event);
}
