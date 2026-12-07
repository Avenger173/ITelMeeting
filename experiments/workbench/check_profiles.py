import argparse
import asyncio
import base64
import json
import secrets
import struct
import zlib
from websockets.asyncio.client import connect


async def send(peer, **value):
    await peer.send(json.dumps(value))


async def receive(peer, kind):
    for attempt in range(100):
        message = json.loads(await asyncio.wait_for(peer.recv(), 8))
        if message['type'] == kind:
            return message
    raise AssertionError('Expected response not received')


def synthetic_photo():
    def chunk(kind, content):
        return struct.pack('>I', len(content))+kind+content+struct.pack('>I', zlib.crc32(kind+content))
    scanlines = (b'\0'+bytes([20, 150, 220])*96)*96
    return 'png:'+base64.b64encode(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR', struct.pack('>IIBBBBB',96,96,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(scanlines))+chunk(b'IEND',b'')).decode()


async def run(endpoint):
    users = ['workspace_smoke_'+secrets.token_hex(4) for index in range(2)]
    password, room = secrets.token_hex(16), str(100000+secrets.randbelow(899999))
    print(json.dumps(dict(users=users, room=room)), flush=True)
    peers = []
    try:
        for user in users:
            peer = await connect(endpoint, proxy=None)
            peers.append(peer)
            await send(peer, type='auth_register', user=user, password=password)
            await receive(peer,'auth_registered')
            await send(peer, type='auth_login', user=user, password=password)
            await receive(peer,'auth_ok')
        owner, member = peers
        await send(owner,type='profile_set',request_id='preset',avatar='preset:1')
        assert (await receive(owner,'profile_saved'))['profile']['user']==users[0]
        await send(member,type='profile_get',users=[users[0]])
        assert not (await receive(member,'profiles'))['profiles']
        for index,peer in enumerate(peers):
            await send(peer,type='join',mode='create' if index==0 else 'join',room=room,stream=room+'_'+users[index])
            await receive(peer,'members')
        await send(member,type='profile_get',users=[users[0]])
        assert (await receive(member,'profiles'))['profiles'][0]['avatar']=='preset:1'
        await asyncio.sleep(1.1)
        await send(owner,type='profile_set',request_id='photo',avatar=synthetic_photo())
        saved=(await receive(owner,'profile_saved'))['profile']['avatar']
        assert saved.startswith('png:')
        assert (await receive(member,'profiles'))['profiles'][0]['avatar']==saved
        await send(owner,type='profile_set',request_id='unsafe',avatar='https://invalid.test/avatar')
        assert (await receive(owner,'profile_error'))['code']=='invalid_avatar'
        for peer in peers:
            await peer.close()
        peers.clear()
        async with connect(endpoint,proxy=None) as restored:
            await send(restored,type='auth_login',user=users[0],password=password)
            await receive(restored,'auth_ok')
            await send(restored,type='profile_get',users=[users[0]])
            assert (await receive(restored,'profiles'))['profiles'][0]['avatar']==saved
        print(json.dumps(dict(ok=True,preset=True,custom_photo=True,cross_client_broadcast=True,unrelated_reader_denied=True,login_restore=True,no_model_calls=True)),flush=True)
    finally:
        for peer in peers:
            await peer.close()


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    asyncio.run(run(parser.parse_args().endpoint))
