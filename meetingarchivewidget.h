#pragma once
#include <QWidget>
#include <QJsonObject>
#include <QJsonArray>
#include <QWebSocket>
#include <QHash>
class QLineEdit;
class QLabel;
class QPushButton;
class QListWidget;
class QTextBrowser;
class QTabWidget;
class MeetingSummaryDialog;

class MeetingArchiveWidget : public QWidget {
 Q_OBJECT
public:
 explicit MeetingArchiveWidget(QWidget* parent=nullptr);
 ~MeetingArchiveWidget() override;
 void setExternal(bool available,const QString& user=QString());
 void receive(const QJsonObject& response);
 void disconnectAccount();
 void addRecording(const QString& user,const QString& session,const QString& path);
 void setWorkspaceOnly();
 void refreshRecent();
 bool selectSession(const QString& sessionId);
 bool prepareClose();
signals:
 void recentChanged(const QJsonArray& records,const QString& notice);
 void request(const QJsonObject& request);
 void loginRequested();
private:
 void resizeEvent(QResizeEvent* event) override;
 void updateLayout();
 void updateActions();
 void send(QJsonObject request);
 void track(QJsonObject request,const QString& section);
 void list(bool more=false);
 void select();
 void loadSection(bool more=false);
 void openDocuments();
 void renderRecordings();
 void reset();
 QWebSocket socket;
 QLineEdit *username=nullptr,*password=nullptr;
 QLabel *status=nullptr,*server=nullptr;
 QPushButton *login=nullptr,*next=nullptr,*moreRecords=nullptr,*documents=nullptr;
 QWidget *listPane=nullptr,*detailPane=nullptr;
 QLabel *emptyState=nullptr,*selectionLabel=nullptr;
 QPushButton *back=nullptr,*attach=nullptr,*refreshSection=nullptr;
 QListWidget* meetings=nullptr;
 QTabWidget* tabs=nullptr;
 QList<QTextBrowser*> views;
 MeetingSummaryDialog* summary=nullptr;
 QHash<QString,QString> requests;
 QJsonObject selected;
 QJsonArray records;
 QString user,url,summaryRequest,privateThread;
 QString listBoundary;
 QString sectionHtml;
 qint64 listBefore=0,after=0,beforePrivate=0;
 bool external=false,connected=false,canEdit=false;
 bool documentsReady=false;
 bool workspaceOnly=false;
 bool showDetail=false;
};
