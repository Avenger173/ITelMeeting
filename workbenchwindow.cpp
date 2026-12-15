#include "workbenchwindow.h"
#include "accountdialog.h"
#include "apppaths.h"
#include "clientsession.h"
#include "mainwindow.h"
#include "meetingarchivewidget.h"
#include "meetinginvite.h"
#include "workspaceview.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QMenuBar>
#include <QMessageBox>
#include <QScreen>
#include <QSettings>
#include <QStyleHints>
#include <QTimer>
#include <QUrl>

WorkbenchWindow::WorkbenchWindow(QWidget* parent) : QMainWindow(parent)
{
    setObjectName("workbenchWindow");
    setWindowTitle(QStringLiteral("SmartMeet 音视频工作台"));
    const QSize available = screen()->availableGeometry().size() - QSize(32, 76);
    setMinimumSize(QSize(480, 340).boundedTo(available));
    resize(QSize(1160, 680).boundedTo(available));
    session = new ClientSession(this);
    archives = new MeetingArchiveWidget;
    archives->setWorkspaceOnly();
    workspace = new WorkspaceView(archives, this);
    setCentralWidget(workspace);
    profileDialog = new AccountDialog(session->endpoint(), AppPaths::configFile(), this);

    connect(workspace, &WorkspaceView::profileRequested, profileDialog, &AccountDialog::openAccount);
    connect(workspace, &WorkspaceView::archivesRequested, this, &WorkbenchWindow::openArchives);
    connect(workspace, &WorkspaceView::recordingsRequested, this, &WorkbenchWindow::openRecordings);
    connect(workspace, &WorkspaceView::joinRequested, this, &WorkbenchWindow::joinMeeting);
    connect(workspace, &WorkspaceView::copyRequested, this, &WorkbenchWindow::copyInvitation);
    connect(workspace, &WorkspaceView::returnRequested, this, [this] {
        if (!meetingWindow || !meetingWindow->workspaceInMeeting()) return;
        meetingWindow->show();
        meetingWindow->raise();
        meetingWindow->activateWindow();
    });
    connect(workspace, &WorkspaceView::recentRequested, this, [this](const QString& sessionId) {
        if (session->ready() && archives->selectSession(sessionId)) workspace->showArchives();
        else openArchives();
    });
    connect(archives, &MeetingArchiveWidget::recentChanged, workspace, &WorkspaceView::setRecent);
    connect(archives, &MeetingArchiveWidget::loginRequested, profileDialog, &AccountDialog::openAccount);
    connect(archives, &MeetingArchiveWidget::request, this, [this](const QJsonObject& request) {
        if (session->ready()) session->send(request);
        else {
            QJsonObject failure = request;
            failure["type"] = "archive_error";
            failure["code"] = "connection_lost";
            archives->receive(failure);
        }
    });
    connect(profileDialog, &AccountDialog::authenticateRequested, this, &WorkbenchWindow::authenticate);
    connect(profileDialog, &AccountDialog::logoutRequested, this, &WorkbenchWindow::logoutAccount);
    connect(profileDialog, &AccountDialog::installInvitesRequested, this, &WorkbenchWindow::installInviteHandler);
    connect(profileDialog, &AccountDialog::avatarRequested, session, &ClientSession::setAvatar);
    connect(session, &ClientSession::message, archives, &MeetingArchiveWidget::receive);
    connect(session, &ClientSession::status, profileDialog, &AccountDialog::setStatus);
    connect(session, &ClientSession::stateChanged, this, &WorkbenchWindow::updateAccount);
    connect(session, &ClientSession::loginFailed, profileDialog, &AccountDialog::openAccount);
    connect(session, &ClientSession::avatarSaveFinished, this, [this](bool, const QString& message) {
        profileDialog->setAccount(session->ready() ? session->user() : QString(), false);
        profileDialog->setStatus(message);
    });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &WorkbenchWindow::refreshStyle);
#endif
    updateAccount();
    QTimer::singleShot(0, this, [this] { if (!session->restore()) profileDialog->openAccount(); });
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &WorkbenchWindow::checkClipboard);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) checkClipboard();
    });
    QTimer::singleShot(0, this, &WorkbenchWindow::checkClipboard);
}

WorkbenchWindow::~WorkbenchWindow() { shutdownMeeting(); }

void WorkbenchWindow::changeEvent(QEvent* event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::ApplicationFontChange)
        refreshStyle();
}

void WorkbenchWindow::refreshStyle()
{
    if (workspace) workspace->refreshStyle();
    if (profileDialog) profileDialog->refreshStyle();
}

void WorkbenchWindow::installInviteHandler()
{
#ifdef Q_OS_WIN
    QSettings handler(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\smartmeet"), QSettings::NativeFormat);
    const QString executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    handler.setValue(".", "URL:SmartMeet Meeting");
    handler.setValue("URL Protocol", QString());
    handler.setValue("shell/open/command/.", "\"" + executable + "\" \"%1\"");
    handler.sync();
    profileDialog->setStatus(handler.status() == QSettings::NoError
        ? QStringLiteral("已启用会议链接。打开后须确认入会；移动程序目录后需重新启用。")
        : QStringLiteral("无法写入当前用户的链接打开设置。"));
#else
    profileDialog->setStatus(QStringLiteral("可复制邀请链接；系统唤起注册仅提供 Windows 实现。"));
#endif
}

void WorkbenchWindow::copyInvitation()
{
    if (!meetingWindow || !meetingWindow->workspaceInMeeting()) return;
    const QString link = MeetingInvite::link(meetingWindow->workspaceRoom());
    if (link.isEmpty()) return;
    lastInvite = link;
    QApplication::clipboard()->setText(link);
    workspace->setHint(QStringLiteral("邀请链接已复制。对方打开后需确认加入。"));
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
        connect(returnAction, &QAction::triggered, this, [this] {
            workspace->showLobby();
            show();
            raise();
            activateWindow();
        });
        auto* copyInvite = meetingWindow->menuBar()->addAction(QStringLiteral("复制会议链接"));
        connect(copyInvite, &QAction::triggered, this, &WorkbenchWindow::copyInvitation);
        connect(meetingWindow, &MainWindow::workspaceJoined, this, [this](const QString& room) {
            workspace->setActiveRoom(room);
            archives->refreshRecent();
            meetingWindow->show();
            meetingWindow->raise();
            meetingWindow->activateWindow();
        });
        connect(meetingWindow, &MainWindow::workspaceStatus, this, [this](const QString& message) {
            if (!meetingWindow || !meetingWindow->workspaceInMeeting()) workspace->setActiveRoom({});
            workspace->setHint(message, true);
        });
        connect(meetingWindow, &MainWindow::workspaceLogoutRequested, this, &WorkbenchWindow::logoutAccount, Qt::QueuedConnection);
        connect(meetingWindow, &MainWindow::workspaceLeft, this, [this] {
            if (applicationClosing) return;
            workspace->setActiveRoom({});
            workspace->setHint(QStringLiteral("已离开会议，账号仍保持登录。"));
            archives->refreshRecent();
        });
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
    if (!session->ready()) {
        profileDialog->openAccount();
        return;
    }
    archives->setExternal(true, session->user());
    workspace->showArchives();
    show();
    raise();
    activateWindow();
}

void WorkbenchWindow::joinMeeting(const QString& room, bool create)
{
    if (applicationClosing) return;
    if (!session->ready()) {
        profileDialog->setStatus(QStringLiteral("请先登录，再创建或加入会议。"));
        profileDialog->openAccount();
        return;
    }
    if (meetingWindow && meetingWindow->workspaceInMeeting() && meetingWindow->workspaceRoom() != room
        && QMessageBox::question(this, QStringLiteral("切换会议"), QStringLiteral("需先离开当前会议再加入另一场会议，是否继续？"),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    ensureMeetingWindow();
    meetingWindow->joinWorkspaceRoom(room, create);
}

void WorkbenchWindow::updateAccount()
{
    const bool ready = session->ready();
    const QString identity = ready ? session->user() : QString();
    profileDialog->setAccount(identity, session->savingAvatar(), session->user());
    workspace->setAccount(identity);
    archives->setExternal(ready, identity);
    if (!ready || !accountWasReady) workspace->showLobby();
    if (ready && !accountWasReady) profileDialog->hide();
    accountWasReady = ready;
}

void WorkbenchWindow::logoutAccount()
{
    if (meetingWindow && meetingWindow->workspaceInMeeting()
        && QMessageBox::question(this, QStringLiteral("退出账号"), QStringLiteral("退出账号将同时离开当前会议，是否继续？"),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    if (meetingWindow) {
        meetingWindow->close();
        delete meetingWindow.data();
    }
    session->logout();
    profileDialog->openAccount();
}

void WorkbenchWindow::authenticate(const QString& user, const QString& password, bool registerFirst)
{
    if (!registerFirst && password.isEmpty() && session->restore(user)) return;
    if (meetingWindow) {
        meetingWindow->close();
        delete meetingWindow.data();
    }
    session->login(user, password, registerFirst);
}

void WorkbenchWindow::acceptInvite(const QString& link)
{
    if (applicationClosing || !link.trimmed().startsWith("smartmeet://", Qt::CaseInsensitive)) return;
    const auto room = MeetingInvite::roomFromText(link);
    if (room.isEmpty()) return;
    workspace->setInvitation(room);
    show();
    if (session->ready()) {
        raise();
        activateWindow();
    }
}

void WorkbenchWindow::checkClipboard()
{
    const QString link = QApplication::clipboard()->text();
    if (lastInvite == link) return;
    lastInvite = link;
    acceptInvite(link);
}

void WorkbenchWindow::openRecordings()
{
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
