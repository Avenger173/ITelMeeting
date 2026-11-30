import asyncio
import json
import secrets
import time

from check_shared import connect,join,send


async def read(connection, kind):
    for attempt in range(500):
        message = json.loads(await asyncio.wait_for(connection.recv(),10))
        if message['type'] == kind:
            return message
        if message['type'] not in ('members','recorder_members','transcript','pong'):
            raise RuntimeError('Unexpected response type: '+message['type'])
    raise RuntimeError('Response limit exceeded')


async def history(connection, room, session, after=0, through=None, limit=100):
    request = dict(type='transcript_history',room=room,session_id=session,after_seq=after,limit=limit,request_id=secrets.token_hex(8))
    if through is not None:
        request['through_seq'] = through
    await send(connection,**request)
    return await read(connection,'transcript_history')


async def run():
    nonce,password = secrets.token_hex(4),secrets.token_hex(16)
    room,user = 'transcript_smoke_'+nonce,'rtc_smoke_'+nonce+'a'
    host = guest = worker = None
    try:
        host,session = await join('ws://192.168.16.132:9001',user,password,room)
        guest,_ = await join('ws://192.168.16.132:9001','rtc_smoke_'+nonce+'b',password,room)
        await send(host,type='recorder_control',action='prepare',request_id='prepare')
        grant = await read(host,'recorder_grant')
        worker = await connect('ws://192.168.16.132:9001',proxy=None)
        await send(worker,type='recorder_attach',token=grant['token'])
        ready = await read(worker,'recorder_ready')
        source = next(member for member in ready['members'] if member['user']==user)
        await send(worker,type='recorder_status',run_id=grant['run_id'],state='receiving')
        request = dict(type='recorder_record',run_id=grant['run_id'],stream=source['stream'],generation=source['generation'],
                       track_id='protocol-test-track',start_ms=int(time.time()*1000),duration_ms=5000,kind='speech',reason='',user='forged-user')
        await send(host,**dict(request,msg_id=f'{1:032x}',text='not an authorized worker'))
        assert (await read(host,'recorder_record_ack'))['code']=='recorder_not_active'
        for index in range(1,106):
            await send(worker,**dict(request,msg_id=f'{index:032x}',text=f'archive-smoke-{index} 中文🙂'))
            ack = await read(worker,'recorder_record_ack')
            assert ack['code']=='' and ack['seq']==index, 'Commit failed'
            if index==3:
                first = await history(guest,room,session,limit=2)
                assert first['through_seq']==3 and first['next_seq']==2 and first['has_more']
        frozen = await history(guest,room,session,after=2,through=3,limit=2)
        assert frozen['next_seq']==3 and not frozen['has_more'] and len(frozen['messages'])==1
        gap = dict(request,msg_id=f'{106:032x}',kind='gap',reason='asr_queue_full',text='must never become invented speech')
        await send(worker,**gap)
        assert (await read(worker,'recorder_record_ack'))['seq']==106
        await send(worker,**gap)
        assert (await read(worker,'recorder_record_ack'))['seq']==106
        await send(worker,**dict(request,msg_id=f'{105:032x}',text='conflicting content'))
        assert (await read(worker,'recorder_record_ack'))['code']=='message_conflict'
        await send(worker,**dict(request,msg_id=f'{107:032x}',generation='invalid',text='must reject'))
        assert (await read(worker,'recorder_record_ack'))['code']=='source_not_authorized'
        records = []
        after,through = 0,None
        while True:
            page = await history(guest,room,session,after,through)
            records.extend(page['messages'])
            after,through = page['next_seq'],page['through_seq']
            if not page['has_more']:
                break
        assert [record['seq'] for record in records]==list(range(1,107))
        assert all(record['user']==user and record['stream']==source['stream'] for record in records)
        assert records[-1]['kind']=='gap' and 'must never' not in records[-1]['content']
        await send(host,type='leave')
        await send(host,type='ping')
        await read(host,'pong')
        await send(host,type='join',room=room,stream=source['stream'])
        assert (await read(host,'members'))['session_id']==session
        restored = await history(host,room,session)
        assert restored['through_seq']==106 and len(restored['messages'])==100
        await send(host,type='transcript_history',room='other',session_id=session,after_seq=0,request_id='wrong-room')
        assert (await read(host,'transcript_history_error'))['code']=='session_mismatch'
        await send(guest,type='recorder_control',action='stop',request_id='stop')
        assert (await read(guest,'recorder_result'))['state']=='off'
        print(json.dumps(dict(ok=True,room=room,session_id=session,records=106,identity_verified=True,
                              snapshot_pagination=True,idempotent=True,rejoin_history=True)))
    finally:
        for connection in (worker,host,guest):
            if connection:
                await connection.close()


if __name__=='__main__':
    asyncio.run(run())
