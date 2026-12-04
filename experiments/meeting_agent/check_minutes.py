import argparse
import asyncio
import json
import secrets

from check_summary import receive, join, send


async def run(endpoint):
    nonce, password = secrets.token_hex(4), secrets.token_hex(16)
    room = 'minutes_smoke_'+nonce
    host = member = late = None
    print(json.dumps(dict(test_room=room)),flush=True)
    try:
        host, session = await join(endpoint,'rtc_smoke_'+nonce+'a',password,room)
        member, other = await join(endpoint,'rtc_smoke_'+nonce+'b',password,room)
        assert session == other
        for index, text in enumerate(('本周完成双端 WebRTC 基础联调。','下一步决定先完成共享纪要，再进行云端弱网测试；具体负责人和日期尚未确定。')):
            await send(host,type='chat',room=room,msg_id='fixture-'+str(index),content=text)
            await receive(host,'chat')
            await receive(member,'chat')
        await send(host,type='ai_request',request_id='source-summary',room=room,session_id=session,
                   thread_id=secrets.token_hex(16),mode='meeting',operation='summary',message='stage summary',history=[])
        summary = (await receive(host,'ai_summary',190))['summary']
        await receive(member,'meeting_summary_updated')
        body = dict(title='合成组会纪要',progress='已完成双端基础联调 [C1]',problems='弱网仍待专项验证',
                    decisions='先完成共享纪要 [C2]',tasks='负责人和日期待人工确认',open_questions='云端测试窗口待确定')
        request = dict(type='meeting_minutes_save',room=room,session_id=session,request_id='manual-save-1',
                       update=dict(base_revision=0,summary_id=summary['id'],document=body))
        await send(member,**request)
        assert (await read(member,'meeting_minutes_error'))['code'] == 'minutes_forbidden'
        await send(host,**request)
        first = (await read(host,'meeting_minutes_saved'))['record']
        assert first['minutes']['revision'] == 1 and first['minutes']['document'] == body
        assert first['minutes']['actor_user'] == 'rtc_smoke_'+nonce+'a'
        assert first['source']['id'] == summary['id'] and first['source']['sources'] == summary['sources']
        await read(member,'meeting_minutes_updated')
        await send(host,**request)
        assert (await read(host,'meeting_minutes_saved'))['cached']
        changed = json.loads(json.dumps(request))
        changed['update']['document']['tasks'] = 'cannot rewrite the same request'
        await send(host,**changed)
        assert (await read(host,'meeting_minutes_error'))['code'] == 'minutes_request_conflict'
        stale = dict(request,request_id='stale-save')
        await send(host,**stale)
        assert (await read(host,'meeting_minutes_error'))['code'] == 'minutes_conflict'
        request['request_id'] = 'manual-save-2'
        request['update']['base_revision'] = 1
        request['update']['document']['tasks'] = '人工核对后，负责人及日期仍待确认'
        await send(host,**request)
        assert (await read(host,'meeting_minutes_saved'))['record']['minutes']['revision'] == 2
        late, latest = await join(endpoint,'rtc_smoke_'+nonce+'c',password,room)
        assert latest == session
        await send(late,type='meeting_minutes_read',room=room,session_id=session,request_id='late-read')
        result = (await read(late,'meeting_minutes'))['record']
        assert result['minutes']['revision'] == 2 and result['minutes']['document'] == request['update']['document']
        await send(late,type='meeting_minutes_read',room=room,session_id='wrong-session',request_id='wrong-read')
        assert (await read(late,'meeting_minutes_error'))['code'] == 'session_mismatch'
        await send(late,type='assistant_private_history',room=room,session_id=session,request_id='private-check',limit=10)
        assert not (await read(late,'assistant_private_history'))['turns']
        print(json.dumps(dict(ok=True,room=room,real_model_source=True,manual_revisions=2,cached_retry=True,
                              conflict_protected=True,late_reader=True,member_read_only=True,private_history_unchanged=True)),flush=True)
    finally:
        for connection in (host,member,late):
            if connection:
                await connection.close()


async def read(connection, kind):
    for attempt in range(100):
        value = json.loads(await asyncio.wait_for(connection.recv(),15))
        if value['type'] == kind:
            return value
        if value['type'] not in ('members','pong','transcript','meeting_summary_updated','meeting_minutes_updated'):
            raise RuntimeError('Unexpected response: '+value['type']+'/'+str(value.get('code','')))
    raise RuntimeError('No minutes response')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    parser.add_argument('--live-llm',action='store_true',help='Enable one paid source-summary generation; minutes operations do not call a model')
    arguments = parser.parse_args()
    if not arguments.live_llm:
        parser.error('--live-llm explicitly enables provider billing')
    asyncio.run(run(arguments.endpoint))
