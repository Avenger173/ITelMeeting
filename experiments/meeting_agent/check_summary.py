import argparse
import asyncio
import json
from pathlib import Path
import secrets
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'experiments/meeting_asr'))
from check_shared import join, send


async def receive(connection, kind, timeout=30):
    deadline = time.monotonic()+timeout
    while True:
        value = json.loads(await asyncio.wait_for(connection.recv(),max(0.1,deadline-time.monotonic())))
        if value['type'] == kind:
            return value
        if value['type'] not in ('members','pong','transcript','meeting_summary_updated'):
            raise RuntimeError('Unexpected response: '+value['type']+'/'+str(value.get('code','')))


async def run(endpoint):
    nonce, password = secrets.token_hex(4), secrets.token_hex(16)
    room = 'summary_smoke_'+nonce
    first = second = late = None
    print(json.dumps(dict(test_room=room)),flush=True)
    try:
        first, session = await join(endpoint,'rtc_smoke_'+nonce+'a',password,room)
        second, other = await join(endpoint,'rtc_smoke_'+nonce+'b',password,room)
        assert session == other
        for index, content in enumerate(('当前 WebRTC 双端已完成本地音视频和共享的基础测试。','本次决定下一步先完成阶段摘要，弱网专项延后。','负责人和完成日期尚未确定，云端部署方案仍需讨论。')):
            await send(first,type='chat',room=room,msg_id='fact-'+str(index),content=content)
            await receive(first,'chat')
            await receive(second,'chat')
        private = 'private_summary_canary_'+nonce
        await send(first,type='assistant_private_save',request_id='private-fixture',room=room,session_id=session,
                   thread_id=secrets.token_hex(16),turn_id=secrets.token_hex(16),question=private,answer='private fixture',provider='fixture',model='fixture')
        await receive(first,'assistant_private_saved')
        query = dict(type='ai_request',request_id='shared-summary-'+nonce,room=room,session_id=session,thread_id=secrets.token_hex(16),
                     mode='meeting',operation='summary',message='generate stage summary',history=[])
        await send(second,**query)
        assert (await receive(second,'ai_error'))['code'] == 'summary_forbidden'
        await send(first,**query)
        generated = await receive(first,'ai_summary',190)
        saved = generated['summary']
        assert saved['actor_user'] == 'rtc_smoke_'+nonce+'a' and saved['id'] > 0
        assert saved['summary']['topics'] and saved['summary']['decisions']
        assert saved['summary']['open_questions']
        assert saved['sources'] and all(source['id'] in ('C1','C2','C3') for source in saved['sources'])
        assert private not in json.dumps(saved)
        assert any(item['source'] == 'chat' and item['read_records'] == 3 and item['text_complete'] for item in saved['coverage'])
        event = await receive(second,'meeting_summary_updated')
        assert event['id'] == saved['id']
        await asyncio.sleep(0.1)
        await send(first,**query)
        cached = await receive(first,'ai_summary')
        assert cached['cached'] and cached['summary']['id'] == saved['id']
        late, latest = await join(endpoint,'rtc_smoke_'+nonce+'c',password,room)
        assert latest == session
        await send(late,type='meeting_summary_history',request_id='late-reader',room=room,session_id=session)
        history = await receive(late,'meeting_summary_history')
        assert len(history['summaries']) == 1 and history['summaries'][0]['id'] == saved['id']
        assert private not in json.dumps(history)
        await send(late,type='assistant_private_history',request_id='private-check',room=room,session_id=session,limit=10)
        assert not (await receive(late,'assistant_private_history'))['turns']
        await send(late,type='meeting_summary_history',request_id='wrong-session',room=room,session_id='old-session')
        assert (await receive(late,'meeting_summary_error'))['code'] == 'session_mismatch'
        print(json.dumps(dict(ok=True,room=room,real_model=True,shared_persisted=True,late_reader=True,
                              private_history_excluded=True,member_read_only=True,cached_retry=True,source_ids_verified=True)),flush=True)
    finally:
        for connection in (first,second,late):
            if connection:
                await connection.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    parser.add_argument('--live-llm',action='store_true',help='Explicitly enable one paid synthetic summary generation')
    arguments = parser.parse_args()
    if not arguments.live_llm:
        parser.error('--live-llm explicitly enables provider billing')
    asyncio.run(run(arguments.endpoint))
