#include "privateassistantclient.h"
#include <QUuid>
#include <QRegularExpression>

PrivateAssistantClient::PrivateAssistantClient(QObject* parent) : QObject(parent)
{
    timeout.setSingleShot(true);
    timeout.setInterval(10000);
    connect(&timeout,&QTimer::timeout,this,[this]{
        requestId.clear();
        emit statusChanged(saving ? QStringLiteral("回答仍在本机，保存未确认；可重试保存，不必再次调用模型") : QStringLiteral("私有历史读取超时，可重新恢复"));
        emit changed();
    });
}

void PrivateAssistantClient::resetThread()
{
    timeout.stop();
    requestId.clear();
    pendingSave = {};
    selectedThread.clear();
    beforeId = 0;
    more = false;
    emit statusChanged(QStringLiteral("新对话只重置本机内容，不删除服务器历史；是否保存后续回答以勾选状态为准"));
    emit changed();
}

void PrivateAssistantClient::setContext(bool active, const QString& room, const QString& session)
{
    if (!active || room != roomId || session != sessionId) resetThread();
    connected = active;
    roomId = room;
    sessionId = session;
    emit changed();
}

void PrivateAssistantClient::send(QJsonObject request)
{
    requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    request.insert("room",roomId);
    request.insert("session_id",sessionId);
    request.insert("request_id",requestId);
    timeout.start();
    emit changed();
    emit sendRequest(request);
}

void PrivateAssistantClient::save(const QString& thread, const QString& question, const QString& answer, const QString& provider, const QString& model)
{
    if (!connected || busy() || unsaved()) return;
    pendingSave = {{"type","assistant_private_save"},{"thread_id",thread},{"turn_id",QUuid::createUuid().toString(QUuid::Id128)},
                   {"question",question},{"answer",answer},{"provider",provider},{"model",model}};
    retry();
}

void PrivateAssistantClient::retry()
{
    if (!connected || busy() || !unsaved()) return;
    saving = true;
    emit statusChanged(QStringLiteral("正在保存本场私有问答，仅本人可恢复…"));
    send(pendingSave);
}

void PrivateAssistantClient::restore(bool earlier)
{
    if (!connected || busy() || unsaved() || (earlier && !more)) return;
    saving = false;
    loadingEarlier = earlier;
    emit statusChanged(QStringLiteral("正在读取本人本场私有对话…"));
    send({{"type","assistant_private_history"},{"thread_id",earlier ? selectedThread : QString()},
          {"before_id",earlier ? beforeId : 0},{"limit",10}});
}

void PrivateAssistantClient::receive(const QJsonObject& response)
{
    if (!connected || requestId.isEmpty() || response.value("request_id").toString() != requestId || response.value("room").toString() != roomId || response.value("session_id").toString() != sessionId) return;
    const QString type = response.value("type").toString();
    const QString expected = saving ? QStringLiteral("assistant_private_saved") : QStringLiteral("assistant_private_history");
    const QString failure = saving ? QStringLiteral("assistant_private_save_error") : QStringLiteral("assistant_private_history_error");
    if (type != expected && type != failure) return;
    timeout.stop();
    requestId.clear();
    if (type == failure) {
        emit statusChanged(saving ? QStringLiteral("回答未确认保存（%1），可点击重试保存").arg(response.value("code").toString()) : QStringLiteral("私有历史读取失败（%1），请确认已入会且服务已更新").arg(response.value("code").toString()));
    } else if (saving) {
        if (response.value("turn_id") != pendingSave.value("turn_id") || response.value("thread_id") != pendingSave.value("thread_id")) {
            emit statusChanged(QStringLiteral("保存回执不匹配，仍保留本机待保存内容"));
        } else {
            pendingSave = {};
            emit statusChanged(QStringLiteral("本轮问答已私有保存，仅本人本场可恢复"));
        }
    } else {
        const QString thread = response.value("thread_id").toString();
        const QJsonArray turns = response.value("turns").toArray();
        const qint64 next = response.value("next_before_id").toInteger();
        const bool hasMore = response.value("has_more").toBool();
        const QRegularExpression identity("^[a-f0-9]{32}$");
        bool valid = turns.size() <= 10 && (thread.isEmpty() ? turns.isEmpty() && next == 0 && !hasMore : identity.match(thread).hasMatch());
        qint64 previous = 0;
        for (const auto& value : turns) {
            const auto turn = value.toObject();
            const qint64 current = turn.value("id").toInteger();
            valid = valid && current > previous && (!loadingEarlier || current < beforeId) && turn.value("thread_id").toString() == thread && identity.match(turn.value("turn_id").toString()).hasMatch() && !turn.value("question").toString().isEmpty() && !turn.value("answer").toString().isEmpty();
            previous = current;
        }
        valid = valid && (turns.isEmpty() ? next == 0 && !hasMore : next == turns.first().toObject().value("id").toInteger()) && (!loadingEarlier || thread == selectedThread);
        if (!valid) emit statusChanged(QStringLiteral("私有历史分页异常，未覆盖当前对话"));
        else {
            selectedThread = thread;
            beforeId = next;
            more = hasMore;
            emit historyReady(turns,thread,loadingEarlier);
            emit statusChanged(turns.isEmpty() ? QStringLiteral("本场尚无本人已保存的私有问答") : QStringLiteral("历史已恢复；历史回答不代表本次重新查询或核验"));
        }
    }
    emit changed();
}
