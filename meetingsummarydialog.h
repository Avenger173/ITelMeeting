#ifndef MEETINGSUMMARYDIALOG_H
#define MEETINGSUMMARYDIALOG_H

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>

class QLabel;
class QListWidget;
class QTextBrowser;
class QPushButton;
class QCheckBox;
class QComboBox;
class MeetingMinutesDialog;

class MeetingSummaryDialog : public QDialog {
    Q_OBJECT
public:
    explicit MeetingSummaryDialog(QWidget* parent = nullptr);
    void setContext(bool connected,const QString& room,const QString& session,bool canGenerate,bool busy);
    void openSummary();
    bool prepareSessionChange();
    void receive(const QJsonObject& response);
    void finishGeneration(const QJsonObject& response);
signals:
    void requestHistory(const QJsonObject& request);
    void requestMinutes(const QJsonObject& request);
    void generateRequested();
private:
    void resizeEvent(QResizeEvent* event) override;
    void refresh();
    void rebuild(qint64 selected = 0);
    void render();
    void updateButtons();
    bool validRecord(const QJsonObject& record) const;
    void openMinutes();
    QLabel* status = nullptr;
    QLabel* contextLabel = nullptr;
    QComboBox* compactVersions = nullptr;
    QListWidget* versions = nullptr;
    QTextBrowser* content = nullptr;
    QPushButton* refreshButton = nullptr;
    QPushButton* generateButton = nullptr;
    QPushButton* minutesButton = nullptr;
    MeetingMinutesDialog* minutesDialog = nullptr;
    QCheckBox* showSources = nullptr;
    QJsonArray records;
    QString room;
    QString session;
    QString historyRequest;
    bool connected = false;
    bool canGenerate = false;
    bool busy = false;
    bool refreshAgain = false;
};

#endif
