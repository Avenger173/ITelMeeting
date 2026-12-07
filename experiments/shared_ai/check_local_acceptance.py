import argparse
import asyncio
import json
import secrets
from websockets.asyncio.client import connect


async def send(peer, **message):
    await peer.send(json.dumps(message))


async def receive(peer, kind):
    for attempt in range(100):
        message = json.loads(await asyncio.wait_for(peer.recv(), 8))
        if message['type'] == kind:
            return message
        if message['type'] not in ('members', 'pong', 'chat', 'transcript'):
            raise AssertionError('Unexpected protocol response: '+message['type'])
    raise AssertionError('No matching response')


async def run(endpoint):
    nonce, password = secrets.token_hex(4), secrets.token_hex(16)
    users = ['rtc_smoke_'+nonce+suffix for suffix in ('a','b','c')]
    room, other_room = 'd6_smoke_'+nonce+'_one', 'd6_smoke_'+nonce+'_two'
    peers = []
    print(json.dumps(dict(test_nonce=nonce, rooms=[room,other_room])), flush=True)
    async def login(user, register=True):
        peer = await connect(endpoint,proxy=None,open_timeout=6)
        peers.append(peer)
        if register:
            await send(peer,type='auth_register',user=user,password=password)
            await receive(peer,'auth_registered')
        await send(peer,type='auth_login',user=user,password=password)
        await receive(peer,'auth_ok')
        return peer
    async def join(peer,user,target,mode):
        await send(peer,type='join',room=target,stream=target+'_'+user,mode=mode)
        return (await receive(peer,'members'))['session_id']
    try:
        host = await login(users[0])
        first = await join(host,users[0],room,'create')
        await send(host,type='chat',room=room,msg_id='public-fixture',content='public-before-late-join-'+nonce)
        await receive(host,'chat')
        guest = await login(users[1])
        assert await join(guest,users[1],room,'join') == first
        outsider = await login(users[2])
        other = await join(outsider,users[2],other_room,'create')
        assert other != first
        await send(outsider,type='chat',room=other_room,msg_id='other-fixture',content='other-room-only-'+nonce)
        await receive(outsider,'chat')
        await send(guest,type='chat_history',room=room,session_id=first,request_id='late-history',after_seq=0)
        records = (await receive(guest,'chat_history'))['messages']
        assert len(records)==1 and records[0]['content']=='public-before-late-join-'+nonce
        await send(outsider,type='chat_history',room=room,session_id=first,request_id='wrong-room',after_seq=0)
        assert (await receive(outsider,'chat_history_error'))['code']=='session_mismatch'
        thread, turn = secrets.token_hex(16), secrets.token_hex(16)
        await send(host,type='assistant_private_save',request_id='private-fixture',room=room,session_id=first,
                   thread_id=thread,turn_id=turn,question='synthetic-private-question',answer='fixture-only-not-a-model-answer',provider='fixture',model='fixture')
        await receive(host,'assistant_private_saved')
        await send(guest,type='assistant_private_history',request_id='not-owner',room=room,session_id=first)
        assert not (await receive(guest,'assistant_private_history'))['turns']
        for peer in (host,guest,outsider):
            await send(peer,type='leave')
            await send(peer,type='ping')
            await receive(peer,'pong')
        for peer,expected in ((host,1),(guest,0)):
            await send(peer,type='archive_detail',session_id=first,section='private',request_id='private-archive')
            assert len((await receive(peer,'archive_detail'))['data']['turns'])==expected
        await send(outsider,type='archive_detail',session_id=first,section='chat',request_id='uninvited')
        assert (await receive(outsider,'archive_error'))['code']=='archive_forbidden'
        await host.close()
        peers.remove(host)
        host = await login(users[0],register=False)
        await send(host,type='archive_list',request_id='after-login')
        archived = (await receive(host,'archive_list'))['meetings']
        assert any(record['session_id']==first and record['state']=='ended' for record in archived)
        await send(host,type='archive_detail',session_id=first,section='private',request_id='restored-private')
        assert len((await receive(host,'archive_detail'))['data']['turns'])==1
        current = await join(host,users[0],room,'create')
        assert current != first
        await send(host,type='chat_history',room=room,session_id=current,request_id='new-history',after_seq=0)
        assert not (await receive(host,'chat_history'))['messages']
        await send(host,type='assistant_private_history',room=room,session_id=current,request_id='new-private')
        assert not (await receive(host,'assistant_private_history'))['turns']
        await send(guest,type='archive_detail',session_id=first,section='chat',request_id='old-archive')
        assert len((await receive(guest,'archive_detail'))['data']['messages'])==1
        await send(host,type='leave')
        await send(host,type='ping')
        await receive(host,'pong')
        print(json.dumps(dict(ok=True,nonce=nonce,late_join_history=True,two_rooms_isolated=True,
                              private_history_isolated=True,relogin_archive_readable=True,
                              reused_room_new_session_empty=True,old_archive_readable=True,model_calls=0)),flush=True)
    finally:
        for peer in peers:
            await peer.close()


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    asyncio.run(run(parser.parse_args().endpoint))
