import argparse
import json
import os
from pathlib import Path
import secrets
import time
import websocket


class Member:
    def __init__(self, endpoint, user, password):
        self.user = user
        self.connection = websocket.create_connection(endpoint, timeout=8)
        self.send(type='auth_register', user=user, password=password)
        assert self.receive('auth_registered')['user'] == user
        self.send(type='auth_login', user=user, password=password)
        assert self.receive('auth_ok')['user'] == user

    def send(self, **message):
        self.connection.send(json.dumps(message, ensure_ascii=False))

    def receive(self, kind):
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            message = json.loads(self.connection.recv())
            if message['type'] == kind:
                return message
            assert message['type'] in ('members', 'chat'), message
        raise RuntimeError('No response: ' + kind)

    def join(self, room):
        self.room = room
        self.send(type='join', room=room, stream=room+'_'+self.user)
        self.session = self.receive('members')['session_id']
        return self.session

    def chat(self, text, msg_id):
        self.send(type='chat', room=self.room, content=text, msg_id=msg_id, user='forged', stream='forged')
        result = self.receive('chat')
        assert result['user'] == self.user and result['stream'] == self.room+'_'+self.user
        return result

    def history(self, after=0, limit=100, through=None, session=None):
        request = dict(type='chat_history', room=self.room, session_id=session or self.session,
                       after_seq=after, limit=limit, request_id=secrets.token_hex(8))
        if through is not None:
            request['through_seq'] = through
        self.send(**request)
        return self.receive('chat_history' if session is None else 'chat_history_error')

    def leave(self):
        self.send(type='leave')
        self.send(type='ping')
        self.receive('pong')


def run(endpoint):
    nonce = secrets.token_hex(4)
    password = secrets.token_hex(16)
    room = 'chat_smoke_'+nonce
    first = Member(endpoint, 'rtc_smoke_'+nonce+'a', password)
    second = None
    try:
        session = first.join(room)
        for index in range(105):
            record = first.chat('历史中文🙂-'+str(index), 'seed-'+str(index))
            assert record['seq'] == index+1
        assert first.chat('历史中文🙂-0', 'seed-0')['seq'] == 1
        second = Member(endpoint, 'rtc_smoke_'+nonce+'b', password)
        assert second.join(room) == session
        page = second.history(limit=60)
        assert page['next_seq'] == 60 and page['through_seq'] == 105 and page['has_more']
        first.chat('查询期间的新消息', 'live')
        remaining = second.history(after=60, through=page['through_seq'])
        assert len(remaining['messages']) == 45 and remaining['next_seq'] == 105 and not remaining['has_more']
        latest = second.history(after=105)
        assert len(latest['messages']) == 1 and latest['next_seq'] == 106
        second.leave()
        assert second.join(room) == session
        assert second.history(after=105)['messages'][0]['seq'] == 106
        assert second.history(session='another-session')['code'] == 'session_mismatch'
        second.send(type='chat_history', room='another-room', session_id=session, request_id='cross-room')
        assert second.receive('chat_history_error')['code'] == 'session_mismatch'
        first.leave()
        second.leave()
        assert second.join(room) != session
        assert second.history()['messages'] == []
        assert second.history(session=session)['code'] == 'session_mismatch'
        print(json.dumps(dict(ok=True, room=room, archived_session=session, records=106,
                              users=[first.user, second.user]), ensure_ascii=False))
    finally:
        first.connection.close()
        if second:
            second.connection.close()


def hold(endpoint, receipt):
    nonce = os.environ['SMARTMEET_CHAT_TEST_NONCE']
    password = os.environ['SMARTMEET_CHAT_TEST_PASSWORD']
    member = Member(endpoint, 'rtc_smoke_'+nonce+'a', password)
    room = 'chat_smoke_'+nonce
    try:
        session = member.join(room)
        for index in range(105):
            member.chat('seed-%03d'%index, 'seed-'+str(index))
        Path(receipt).write_text(json.dumps(dict(room=room, session=session)), encoding='utf-8')
        member.connection.settimeout(30)
        joined = 0
        present = False
        deadline = time.monotonic()+100
        while time.monotonic() < deadline:
            message = json.loads(member.connection.recv())
            if message['type'] != 'members':
                continue
            active = len(message['members']) > 1
            if active and not present:
                joined += 1
                member.chat('live-ui-'+str(joined), 'live-ui-'+str(joined))
            if present and not active and joined >= 2:
                return
            present = active
        raise RuntimeError('UI test did not finish')
    finally:
        member.connection.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint', default='ws://192.168.16.132:9001')
    parser.add_argument('--hold-receipt')
    args = parser.parse_args()
    if args.hold_receipt:
        hold(args.endpoint, args.hold_receipt)
    else:
        run(args.endpoint)
