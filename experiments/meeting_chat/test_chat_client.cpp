#include "../../meetingchatclient.h"
#include <QJsonArray>
#include <QSignalSpy>
#include <QtTest>

class ChatClientTest : public QObject {
    Q_OBJECT
private:
    QJsonObject record(qint64 sequence, const QString& session = "session") {
        return {{"type","chat"},{"room","room1"},{"session_id",session},{"seq",sequence},
                {"stream","room1_alice"},{"content",QString::number(sequence)},{"ts",1}};
    }
    QJsonObject page(const QJsonObject& request, qint64 through, const QJsonArray& messages) {
        const qint64 next = messages.isEmpty() ? request.value("after_seq").toInteger() : messages.last().toObject().value("seq").toInteger();
        return {{"type","chat_history"},{"room","room1"},{"session_id","session"},
                {"request_id",request.value("request_id")},{"messages",messages},{"next_seq",next},
                {"through_seq",through},{"has_more",next < through}};
    }
private slots:
    void transcriptStreamIsSeparateAndRecoversHistory() {
        MeetingChatClient client(nullptr,QStringLiteral("transcript"));
        QSignalSpy requests(&client,&MeetingChatClient::sendRequest), delivered(&client,&MeetingChatClient::messageReady);
        client.join("room1","session");
        const auto request = requests.last().first().toJsonObject();
        QCOMPARE(request.value("type").toString(),QStringLiteral("transcript_history"));
        client.receive(record(1));
        QCOMPARE(delivered.size(),0);
        auto speech = record(1);
        speech.insert("kind","speech");
        auto gap = record(2);
        gap.insert("kind","gap");
        gap.insert("content",QStringLiteral("[转写缺口：识别队列已满]"));
        auto history = page(request,2,{speech,gap});
        history.insert("type","transcript_history");
        client.receive(history);
        QCOMPARE(client.cursor(),2);
        QCOMPARE(delivered.size(),2);
        auto live = record(3);
        live.insert("type","transcript");
        client.receive(live);
        client.receive(live);
        QCOMPARE(client.cursor(),3);
        QCOMPARE(delivered.size(),3);
        client.disconnect();
        client.join("room1","session");
        QCOMPARE(requests.last().first().toJsonObject().value("after_seq").toInteger(),3);
    }
    void boundedLiveBufferStillRecoversDroppedTail() {
        MeetingChatClient client;
        QSignalSpy requests(&client,&MeetingChatClient::sendRequest), delivered(&client,&MeetingChatClient::messageReady);
        client.join("room1","session");
        const auto first = requests.last().first().toJsonObject();
        for (int sequence=1; sequence<=300; ++sequence) client.receive(record(sequence));
        client.receive(page(first,0,{}));
        QCOMPARE(client.cursor(),256);
        QCOMPARE(requests.size(),2);
        QJsonArray tail;
        for (int sequence=257; sequence<=300; ++sequence) tail.append(record(sequence));
        client.receive(page(requests.last().first().toJsonObject(),300,tail));
        QCOMPARE(client.cursor(),300);
        QCOMPARE(delivered.size(),300);
    }
    void paginationAndConcurrentLiveMessages() {
        MeetingChatClient client;
        QSignalSpy requests(&client,&MeetingChatClient::sendRequest), delivered(&client,&MeetingChatClient::messageReady);
        client.join("room1","session");
        QCOMPARE(requests.size(),1);
        const auto first = requests.last().first().toJsonObject();
        client.receive(record(4));
        QCOMPARE(delivered.size(),0);
        client.receive(page(first,3,{record(1),record(2)}));
        QCOMPARE(delivered.size(),2);
        QCOMPARE(requests.size(),2);
        const auto second = requests.last().first().toJsonObject();
        QCOMPARE(second.value("after_seq").toInteger(),2);
        QCOMPARE(second.value("through_seq").toInteger(),3);
        client.receive(page(second,3,{record(3)}));
        QCOMPARE(client.cursor(),4);
        QCOMPARE(delivered.size(),4);
        client.receive(record(4));
        QCOMPARE(delivered.size(),4);
        for (int index=0; index<4; ++index) QCOMPARE(delivered[index].first().toJsonObject().value("seq").toInteger(),index+1);
    }
    void reconnectKeepsCursorAndRejectsStaleReply() {
        MeetingChatClient client;
        QSignalSpy requests(&client,&MeetingChatClient::sendRequest), delivered(&client,&MeetingChatClient::messageReady);
        client.join("room1","session");
        const auto oldRequest = requests.last().first().toJsonObject();
        client.receive(page(oldRequest,1,{record(1)}));
        client.disconnect();
        client.join("room1","session");
        QCOMPARE(requests.last().first().toJsonObject().value("after_seq").toInteger(),1);
        client.receive(page(oldRequest,2,{record(2)}));
        QCOMPARE(client.cursor(),1);
        client.receive(page(requests.last().first().toJsonObject(),2,{record(2)}));
        QCOMPARE(delivered.size(),2);
        client.join("room1","new-session");
        QCOMPARE(client.cursor(),0);
        client.receive(record(3));
        QCOMPARE(delivered.size(),2);
    }
    void gapTriggersResyncAndInvalidPageDoesNotAdvance() {
        MeetingChatClient client;
        QSignalSpy requests(&client,&MeetingChatClient::sendRequest), delivered(&client,&MeetingChatClient::messageReady);
        client.join("room1","session");
        client.receive(page(requests.last().first().toJsonObject(),0,{}));
        client.receive(record(2));
        QCOMPARE(requests.size(),2);
        auto request = requests.last().first().toJsonObject();
        client.receive(page(request,2,{record(2)}));
        QCOMPARE(client.cursor(),0);
        QCOMPARE(delivered.size(),0);
        client.synchronize();
        request = requests.last().first().toJsonObject();
        client.receive(page(request,2,{record(1),record(2)}));
        QCOMPARE(client.cursor(),2);
        QCOMPARE(delivered.size(),2);
    }
};

QTEST_GUILESS_MAIN(ChatClientTest)
#include "test_chat_client.moc"
