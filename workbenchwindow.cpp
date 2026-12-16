#include "workbenchwindow.h"
#include "accountdialog.h"
#include "apppaths.h"
#include "clientsession.h"
#include "desktopstyle.h"
#include "mainwindow.h"
#include "meetingarchivewidget.h"
#include "meetinginvite.h"
#include "workspaceview.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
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
        meetingWindow->setAttribute(Qt::WA_DeleteOnClose,false);
        connect(meetingWindow, &MainWindow::homeRequested, this, [this] {
            workspace->showLobby();
            show();
            raise();
            activateWindow();
        });
        connect(meetingWindow, &MainWindow::copyInvitationRequested, this, &WorkbenchWindow::copyInvitation);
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
        && !DesktopStyle::confirm(this, QString("切换到会议 %1？").arg(room),
            QString("将先离开会议 %1，停止本机音视频和录制。其他成员可以继续参会。").arg(meetingWindow->workspaceRoom()),
            create ? "离开并创建" : "离开并加入")) return;
    if (!session->ready() || applicationClosing) return;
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
        && !DesktopStyle::confirm(profileDialog, "退出账号并离开会议？",
            "本机将停止参会并清除自动登录凭证。只想离开本场，请在会场点“离开”。",
            "退出账号",DesktopStyle::ActionType::Destructive)) return;
    if (!archives->prepareClose()) return;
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
    if (directory.isEmpty()) { DesktopStyle::warning(this,"录制目录不可用",error); return; }
    if (!QDir().mkpath(directory) || !QDesktopServices::openUrl(QUrl::fromLocalFile(directory)))
        DesktopStyle::warning(this,"无法打开录制目录",QString("请检查磁盘是否可用、目录是否允许访问。\n%1").arg(QDir::toNativeSeparators(directory)));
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
    if (meetingWindow && meetingWindow->workspaceInMeeting() && !applicationClosing
        && !DesktopStyle::confirm(this, "离开会议并退出 SmartMeet？",
            "本机将停止参会和录制，账号保持登录。若要继续参会，请改为最小化工作台。",
            "退出软件", DesktopStyle::ActionType::Destructive)) {
        event->ignore();
        return;
    }
    if (!applicationClosing && !archives->prepareClose()) {
        event->ignore();
        return;
    }
    shutdownMeeting();
    event->accept();
    QMetaObject::invokeMethod(qApp,"quit",Qt::QueuedConnection);
}
