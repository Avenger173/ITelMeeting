#pragma once

#include <QDialog>

class QLabel;
class QLineEdit;
class QPushButton;
class QGridLayout;
class QScrollArea;
class QToolButton;

class AccountDialog : public QDialog {
    Q_OBJECT
public:
    explicit AccountDialog(const QString& endpoint, const QString& configPath, QWidget* parent = nullptr);
    void setAccount(const QString& identity, bool saving, const QString& suggestedUsername = {});
    void setStatus(const QString& message);
    void refreshStyle();
    void openAccount();

signals:
    void authenticateRequested(const QString& user, const QString& password, bool registerFirst);
    void logoutRequested();
    void avatarRequested(const QString& value);
    void installInvitesRequested();

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void fitContent();
    void refreshAvatar();
    void arrangeChoices(int width);
    void authenticate(bool registerFirst);
    void pickAvatar(const QString& value);

    QString account;
    QScrollArea* scroll;
    QWidget *content, *loginForm, *avatarPicker, *advanced;
    QGridLayout* choices;
    QList<QPushButton*> presets;
    QLabel *avatar, *heading, *summary, *status;
    QLineEdit *username, *password;
    QPushButton *login, *logout;
    QToolButton* toggle;
    int columns = 0;
};
