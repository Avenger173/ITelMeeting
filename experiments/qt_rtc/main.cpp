#include "../../rtc/rtcsession.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTimer>
#include <QWebSocket>
#include <QUuid>
#include <QDebug>
#include <QNetworkProxy>
#include <QSet>
#include <cmath>

// Real Go authentication -> scoped token -> Debug Qt -> Release DLL -> SFU.
// Synthetic frames/PCM only: never opens a camera, microphone or audio output.
struct Peer : QObject {
    QWebSocket ws;
    RtcSession rtc;
    QString user, room, identity, password;
    int video = 0, audioSamples = 0, invalid = 0;
    bool publishing = false, token = false;
    bool publishOnConnect;
    bool registered = false, rejoinAttempted = false, removed = false;
    bool kickAcknowledged = false, unauthorizedRejected = false, rejoinRejected = false;
    int videoAfterKick = -1, audioAfterKick = -1;
    QString cachedURL, cachedToken;
    int firstVideo = 0, firstAudio = 0;
    QHash<QString, bool> memberPublishing;
    QSet<QString> commandReplies;
    bool reportedAudio = true, reportedVideo = true;
    bool reportedShare = false, syntheticShare = false, acceptShareStop = false;
    QString pendingShareAck;
    QColor lastFrameColor;
    QHash<QString,QString> memberRoles, commandStates;
    QSet<QString> commandErrors;
    int forbiddenCount = 0;
    double energy = 0;
    Peer(const QString& name, const QString& roomName, bool publish = true)
        : user(name), room(roomName), identity(room + "_" + user), publishOnConnect(publish) {
        ws.setProxy(QNetworkProxy::NoProxy);
        password = QUuid::createUuid().toString(); rtc.setPlaybackEnabled(false);
        connect(&rtc, &RtcSession::errorOccurred, this, [](const QString& message) { qCritical() << message; QCoreApplication::exit(3); });
        connect(&rtc, &RtcSession::publishingChanged, this, [this](bool active) {
            publishing = active;
            if (ws.state() == QAbstractSocket::ConnectedState) send({{"type", "update"}, {"pub", active}});
        });
        connect(&rtc, &RtcSession::closed, this, [this] { removed = true; });
        connect(&rtc, &RtcSession::videoFrameReady, this, [this](const QString& id, const QImage& image) {
            if (id == identity || image.size() != QSize(320, 180)) ++invalid; else ++video;
            lastFrameColor=image.pixelColor(image.width()/2,image.height()/2);
        });
        connect(&rtc, &RtcSession::audioPcmReady, this, [this](const QString& id, const QByteArray& pcm) {
            if (id == identity || pcm.size() % 2) ++invalid; else audioSamples += int(pcm.size() / 2);
            const auto *p = reinterpret_cast<const int16_t*>(pcm.constData());
            for (int i = 0; i < pcm.size() / 2; ++i) energy += double(p[i]) * p[i];
        });
        connect(&ws, &QWebSocket::connected, this, [this] {
            qInfo() << user << "business socket connected";
            send({{"type", registered ? "auth_login" : "auth_register"}, {"user", user}, {"password", password}});
        });
        connect(&ws, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) { qCritical() << user << ws.errorString(); });
        connect(&ws, &QWebSocket::textMessageReceived, this, [this](const QString& text) {
            const auto obj = QJsonDocument::fromJson(text.toUtf8()).object();
            const auto type = obj.value("type").toString();
            if (type == "members") {
                memberPublishing.clear();
                memberRoles.clear();
                for (const auto& entry : obj.value("members").toArray()) {
                    const auto member = entry.toObject();
                    memberPublishing.insert(member.value("stream").toString(), member.value("pub").toBool());
                    memberRoles.insert(member.value("stream").toString(),member.value("role").toString());
                    if (member.value("stream").toString() == identity) {
                        reportedAudio = member.value("audio").toBool(true);
                        reportedVideo = member.value("video").toBool(true);
                        reportedShare = member.value("share").toBool();
                    }
                }
            }
            if (type == "cmd_result") commandReplies.insert(obj.value("action").toString());
            if (type == "cmd_result") commandStates.insert(obj.value("action").toString(),obj.value("state").toString());
            if (type == "cmd_error") commandErrors.insert(obj.value("code").toString());
            qInfo() << user << "received type" << type;
            if (type == "auth_registered") {
                registered = true;
                send({{"type", "auth_login"}, {"user", user}, {"password", password}});
            }
            else if (type == "auth_ok") send({{"type", "join"}, {"room", room}, {"stream", identity}, {"user", user}});
            else if (type == "members" && !token) {
                for (const auto& m : obj.value("members").toArray()) if (m.toObject().value("stream") == identity) {
                    token = true;
                    send({{"type", "rtc_token"}, {"room", room}, {"stream", identity}, {"request_id", "qt-smoke"}}); break;
                }
            } else if (type == "rtc_token") {
                if (obj.value("identity") != identity || obj.value("room") != room) { QCoreApplication::exit(4); return; }
                cachedURL = obj.value("url").toString(); cachedToken = obj.value("token").toString();
                if (rtc.join(cachedURL, cachedToken))
                    rtc.setMedia(publishOnConnect, true, true);
            } else if (type == "cmd_result" && obj.value("action") == "kick") {
                kickAcknowledged = true;
                QTimer::singleShot(1000, this, [this] { videoAfterKick = video; audioAfterKick = audioSamples; });
            } else if (type == "cmd_error" && obj.value("code") == "forbidden") {
                unauthorizedRejected = true;
                ++forbiddenCount;
            } else if (type == "ctrl" && qEnvironmentVariableIntValue("SMARTMEET_RTC_ROOM_CONTROL_TEST") == 1) {
                if (obj.value("action") == "stop_share" && acceptShareStop) {
                    syntheticShare=false;
                    pendingShareAck=obj.value("request_id").toString();
                }
            } else if (type == "cmd_error" && obj.value("code") == "share_stop_timeout"
                       && qEnvironmentVariableIntValue("SMARTMEET_RTC_ROOM_CONTROL_TEST") == 1) {
            } else if (type == "ctrl" && qEnvironmentVariableIntValue("SMARTMEET_RTC_CONTROL_TEST") == 1) {
                const auto action = obj.value("action").toString();
                if (action == "unmute_audio" || action == "unmute_video") {
                    rtc.setMedia(true, true, true);
                    send({{"type", "update"}, {action == "unmute_audio" ? "audio" : "video", true}});
                }
            } else if (type == "cmd_error") {
                qCritical() << "Control failed" << obj.value("code").toString(); QCoreApplication::exit(8);
            } else if (type == "join_error" && obj.value("code") == "room_removed"
                       && qEnvironmentVariableIntValue("SMARTMEET_RTC_KICK_TEST") == 1) {
                rejoinRejected = true;
                ws.close();
            } else if (type == "rtc_error" || type == "auth_fail" || type == "join_error") {
                qCritical() << "Signaling rejected" << type << obj.value("code").toString(); QCoreApplication::exit(5);
            }
        });
    }
    void send(const QJsonObject& obj) { ws.sendTextMessage(QJsonDocument(obj).toJson(QJsonDocument::Compact)); }
};
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QString prefix = "rtc_smoke_" + QUuid::createUuid().toString(QUuid::Id128).left(8);
    const QString room = prefix;
    const bool receiverOnly = qEnvironmentVariableIntValue("SMARTMEET_RTC_RECEIVER_ONLY") == 1;
    const bool kickTest = qEnvironmentVariableIntValue("SMARTMEET_RTC_KICK_TEST") == 1;
    const bool controlTest = qEnvironmentVariableIntValue("SMARTMEET_RTC_CONTROL_TEST") == 1;
    const bool roomControlTest = qEnvironmentVariableIntValue("SMARTMEET_RTC_ROOM_CONTROL_TEST") == 1;
    const bool delayedPublish = qEnvironmentVariableIntValue("SMARTMEET_RTC_DELAY_PUBLISH") == 1;
    const bool reversePublish = qEnvironmentVariableIntValue("SMARTMEET_RTC_REVERSE_PUBLISH") == 1;
    Peer a(prefix + "a", room, !reversePublish), b(prefix + "b", room, !receiverOnly && !delayedPublish);
    qInfo() << "RTC test mode:" << (receiverOnly ? "A publishes / B receives only" : "both publish");
    // Usernames are printed only to allow deletion of these temporary test records.
    qInfo().noquote() << "Temporary test users:" << a.user << b.user;
    const QUrl url(qEnvironmentVariable("SMARTMEET_SIGNAL_URL", "ws://192.168.16.132:9001"));
    a.ws.open(url);
    if (kickTest) QObject::connect(&b.ws, &QWebSocket::disconnected, &app, [&] {
        if (!b.registered || b.rejoinAttempted) return;
        b.rejoinAttempted = true;
        QTimer::singleShot(200, &app, [&] { b.ws.open(url); });
    });
    // Publish before B enters; late subscriptions must receive already-published tracks.
    QTimer::singleShot(2000, &app, [&] { b.ws.open(url); });
    if (delayedPublish || reversePublish) QTimer::singleShot(6000, &app, [&] {
        Peer& latePublisher = reversePublish ? a : b;
        latePublisher.publishOnConnect = true;
        latePublisher.rtc.setMedia(true, true, true);
    });
    int tick = 0;
    QTimer frames, deadline;
    frames.setTimerType(Qt::PreciseTimer); frames.setInterval(10);
    QObject::connect(&frames, &QTimer::timeout, &app, [&] {
        QByteArray pcm(882, Qt::Uninitialized); // 441 samples @ 44.1k, exactly 10ms
        auto *samples = reinterpret_cast<int16_t*>(pcm.data());
        for (int i = 0; i < 441; ++i) samples[i] = int16_t(3000 * std::sin(6.2831853 * 440 * (tick * 441 + i) / 44100.0));
        a.rtc.feedAudio(pcm); b.rtc.feedAudio(pcm);
        if (tick % 3 == 0) {
            QImage image(320, 180, QImage::Format_RGBA8888); image.fill(QColor(tick % 255, 70, 140));
            if (roomControlTest) image.fill(QColor(30,40,230));
            a.rtc.feedVideo(image);
            if (roomControlTest && b.syntheticShare) image.fill(QColor(230,40,30));
            b.rtc.feedVideo(image);
            if (roomControlTest && !b.syntheticShare && !b.pendingShareAck.isEmpty()) {
                b.send({{"type","update"},{"share",false},{"share_request_id",b.pendingShareAck}});
                b.pendingShareAck.clear();
            }
        }
        ++tick;
    });
    frames.start(); deadline.setSingleShot(true);
    const int testSeconds = qEnvironmentVariableIntValue("SMARTMEET_RTC_TEST_SECONDS");
    deadline.setInterval(testSeconds >= 22 && testSeconds <= 1800 ? testSeconds * 1000 : 22000);
    if (controlTest) deadline.setInterval(29000);
    if (roomControlTest) deadline.setInterval(31000);
    if (!kickTest && !controlTest && !roomControlTest) {
    QTimer::singleShot(5000, &app, [&] { a.rtc.setMedia(true, false, false); });
    QTimer::singleShot(6000, &app, [&] { a.rtc.setMedia(true, true, true); });
    QTimer::singleShot(8000, &app, [&] {
        a.firstVideo = a.video; a.firstAudio = a.audioSamples;
        b.firstVideo = b.video; b.firstAudio = b.audioSamples;
        b.rtc.leave(); b.rtc.leave();
        b.send({{"type", "rtc_token"}, {"room", room}, {"stream", b.identity}, {"request_id", "qt-rejoin"}});
    });
    }
    RtcSession replay;
    replay.setPlaybackEnabled(false);
    bool cachedTokenAccepted = false, cachedTokenDenied = false, replayAttempted = false;
    int replayFrames = 0;
    QObject::connect(&replay, &RtcSession::connected, &app, [&] { cachedTokenAccepted = true; });
    QObject::connect(&replay, &RtcSession::errorOccurred, &app, [&](const QString&) { cachedTokenDenied = true; });
    QObject::connect(&replay, &RtcSession::videoFrameReady, &app, [&](const QString&, const QImage&) { ++replayFrames; });
    bool audioSilenced = false, audioRestored = false, videoSilenced = false, videoRestored = false;
    double sampleEnergy = 0;
    int sampleAudio = 0, sampleVideo = 0;
    auto control = [&](const QString& action) { a.send({{"type", "cmd"}, {"room", room}, {"to", b.identity}, {"action", action}}); };
    bool ignoredShareStayedVisible=false, sourceRestored=false, roleTransferred=false;
    if (roomControlTest) {
        QTimer::singleShot(4000,&app,[&]{ b.syntheticShare=true; b.send({{"type","update"},{"share",true}}); });
        QTimer::singleShot(6000,&app,[&]{ control("stop_share"); });
        QTimer::singleShot(15000,&app,[&]{
            ignoredShareStayedVisible=a.commandErrors.contains("share_stop_timeout") && b.reportedShare
                && a.lastFrameColor.red()>150 && a.lastFrameColor.blue()<100;
        });
        QTimer::singleShot(16000,&app,[&]{ b.acceptShareStop=true; control("stop_share"); });
        QTimer::singleShot(20000,&app,[&]{
            sourceRestored=!b.reportedShare && a.commandStates.value("stop_share")=="applied"
                && a.lastFrameColor.blue()>150 && a.lastFrameColor.red()<100;
        });
        QTimer::singleShot(21000,&app,[&]{ control("set_host"); });
        QTimer::singleShot(23000,&app,[&]{
            roleTransferred=a.memberRoles.value(b.identity)=="host" && a.memberRoles.value(a.identity)=="member";
            control("set_cohost");
        });
        QTimer::singleShot(24000,&app,[&]{ b.send({{"type","cmd"},{"room",room},{"to",a.identity},{"action","set_cohost"}}); });
        QTimer::singleShot(26000,&app,[&]{ a.send({{"type","cmd"},{"room",room},{"to",a.identity},{"action","set_host"}}); });
        QTimer::singleShot(27000,&app,[&]{ b.send({{"type","cmd"},{"room",room},{"to",a.identity},{"action","unset_cohost"}}); });
    }
    if (controlTest) {
        QTimer::singleShot(4000, &app, [&] { b.send({{"type","cmd"},{"room",room},{"to",a.identity},{"action","mute_audio"}}); });
        QTimer::singleShot(6000, &app, [&] { control("mute_audio"); });
        QTimer::singleShot(8000, &app, [&] { sampleEnergy=a.energy; sampleAudio=a.audioSamples; sampleVideo=a.video; });
        QTimer::singleShot(10000, &app, [&] {
            const double power=(a.energy-sampleEnergy)/qMax(1,a.audioSamples-sampleAudio);
            audioSilenced=power < 10000 && a.video-sampleVideo >= 15 && !b.reportedAudio;
            qInfo() << "SFU audio mute: power / video continues / success:" << power << a.video-sampleVideo << audioSilenced;
            b.rtc.setMedia(true, false, true);
        });
        QTimer::singleShot(11000, &app, [&] { control("unmute_audio"); });
        QTimer::singleShot(14000, &app, [&] {
            audioRestored=(a.energy-sampleEnergy)/qMax(1,a.audioSamples-sampleAudio) > 10000 && b.reportedAudio;
        });
        QTimer::singleShot(15000, &app, [&] { control("mute_video"); });
        QTimer::singleShot(17000, &app, [&] { sampleEnergy=a.energy; sampleAudio=a.audioSamples; sampleVideo=a.video; });
        QTimer::singleShot(20000, &app, [&] {
            videoSilenced=a.video == sampleVideo && (a.energy-sampleEnergy)/qMax(1,a.audioSamples-sampleAudio) > 10000 && !b.reportedVideo;
            qInfo() << "SFU video mute: received frames / audio continues / success:" << a.video-sampleVideo << a.audioSamples-sampleAudio << videoSilenced;
            b.rtc.setMedia(true, true, false);
        });
        QTimer::singleShot(21000, &app, [&] { control("unmute_video"); });
        QTimer::singleShot(25000, &app, [&] { videoRestored=a.video-sampleVideo >= 30 && b.reportedVideo; });
    }
    if (kickTest) {
        QTimer::singleShot(6000, &app, [&] {
            b.send({{"type", "cmd"}, {"room", room}, {"to", a.identity}, {"action", "kick"}});
        });
        QTimer::singleShot(8000, &app, [&] {
            a.firstVideo = a.video; b.firstVideo = b.video;
            a.send({{"type", "cmd"}, {"room", room}, {"to", b.identity}, {"action", "kick"}});
        });
        QTimer::singleShot(13000, &app, [&] {
            // Deliberately replay the victim's old token, bypassing business
            // admission. The Go RTC entry must reject this cached credential.
            if (b.removed && !b.cachedToken.isEmpty()) {
                replayAttempted = true;
                replay.join(b.cachedURL, b.cachedToken);
            }
        });
    }
    QObject::connect(&deadline, &QTimer::timeout, &app, [&] {
        frames.stop();
        if (roomControlTest) {
            const bool rolesOK=roleTransferred && a.forbiddenCount>=2 && a.memberRoles.value(a.identity)=="member"
                && a.memberRoles.value(b.identity)=="host" && b.commandReplies.contains("set_cohost") && b.commandReplies.contains("unset_cohost");
            const bool ok=ignoredShareStayedVisible && sourceRestored && rolesOK && a.video>=300 && b.video>=300
                && a.publishing && b.publishing && !a.invalid && !b.invalid;
            qInfo() << "Room control: ignored share timed out / actual source restored / role hierarchy / video A B:"
                << ignoredShareStayedVisible << sourceRestored << rolesOK << a.video << b.video;
            a.rtc.leave(); b.rtc.leave(); a.ws.close(); b.ws.close(); app.exit(ok ? 0 : 10);
            return;
        }
        if (controlTest) {
            const bool replies=a.commandReplies.contains("mute_audio") && a.commandReplies.contains("unmute_audio")
                && a.commandReplies.contains("mute_video") && a.commandReplies.contains("unmute_video");
            const bool ok=audioSilenced && audioRestored && videoSilenced && videoRestored && replies
                && b.unauthorizedRejected && a.publishing && b.publishing && !a.invalid && !b.invalid;
            qInfo() << "Control: audio mute / restore / video mute / restore / replies / forbidden:" << audioSilenced << audioRestored << videoSilenced << videoRestored << replies << b.unauthorizedRejected;
            a.rtc.leave(); b.rtc.leave(); a.ws.close(); b.ws.close(); app.exit(ok ? 0 : 9);
            return;
        }
        if (kickTest) {
            const bool coreOK = a.firstVideo >= 30 && b.firstVideo >= 30 && a.kickAcknowledged
                && b.unauthorizedRejected && b.rejoinRejected && b.removed && !b.publishing
                && a.publishing && a.videoAfterKick >= 0 && a.video == a.videoAfterKick
                && a.audioSamples == a.audioAfterKick;
            qInfo() << "Kick: unauthorized rejected / ack / SFU closed / business rejoin rejected / frames stopped:"
                << b.unauthorizedRejected << a.kickAcknowledged << b.removed << b.rejoinRejected << coreOK;
            qInfo() << "Cached JWT attempted / denied / accepted / replay frames:" << replayAttempted << cachedTokenDenied << cachedTokenAccepted << replayFrames;
            replay.leave(); a.rtc.leave(); b.rtc.leave(); a.ws.close(); b.ws.close();
            app.exit(coreOK && replayAttempted && cachedTokenDenied && !cachedTokenAccepted && replayFrames == 0 ? 0 : 7);
            return;
        }
        const bool bOK = b.firstVideo >= 30 && b.video - b.firstVideo >= 60
            && b.audioSamples - b.firstAudio >= 88200
            && b.energy / qMax(1, b.audioSamples) > 10000 && !b.invalid;
        const bool aOK = receiverOnly ? (a.video == 0 && a.audioSamples == 0)
            : (a.firstVideo >= 30 && a.video - a.firstVideo >= 60
               && a.audioSamples - a.firstAudio >= 88200 && a.energy / qMax(1, a.audioSamples) > 10000);
        const bool snapshotOK = a.memberPublishing.value(b.identity) == b.publishing
            && b.memberPublishing.value(a.identity) == a.publishing;
        const bool ok = aOK && bOK && !a.invalid && a.publishing && b.publishing == !receiverOnly && snapshotOK;
        qInfo() << "Business publication snapshots match RTC:" << snapshotOK;
        qInfo() << "A video/PCM/invalid:" << a.video << a.audioSamples << a.invalid;
        qInfo() << "B video/PCM/invalid:" << b.video << b.audioSamples << b.invalid;
        a.rtc.leave(); b.rtc.leave(); a.rtc.leave(); b.rtc.leave();
        a.ws.close(); b.ws.close(); app.exit(ok ? 0 : 6);
    });
    deadline.start(); return app.exec();
}
