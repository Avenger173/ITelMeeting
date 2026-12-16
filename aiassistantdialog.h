#ifndef AIASSISTANTDIALOG_H
#define AIASSISTANTDIALOG_H

#include <QDialog>
#include <QNetworkAccessManager>
#include <QStringList>
#include <QVector>
#include <QPointer>
#include <QNetworkReply>
#include <QJsonObject>
#include <QHash>
#include <QElapsedTimer>
#include "privateassistantclient.h"

class QCheckBox;
class QLabel;
class QPushButton;
class MeetingSummaryDialog;

QT_BEGIN_NAMESPACE
namespace Ui {
class AiAssistantDialog;
}
QT_END_NAMESPACE

class AiAssistantDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AiAssistantDialog(QWidget *parent = nullptr);
    ~AiAssistantDialog() override;

    void configureAssistant(bool enabled,
                            const QString &serviceBaseUrl,
                            const QString &assistantName,
                            int timeoutMs);
    void setSessionContext(const QString &profile,
                           const QString &roomId,
                           const QString &userId,
                           const QString &streamId);
    void openWithPrompt(const QString &prompt = QString(), bool autoSubmit = false);
    void setMeetingContext(bool connected, const QString& sessionId, bool canSummarize = false);
    void receiveSummaryMessage(const QJsonObject& response);
    void receiveMeetingAccess(const QJsonObject& response);
    void receivePrivateMessage(const QJsonObject& response);
    void setServerManaged(bool enabled);
    void receiveServerAnswer(const QJsonObject& response);
    void openStageSummary();

signals:
    void requestMeetingAccess(const QString& requestId);
    void revokeMeetingAccess();
    void sendPrivateRequest(const QJsonObject& request);
    void requestServerAnswer(const QJsonObject& request);
    void requestSharedDocument(const QJsonObject& request);
    void openArchiveRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onSendClicked();
    void onClearClicked();

private:
    struct ConversationTurn {
        QString role;
        QString content;
    };

    void appendTranscript(const QString &speaker, const QString &content);
    QString makeTranscriptLine(const QString &speaker, const QString &content, bool markdown = false) const;
    void refreshTranscriptView();
    void setPendingTranscript(const QString &speaker, const QString &content);
    void resolvePendingTranscript(const QString &speaker, const QString &content, bool markdown = false, const QString& detailId = QString());
    QString buildAssistantUrl() const;
    QString normalizedUrlBase(QString value) const;
    QString currentPendingSpeaker() const;
    void rememberTurn(const QString &role, const QString &content);
    void updateUiState();
    void resizePrompt();
    void restorePrompt(const QString& text);
    bool submitPrompt(const QString &prompt);
    bool postPrompt(const QString& prompt, const QString& token);
    void cancelCurrent();
    void displayAnswer(const QJsonObject& response, const QString& prompt);
    QString renderAnswerDetails(const QString& identity) const;
    void generateStageSummary();

private:
    Ui::AiAssistantDialog *ui = nullptr;
    QNetworkAccessManager *networkManager = nullptr;
    bool assistantEnabled = true;
    QString serviceBaseUrl = QStringLiteral("http://127.0.0.1:18080");
    QString assistantName = QStringLiteral("AI助手");
    int timeoutMs = 600000;
    bool requestInFlight = false;
    QElapsedTimer requestElapsed;
    bool composing = false;
    int historyMessageLimit = 8;

    QString activeProfile;
    QString roomId;
    QString userId;
    QString streamId;
    QVector<ConversationTurn> historyTurns;
    QStringList transcriptLines;
    struct AnswerDetails {
        QString status;
        QString coverage;
        QString sources;
        QString tools;
        bool showSources = false;
        bool showTools = false;
    };
    QHash<QString,AnswerDetails> answerDetails;
    int pendingTranscriptIndex = -1;
    QString pendingSpeaker;
    QPointer<QNetworkReply> activeReply;
    QString meetingSessionId;
    QString accessRequestId;
    QString queuedPrompt;
    QString threadId;
    bool meetingConnected = false;
    bool serverManaged = false;
    QString serverRequestId;
    bool canSummarize = false;
    bool pendingSummary = false;
    MeetingSummaryDialog* summaryDialog = nullptr;
    PrivateAssistantClient* privateHistory = nullptr;
    QCheckBox* savePrivateHistory = nullptr;
    QLabel* privateHistoryStatus = nullptr;
    QPushButton* restorePrivateButton = nullptr;
    QPushButton* earlierPrivateButton = nullptr;
    QPushButton* retryPrivateButton = nullptr;
};

#endif // AIASSISTANTDIALOG_H
