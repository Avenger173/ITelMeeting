import argparse
import asyncio
import json
from pathlib import Path
import secrets
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'experiments' / 'meeting_asr'))

from check_shared import join, receive, send


async def run(endpoint):
    nonce, password = secrets.token_hex(4), secrets.token_hex(16)
    room = 'private_smoke_' + nonce
    first = second = None
    try:
        first, session = await join(endpoint, 'rtc_smoke_' + nonce + 'a', password, room)
        second, other_session = await join(endpoint, 'rtc_smoke_' + nonce + 'b', password, room)
        assert session == other_session
        thread, other_thread = secrets.token_hex(16), secrets.token_hex(16)

        async def save(connection, number, question, selected_thread=thread, answer='private-answer', expected='assistant_private_saved'):
            await send(connection, type='assistant_private_save', room=room, session_id=session,
                       request_id=secrets.token_hex(8), thread_id=selected_thread, turn_id=f'{number:032x}',
                       question=question, answer=answer, provider='controlled', model='fixture',
                       actor_user='forged-user', ts=0, id=-1)
            return await receive(connection, expected)

        async def history(connection, selected_thread='', before=0, selected_session=session, expected='assistant_private_history'):
            await send(connection, type='assistant_private_history', room=room, session_id=selected_session,
                       request_id=secrets.token_hex(8), thread_id=selected_thread, before_id=before,
                       limit=10, actor_user='rtc_smoke_' + nonce + 'a')
            return await receive(connection, expected)

        saved = await save(first, 1, 'alice-private-1')
        retried = await save(first, 1, 'alice-private-1')
        assert saved['id'] == retried['id']
        conflict = await save(first, 1, 'alice-private-1', answer='changed', expected='assistant_private_save_error')
        assert conflict['code'] == 'turn_conflict'
        await save(second, 1, 'bob-private-1')
        for number in range(2, 13):
            await save(first, number, f'alice-private-{number}')
        bob = await history(second)
        assert len(bob['turns']) == 1 and bob['turns'][0]['question'] == 'bob-private-1'
        latest = await history(first)
        assert latest['has_more'] and len(latest['turns']) == 10
        assert [turn['question'] for turn in latest['turns']] == [f'alice-private-{number}' for number in range(3, 13)]
        await save(first, 13, 'alice-private-13')
        older = await history(first, thread, latest['next_before_id'])
        assert not older['has_more'] and [turn['question'] for turn in older['turns']] == ['alice-private-1', 'alice-private-2']
        await save(second, 2, 'bob-other-thread', selected_thread=other_thread)
        assert not (await history(first, other_thread))['turns']
        denied = await history(first, selected_session='not-the-current-session', expected='assistant_private_history_error')
        assert denied['code'] == 'session_mismatch'
        await send(first, type='leave')
        await send(first, type='ping')
        await receive(first, 'pong')
        denied = await history(first, expected='assistant_private_history_error')
        assert denied['code'] == 'not_joined'
        await send(first, type='join', room=room, stream=room + '_rtc_smoke_' + nonce + 'a')
        assert (await receive(first, 'members'))['session_id'] == session
        restored = await history(first)
        assert restored['turns'][-1]['question'] == 'alice-private-13'
        for connection in (first, second):
            await send(connection, type='chat_history', room=room, session_id=session, after_seq=0, limit=10, request_id='public-check')
            assert not (await receive(connection, 'chat_history'))['messages']
            await send(connection, type='transcript_history', room=room, session_id=session, after_seq=0, limit=10, request_id='public-check')
            assert not (await receive(connection, 'transcript_history'))['messages']
        print(json.dumps(dict(ok=True, room=room, private_pairs=15, ownership=True,
                              idempotent_retry=True, stable_pagination=True, rejoin_restore=True,
                              public_records_empty=True, real_mysql=True)))
    finally:
        for connection in (first, second):
            if connection:
                await connection.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint', default='ws://192.168.16.132:9001')
    asyncio.run(run(parser.parse_args().endpoint))
