#include "sharedrecordercontroller.h"
#include <QJsonDocument>
#include <QNetworkRequest>
#include <QTimer>
#include <QUuid>
#include <QNetworkProxy>

SharedRecorderController::SharedRecorderController(QObject* parent) : QObject(parent) { network.setProxy(QNetworkProxy::NoProxy); }

SharedRecorderController::~SharedRecorderController()
{
    if (launchReply) { launchReply->disconnect(this); launchReply->abort(); }
}

void SharedRecorderController::setServiceUrl(const QUrl& url)
{
    const bool local = url.host() == "127.0.0.1" || url.host() == "localhost" || url.host() == "::1";
    serviceAddress = local && url.scheme() == "http" && url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment() && (url.path().isEmpty() || url.path() == "/") ? url : QUrl();
}

void SharedRecorderController::reset()
{
    requestId.clear();
    stopRequestId.clear();
    launchingRun.clear();
    if (launchReply) { launchReply->disconnect(this); launchReply->abort(); launchReply->deleteLater(); launchReply = nullptr; }
    emit changed();
}

void SharedRecorderController::setContext(bool active, const QString& room, const QString& session, const QString& signalUrl)
{
    if (!active || room != roomId || session != sessionId) reset();
    connected = active;
    roomId = room;
    sessionId = session;
    signalAddress = signalUrl;
}

void SharedRecorderController::start()
{
    if (!connected || sessionId.isEmpty() || pending()) return;
    stopRequestId.clear();
    requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString expected = requestId;
    emit sendControl({{"type","recorder_control"},{"action","prepare"},{"request_id",requestId}});
    emit changed();
    QTimer::singleShot(10000,this,[this,expected]{
        if (requestId != expected) return;
        requestId.clear();
        emit message(QStringLiteral("记录器授权超时，未启动的授权会由服务端自动清理"));
        emit changed();
    });
}

void SharedRecorderController::stop()
{
    reset();
    if (connected) {stopRequestId=QUuid::createUuid().toString(QUuid::WithoutBraces);emit sendControl({{"type","recorder_control"},{"action","stop"},{"request_id",stopRequestId}});}
}

void SharedRecorderController::cancelLaunch(const QString& run)
{
    if (connected && !run.isEmpty()) {stopRequestId=QUuid::createUuid().toString(QUuid::WithoutBraces);emit sendControl({{"type","recorder_control"},{"action","stop"},{"run_id",run},{"request_id",stopRequestId}});}
}

void SharedRecorderController::receive(const QJsonObject& payload)
{
    const QString kind = payload.value("type").toString();
    if (kind == "recorder_error" || kind == "recorder_result") {
        const QString responseId=payload.value("request_id").toString();
        const bool starting=!requestId.isEmpty()&&responseId==requestId;
        const bool stopping=!stopRequestId.isEmpty()&&responseId==stopRequestId;
        if(!connected||(!starting&&!stopping))return;
        if (payload.value("managed").toBool() && payload.value("state").toString() == "starting" && (requestId.isEmpty() || payload.value("request_id").toString() != requestId || payload.value("room").toString() != roomId || payload.value("session_id").toString() != sessionId)) return;
        if (payload.value("request_id").toString() == requestId) requestId.clear();
        if(stopping)stopRequestId.clear();
        const QString code=payload.value("code").toString();
        const QString failure=code=="server_recorder_unavailable"?QStringLiteral("服务器转写服务暂不可用，未启动的授权已清理；基础会议和已保存记录不受影响，恢复后需主持人手动重新开启；中断期间的语音不会自动补录"):QStringLiteral("共享转写操作未完成，请检查主持权限与服务器状态（%1）；基础会议可继续").arg(code);
        emit message(kind == "recorder_error" ? failure : (payload.value("managed").toBool() && payload.value("state").toString() == "starting" ? QStringLiteral("服务器已接管共享转写，正在连接媒体；无需本机启动语音服务") : QStringLiteral("共享转写停止授权已提交")));
        emit changed();
        return;
    }
    if (kind != "recorder_grant" || requestId.isEmpty() || payload.value("request_id").toString() != requestId) return;
    requestId.clear();
    const QString run = payload.value("run_id").toString();
    if (!serviceAddress.isValid() || serviceAddress.isEmpty()) { cancelLaunch(run); emit message(QStringLiteral("共享转写服务地址无效：当前只允许本机 HTTP 服务")); emit changed(); return; }
    if (!connected || payload.value("room").toString() != roomId || payload.value("session_id").toString() != sessionId) { cancelLaunch(run); emit changed(); return; }
    QJsonObject grant;
    for (const QString& field : {QStringLiteral("run_id"),QStringLiteral("session_id"),QStringLiteral("room"),QStringLiteral("url"),QStringLiteral("token")}) grant.insert(field,payload.value(field));
    grant.insert("signal_url",signalAddress);
    QUrl endpoint = serviceAddress;
    endpoint.setPath("/recorders");
    QNetworkRequest request(endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    request.setTransferTimeout(10000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    launchingRun = run;
    auto* reply = network.post(request,QJsonDocument(grant).toJson(QJsonDocument::Compact));
    launchReply = reply;
    connect(reply,&QNetworkReply::finished,this,[this,reply,run]{
        const bool current = launchReply == reply && launchingRun == run;
        if (!current) { reply->deleteLater(); return; }
        launchReply = nullptr;
        launchingRun.clear();
        const QJsonObject response = QJsonDocument::fromJson(reply->readAll()).object();
        const QString state = response.value("state").toString();
        const bool accepted = reply->error() == QNetworkReply::NoError && response.value("run_id").toString() == run && (state == "starting" || state == "running");
        if (!accepted) {
            cancelLaunch(run);
            emit message(QStringLiteral("共享转写启动失败：请先启动本机会议语音服务，并检查记录器依赖、模型和端点配置；未启动的授权已请求回收"));
        } else emit message(QStringLiteral("记录器已由独立语音服务托管，正在等待媒体连接；已保存结果会显示在“转写”页"));
        reply->deleteLater();
        emit changed();
    });
    emit changed();
}
