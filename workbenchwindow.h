#pragma once
#include <QMainWindow>
#include <QPointer>

class QLabel;
class MainWindow;
class MeetingArchiveWidget;
class QStackedWidget;
class ClientSession;
class QLineEdit;
class QPushButton;
class QDialog;

class WorkbenchWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit WorkbenchWindow(QWidget* parent = nullptr);
    ~WorkbenchWindow() override;
    void shutdownMeeting();
    void acceptInvite(const QString& link);

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void openMeeting();
    void openRecordings();
    void refreshRecordingPath();
    void openArchives();
    void joinMeeting(bool create);
    void ensureMeetingWindow();
    void updateAccount();
    void logoutAccount();
    void checkClipboard();
    void authenticate(bool registerFirst);
    ClientSession* session=nullptr;
    QLineEdit *accountName=nullptr,*accountPassword=nullptr,*roomEntry=nullptr;
    QLabel *accountStatus=nullptr,*accountSummary=nullptr,*inviteHint=nullptr;
    QPushButton *loginButton=nullptr,*registerButton=nullptr,*logoutButton=nullptr;
    QPushButton *accountButton=nullptr,*avatarPreview=nullptr;
    QDialog* profileDialog=nullptr;
    QWidget* avatarPicker=nullptr;
    QLabel* accountHeading=nullptr;
    bool accountWasReady=false;
    QString lastInvite;
    MeetingArchiveWidget* archives=nullptr;
    QStackedWidget* pages=nullptr;
    QPointer<MainWindow> meetingWindow;
    QLabel* recordingPath = nullptr;
    bool applicationClosing = false;
};
