#include "mainwindow.h"
#include "rtc/rtcsession.h"
#include "ui_mainwindow.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <QUrl>

void MainWindow::ensureRtcSession()
{
    if (rtcSession) return;
    rtcSession = new RtcSession(this);
    connect(rtcSession, &RtcSession::connected, this, [this] {
        rtcRetryCount = 0;
        appendRoomEvent("RTC 媒体连接成功");
        syncRtcMedia();
    });
    connect(rtcSession, &RtcSession::publishingChanged, this, [this](bool publishing) {
        if (isPublishing == publishing) return;
        isPublishing = publishing;
        if (signalConnected && signalAuthed) sendSignalUpdate();
        refreshRemoteTiles();
        updateMeetingStatsUi();
    });
    connect(rtcSession, &RtcSession::errorOccurred, this, [this](const QString& error) {
        appendRoomEvent(QString("RTC: %1").arg(error));
    });
    connect(rtcSession, &RtcSession::closed, this, [this] {
        if (!signalAuthed || !signalConnected || shuttingDown || manualSignalDisconnect || rtcRetryCount >= 3) return;
        const auto epoch = rtcEpoch;
        const int delay = 500 * (1 << rtcRetryCount++);
        QTimer::singleShot(delay, this, [this, epoch] { if (epoch == rtcEpoch) requestRtcToken(); });
    });
    connect(rtcSession, &RtcSession::videoFrameReady, this, [this](const QString& stream, const QImage& frame) {
        if (!signalAuthed || !memberStates.contains(stream)) return;
        const auto state = memberStates.value(stream);
        if (!state.pub || !state.video) return;
        latestRemoteFrames.insert(stream, frame);
        applyTileFrame(stream, frame);
        if (focusMode && focusedStream == stream && ui && ui->remoteVideolabel) {
            ui->remoteVideolabel->setPixmap(QPixmap::fromImage(frame).scaled(
                ui->remoteVideolabel->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }
        if (camRecording && recorder && recorder->isOpen() && !videoWorker && focusMode && focusedStream == stream)
            recorder->pushVideoFrame(frame);
    });
    connect(rtcSession, &RtcSession::audioPcmReady, this, [this](const QString& stream, const QByteArray& pcm) {
        if (camRecording && recorder && recorder->isOpen() && !audioWorker && focusMode && focusedStream == stream)
            recorder->pushAudioPCM(reinterpret_cast<const uint8_t*>(pcm.constData()), int(pcm.size() / 2));
    });
    connect(rtcSession, &RtcSession::participantRemoved, this, [this](const QString& stream) {
        latestRemoteFrames.remove(stream);
        refreshRemoteTiles();
    });
}

void MainWindow::syncRtcMedia()
{
    if (!rtcSession) return;
    rtcSession->setMedia(signalAuthed && signalConnected && videoWorker && !meetingStopped,
                         localAudioOn, localVideoOn);
}

void MainWindow::requestRtcToken()
{
    if (!rtcEnabled || !signalAuthed || !signalConnected || shuttingDown || manualSignalDisconnect
        || !memberStates.contains(selfStream) || !rtcTokenRequestId.isEmpty()) return;
    ensureRtcSession();
    if (rtcSession->isActive()) return;
    rtcTokenRequestId = QUuid::createUuid().toString(QUuid::Id128);
    const QString requestId = rtcTokenRequestId;
    QJsonObject request{{"type", "rtc_token"}, {"room", roomId}, {"stream", selfStream}, {"request_id", requestId}};
    signalSocket->sendTextMessage(QJsonDocument(request).toJson(QJsonDocument::Compact));
    QTimer::singleShot(12000, this, [this, requestId] {
        if (rtcTokenRequestId == requestId) {
            rtcTokenRequestId.clear();
            appendRoomEvent("RTC 连接凭据请求超时，请重新连接信令");
        }
    });
}

void MainWindow::handleRtcToken(const QJsonObject& message)
{
    const auto requestId = message.value("request_id").toString();
    if (rtcTokenRequestId.isEmpty() || requestId != rtcTokenRequestId || !signalAuthed) return;
    rtcTokenRequestId.clear();
    if (message.value("type") == "rtc_error") {
        appendRoomEvent(message.value("msg").toString("RTC 连接凭据获取失败"));
        return;
    }
    if (message.value("room").toString() != roomId || message.value("identity").toString() != selfStream) {
        appendRoomEvent("RTC 连接身份不匹配，已拒绝连接");
        return;
    }
    ensureRtcSession();
    const QUrl endpoint(message.value("url").toString());
    appendRoomEvent(QString("正在连接 RTC 媒体服务器：%1").arg(endpoint.toDisplayString(
        QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment)));
    if (rtcSession->join(message.value("url").toString(), message.value("token").toString())) syncRtcMedia();
}

void MainWindow::stopRtcSession()
{
    ++rtcEpoch;
    rtcTokenRequestId.clear();
    rtcRetryCount = 0;
    if (rtcSession) rtcSession->leave();
    isPublishing = false;
}
