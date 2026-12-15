#pragma once
#include <QMainWindow>
#include <QPointer>

class AccountDialog;
class ClientSession;
class MainWindow;
class MeetingArchiveWidget;
class WorkspaceView;

class WorkbenchWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit WorkbenchWindow(QWidget* parent = nullptr);
    ~WorkbenchWindow() override;
    void shutdownMeeting();
    void acceptInvite(const QString& link);

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void refreshStyle();
    void openRecordings();
    void openArchives();
    void joinMeeting(const QString& room, bool create);
    void ensureMeetingWindow();
    void updateAccount();
    void logoutAccount();
    void checkClipboard();
    void authenticate(const QString& user, const QString& password, bool registerFirst);
    void installInviteHandler();
    void copyInvitation();

    ClientSession* session = nullptr;
    WorkspaceView* workspace = nullptr;
    AccountDialog* profileDialog = nullptr;
    MeetingArchiveWidget* archives = nullptr;
    QPointer<MainWindow> meetingWindow;
    QString lastInvite;
    bool accountWasReady = false;
    bool applicationClosing = false;
};
