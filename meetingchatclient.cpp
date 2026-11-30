#include "meetingchatclient.h"
#include <QJsonArray>
#include <QUuid>
#include <iterator>

MeetingChatClient::MeetingChatClient(QObject* parent, const QString& kind) : QObject(parent), recordType(kind == "transcript" ? kind : QStringLiteral("chat"))
{
    timeout.setSingleShot(true);
    timeout.setInterval(10000);
    connect(&timeout,&QTimer::timeout,this,[this]{ fail(QStringLiteral("同步超时，点击同步按钮重试")); });
}

void MeetingChatClient::join(const QString& room, const QString& session)
{
    if (room.isEmpty() || session.isEmpty()) return;
    const bool changed = room != roomId || session != sessionId;
    if (changed) {
        timeout.stop();
        requestId.clear();
        roomId = room;
        sessionId = session;
        lastSequence = 0;
        highestObserved = 0;
        buffered.clear();
        emit sessionChanged();
    }
    const bool reconnecting = !connected;
    connected = true;
    if (changed || reconnecting) synchronize();
}

void MeetingChatClient::disconnect()
{
    connected = false;
    timeout.stop();
    requestId.clear();
    buffered.clear();
    emit statusChanged(QStringLiteral("未连接，入会后同步记录"));
}

void MeetingChatClient::synchronize()
{
    if (!connected || sessionId.isEmpty() || !requestId.isEmpty()) return;
    requestPage();
}

void MeetingChatClient::requestPage(qint64 through)
{
    requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    requestedAfter = lastSequence;
    requestedThrough = through;
    QJsonObject request{{"type",recordType+"_history"},{"room",roomId},{"session_id",sessionId},
                        {"after_seq",lastSequence},{"limit",100},{"request_id",requestId}};
    if (through >= 0) request.insert("through_seq",through);
    timeout.start();
    emit statusChanged(recordType == "transcript" ? QStringLiteral("正在同步本场转写…") : QStringLiteral("正在同步本场聊天记录…"));
    emit sendRequest(request);
}

void MeetingChatClient::fail(const QString& detail)
{
    timeout.stop();
    requestId.clear();
    emit statusChanged(detail);
}

void MeetingChatClient::flushMessages()
{
    while (buffered.contains(lastSequence+1)) {
        const QJsonObject message = buffered.take(++lastSequence);
        emit messageReady(message);
    }
    while (buffered.size() > 256) buffered.erase(std::prev(buffered.end()));
}

void MeetingChatClient::receive(const QJsonObject& message)
{
    if (!connected || sessionId.isEmpty()) return;
    const QString type = message.value("type").toString();
    if (type == recordType+"_history_error") {
        if (!requestId.isEmpty() && message.value("request_id").toString() == requestId)
            fail(message.value("msg").toString(QStringLiteral("同步失败，点击同步按钮重试")));
        return;
    }
    if (message.value("room").toString() != roomId || message.value("session_id").toString() != sessionId) return;
    if (type == recordType) {
        const qint64 sequence = message.value("seq").toVariant().toLongLong();
        if (sequence <= lastSequence || message.value("stream").toString().isEmpty() || message.value("content").toString().trimmed().isEmpty()) return;
        highestObserved = qMax(highestObserved,sequence);
        buffered.insert(sequence,message);
        while (buffered.size() > 256) buffered.erase(std::prev(buffered.end()));
        if (requestId.isEmpty()) {
            flushMessages();
            if (lastSequence < highestObserved) synchronize();
        }
        return;
    }
    if (type != recordType+"_history" || requestId.isEmpty() || message.value("request_id").toString() != requestId) return;
    const qint64 through = message.value("through_seq").toVariant().toLongLong();
    const qint64 next = message.value("next_seq").toVariant().toLongLong();
    const QJsonArray records = message.value("messages").toArray();
    qint64 expected = requestedAfter;
    bool valid = through >= requestedAfter && (requestedThrough < 0 || through == requestedThrough) && records.size() <= 100;
    for (const auto& value : records) {
        const QJsonObject record = value.toObject();
        const qint64 sequence = record.value("seq").toVariant().toLongLong();
        if (record.value("session_id").toString() != sessionId || sequence != ++expected || sequence > through || record.value("stream").toString().isEmpty() || record.value("content").toString().trimmed().isEmpty()) valid = false;
    }
    if (!valid || next != expected || message.value("has_more").toBool() != (next < through) || (next == requestedAfter && next < through)) {
        fail(QStringLiteral("记录分页不完整，点击同步按钮重试"));
        return;
    }
    timeout.stop();
    requestId.clear();
    for (const auto& value : records) {
        const QJsonObject record = value.toObject();
        const qint64 sequence = record.value("seq").toVariant().toLongLong();
        if (sequence > lastSequence) buffered.insert(sequence,record);
    }
    flushMessages();
    if (lastSequence < through) requestPage(through);
    else if (lastSequence < highestObserved) requestPage();
    else emit statusChanged(recordType == "transcript" ? QStringLiteral("本场转写已同步（开启前及中断期间不补编）") : QStringLiteral("本场聊天记录已同步"));
}
