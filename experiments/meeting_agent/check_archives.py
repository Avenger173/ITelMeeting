import argparse
import asyncio
import json
import secrets
import time
from check_summary import join, send
from websockets.asyncio.client import connect


async def receive(connection,kind):
    for attempt in range(200):
        value=json.loads(await asyncio.wait_for(connection.recv(),190))
        if value['type']==kind:return value
        if value['type'] not in ('members','pong','transcript','meeting_summary_updated','meeting_minutes_updated'):
            raise RuntimeError('Unexpected response '+value['type']+'/'+str(value.get('code','')))
    raise RuntimeError('No response')


async def run(endpoint):
    nonce,password=secrets.token_hex(4),secrets.token_hex(16)
    room='archive_smoke_'+nonce
    host=member=outsider=None
    print(json.dumps(dict(test_room=room)),flush=True)
    try:
        host,session=await join(endpoint,'rtc_smoke_'+nonce+'a',password,room)
        member,same=await join(endpoint,'rtc_smoke_'+nonce+'b',password,room)
        assert session==same
        for index,text in enumerate(('今天讨论三个问题。','6G时代音视频技术的发展方向。','AI快速发展会如何影响音视频开发岗位。','AI与图像处理结合是否有实际价值。','本周已完成本地双端音视频测试。','尚未决定云端弱网测试的时间。','下一步先完善会议记录页面。','负责人和期限仍需确认。')):
            await send(host,type='chat',room=room,msg_id='fact-'+str(index),content=text)
            await receive(host,'chat');await receive(member,'chat')
        started=time.monotonic()
        await send(host,type='ai_request',room=room,session_id=session,request_id='recap',thread_id=secrets.token_hex(16),mode='meeting',message='请简短总结刚刚讨论的主题和已经决定的内容。',history=[])
        answer=await receive(host,'ai_answer')
        assert answer['ok'],answer.get('validation')
        assert answer['validation']['model_rounds']<=2
        recap_seconds=round(time.monotonic()-started,2)
        await send(host,type='assistant_private_save',request_id='private-fixture',room=room,session_id=session,thread_id='a'*32,turn_id='b'*32,question='archive-private-canary-'+nonce,answer='personal-only-fixture',provider='fixture',model='fixture')
        await receive(host,'assistant_private_saved')
        await send(host,type='leave');await send(member,type='leave')
        for attempt in range(30):
            await send(host,type='archive_list',request_id='list-'+str(attempt))
            listing=await receive(host,'archive_list')
            if listing['meetings'] and listing['meetings'][0]['state']=='ended':break
            await asyncio.sleep(.1)
        else:raise AssertionError('Meeting did not archive')
        assert listing['meetings'][0]['session_id']==session
        await send(member,type='archive_detail',request_id='silent-reader',session_id=session,section='chat')
        assert len((await receive(member,'archive_detail'))['data']['messages'])==8
        for connection,expected in ((host,1),(member,0)):
            await send(connection,type='archive_detail',request_id='private-read',session_id=session,section='private')
            assert len((await receive(connection,'archive_detail'))['data']['turns'])==expected
        await send(member,type='join',room=room,stream=room+'_rtc_smoke_'+nonce+'b')
        next_session=(await receive(member,'members'))['session_id']
        assert next_session!=session
        await send(member,type='chat',room=room,msg_id='new-secret',content='UNRELATED_NEW_ROOM_'+nonce)
        await receive(member,'chat')
        outsider=await connect(endpoint,proxy=None,open_timeout=6)
        await send(outsider,type='auth_register',user='rtc_smoke_'+nonce+'c',password=password);await receive(outsider,'auth_registered')
        await send(outsider,type='auth_login',user='rtc_smoke_'+nonce+'c',password=password);await receive(outsider,'auth_ok')
        await send(outsider,type='archive_detail',session_id=session,section='chat',request_id='uninvited')
        assert (await receive(outsider,'archive_error'))['code']=='archive_forbidden'
        query=dict(type='ai_request',archive=True,operation='summary',mode='meeting',room=room,session_id=session,request_id='archive-summary',thread_id=secrets.token_hex(16),message='Generate saved meeting summary',history=[])
        await send(member,**query)
        assert (await receive(member,'ai_error'))['code']=='summary_forbidden'
        started=time.monotonic()
        await send(host,**query)
        shared=(await receive(host,'ai_summary'))['summary']
        summary_seconds=round(time.monotonic()-started,2)
        assert 'UNRELATED_NEW_ROOM_' not in json.dumps(shared)
        assert 'archive-private-canary-' not in json.dumps(shared)
        await send(host,type='meeting_minutes_save',archive=True,request_id='minutes',room=room,session_id=session,update=dict(base_revision=0,summary_id=shared['id'],document=dict(title='归档后整理纪要',progress='完成本地测试',problems='',decisions='先完善会议记录页',tasks='负责人待定',open_questions='云端测试时间待确认')))
        assert (await receive(host,'meeting_minutes_saved'))['record']['minutes']['revision']==1
        await send(member,type='archive_detail',session_id=session,section='documents',request_id='documents')
        docs=(await receive(member,'archive_detail'))['data']
        assert not docs['can_edit'] and docs['record']['minutes']['revision']==1
        print(json.dumps(dict(ok=True,room=room,recap_seconds=recap_seconds,summary_seconds=summary_seconds,recap_model_rounds=answer['validation']['model_rounds'],silent_member=True,post_meeting_generation=True,same_room_new_session_isolated=True,private_history_isolated=True,uninvited_denied=True)),flush=True)
    finally:
        for connection in (host,member,outsider):
            if connection:await connection.close()


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    parser.add_argument('--live-llm',action='store_true')
    arguments=parser.parse_args()
    if not arguments.live_llm:parser.error('--live-llm enables two paid synthetic model requests')
    asyncio.run(run(arguments.endpoint))
