#pragma once
#include <QMainWindow>
#include <QPointer>

class QLabel;
class MainWindow;

class WorkbenchWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit WorkbenchWindow(QWidget* parent = nullptr);
    ~WorkbenchWindow() override;
    void shutdownMeeting();

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void openMeeting();
    void openRecordings();
    void refreshRecordingPath();
    QPointer<MainWindow> meetingWindow;
    QLabel* recordingPath = nullptr;
    bool applicationClosing = false;
};
