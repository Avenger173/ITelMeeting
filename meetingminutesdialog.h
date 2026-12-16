#ifndef MEETINGMINUTESDIALOG_H
#define MEETINGMINUTESDIALOG_H

#include <QDialog>
#include <QJsonObject>
#include <QList>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

class MeetingMinutesDialog : public QDialog {
    Q_OBJECT
public:
    explicit MeetingMinutesDialog(QWidget* parent = nullptr);
    void setContext(bool available,const QString& room,const QString& session,bool canEdit);
    void openMinutes(const QJsonObject& selectedSummary);
    void receive(const QJsonObject& response);
    bool exportToFile(const QString& path,QString* error = nullptr) const;
signals:
    void requestDocument(const QJsonObject& request);
protected:
    void reject() override;
private:
    void refresh();
    void load();
    void send(const QJsonObject& request);
    void save();
    void startDraft();
    void updateControls();
    void markEdited();
    void apply(const QJsonObject& record);
    void setDocument(const QJsonObject& document);
    QJsonObject document() const;
    bool validRecord(const QJsonObject& record) const;
    bool discardChanges();
    QString exportText(bool markdown) const;
    QLabel* status = nullptr;
    QLabel* revisionLabel = nullptr;
    QLabel* countLabel = nullptr;
    bool conflict = false;
    QLabel* provenance = nullptr;
    QLineEdit* title = nullptr;
    QList<QPlainTextEdit*> sections;
    QPushButton* refreshButton = nullptr;
    QPushButton* draftButton = nullptr;
    QPushButton* saveButton = nullptr;
    QPushButton* exportButton = nullptr;
    QJsonObject source;
    QJsonObject candidate;
    QJsonObject saved;
    QJsonObject pendingSave;
    QString room;
    QString session;
    QString activeRequest;
    qint64 revision = 0;
    qint64 remoteRevision = 0;
    bool connected = false;
    bool permission = false;
    bool initialized = false;
    bool busy = false;
    bool dirty = false;
    bool populating = false;
};

#endif
