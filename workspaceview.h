#pragma once

#include <QJsonArray>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QBoxLayout;
class QStackedWidget;
class QVBoxLayout;
class RecentMeetingRow;

class WorkspaceView : public QWidget {
    Q_OBJECT
public:
    explicit WorkspaceView(QWidget* archive, QWidget* parent = nullptr);
    void setAccount(const QString& identity);
    void setInvitation(const QString& room);
    void setActiveRoom(const QString& room);
    void setHint(const QString& message, bool error = false);
    void setRecent(const QJsonArray& records, const QString& notice);
    void showArchives();
    void showLobby();
    void refreshStyle();

signals:
    void profileRequested();
    void archivesRequested();
    void recentRequested(const QString& sessionId);
    void recordingsRequested();
    void joinRequested(const QString& room, bool create);
    void copyRequested();
    void returnRequested();

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void updateLayout();
    void updateNavigation();
    void setCreating(bool enabled);
    void submit();
    void refreshAvatars();

    QBoxLayout *shell, *navigationLayout, *entryLayout, *activeLayout;
    QVBoxLayout *bodyLayout, *joinLayout;
    QStackedWidget* pages;
    QWidget *navigation, *lobby, *content, *panel, *activePanel;
    QPushButton *profile, *meetingNav, *archiveNav, *recordings, *menuButton;
    QPushButton *createMode, *join, *create, *random, *copy, *resume;
    QLabel *brand, *logo, *entryLabel, *hint, *privacy, *lock, *activeLabel, *empty, *emptyIcon;
    QLineEdit* roomEntry;
    QList<RecentMeetingRow*> rows;
    QString account, joinDraft;
    bool creating = false;
    int layoutMode = -1;
};
