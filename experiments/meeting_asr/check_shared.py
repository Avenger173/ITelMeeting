import argparse
import asyncio
import json
from pathlib import Path
import secrets
import sys
import urllib.error
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
SERVICE = ROOT / 'pythonMeetingService'
sys.path.insert(0,str(SERVICE))

from livekit import rtc
from websockets.asyncio.client import connect
from settings import load_settings
from transcribe_file import read_wave


async def receive(connection, kind):
    for attempt in range(100):
        message = json.loads(await asyncio.wait_for(connection.recv(),10))
        if message['type'] == kind:
            return message
        if message['type'] not in ('members','pong','transcript'):
            raise RuntimeError('Unexpected signaling response: '+message['type'])
    raise RuntimeError('No matching response')


async def send(connection, **message):
    await connection.send(json.dumps(message))


async def join(endpoint, user, password, room):
    connection = await connect(endpoint,open_timeout=6,proxy=None)
    try:
        await send(connection,type='auth_register',user=user,password=password)
        await receive(connection,'auth_registered')
        await send(connection,type='auth_login',user=user,password=password)
        await receive(connection,'auth_ok')
        await send(connection,type='join',room=room,stream=room+'_'+user)
        snapshot = await receive(connection,'members')
        return connection,snapshot['session_id']
    except BaseException:
        await connection.close()
        raise


def media_replay_denied(url, token):
    request = urllib.request.Request(url.replace('ws://','http://').replace('wss://','https://').rstrip('/')+'/rtc/validate',
                                     headers={'Authorization':'Bearer '+token})
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request,timeout=5):
            return False
    except urllib.error.HTTPError as error:
        return error.code == 403


async def run(endpoint, stop_mode='host'):
    nonce,password = secrets.token_hex(4),secrets.token_hex(16)
    room = 'recorder_smoke_'+nonce
    host = guest = child = source = None
    publisher = rtc.Room()
    events = []
    reader = feed = errors_reader = None
    stop_feeding = asyncio.Event()
    worker_errors = set()
    summary = None
    try:
        host,session = await join(endpoint,'rtc_smoke_'+nonce+'a',password,room)
        guest,other_session = await join(endpoint,'rtc_smoke_'+nonce+'b',password,room)
        assert session == other_session
        await send(host,type='recorder_control',action='prepare',request_id='prepare')
        grant = await receive(host,'recorder_grant')
        grant['signal_url'] = endpoint
        child = await asyncio.create_subprocess_exec(sys.executable,'-X','utf8',str(SERVICE / 'recorder.py'),'--asr',
                    stdin=asyncio.subprocess.PIPE,stdout=asyncio.subprocess.PIPE,stderr=asyncio.subprocess.PIPE)
        child.stdin.write((json.dumps(grant)+'\n').encode())
        await child.stdin.drain()
        child.stdin.close()
        ready = asyncio.Event()
        transcript = asyncio.Event()
        async def read_events():
            async for line in child.stdout:
                try:
                    event = json.loads(line)
                except ValueError:
                    continue
                events.append(event)
                if event['type'] == 'recorder_receiving':
                    ready.set()
                if event['type'] == 'transcript_segment' and event['text'].strip():
                    transcript.set()
        reader = asyncio.create_task(read_events())
        async def read_errors():
            async for line in child.stderr:
                if b' ERROR ' in line or b'ERROR:' in line or b'[ERROR]' in line:
                    worker_errors.add('native_error')
                if b'codec collision' in line or b'Bundled payload type collision' in line:
                    worker_errors.add('sdp_codec_collision')
                if b'Failed to send callback' in line:
                    worker_errors.add('ffi_callback')
        errors_reader = asyncio.create_task(read_errors())
        await asyncio.wait_for(ready.wait(),25)
        await send(guest,type='rtc_token',room=room,stream=room+'_rtc_smoke_'+nonce+'b',request_id='publish')
        credential = await receive(guest,'rtc_token')
        await publisher.connect(credential['url'],credential['token'],rtc.RoomOptions(auto_subscribe=False,single_peer_connection=False))
        source = rtc.AudioSource(16000,1,queue_size_ms=100)
        track = rtc.LocalAudioTrack.create_audio_track('synthetic-speech',source)
        await publisher.local_participant.publish_track(track)
        await send(host,type='leave')
        await send(host,type='ping')
        await receive(host,'pong')
        await host.close()
        host = None
        await asyncio.sleep(0.5)
        pcm,rate,channels = read_wave(load_settings().model_dir / 'test_wavs' / 'zh.wav',30)
        assert rate == 16000 and channels == 1
        async def publish_audio():
            for count in range(3):
                for offset in range(0,len(pcm),640):
                    if stop_feeding.is_set():
                        break
                    frame = pcm[offset:offset+640]
                    await source.capture_frame(rtc.AudioFrame(frame,16000,1,len(frame)//2))
            await source.wait_for_playout()
        feed = asyncio.create_task(publish_audio())
        await asyncio.wait_for(transcript.wait(),30)
        assert child.returncode is None, 'Recorder exited with its creator'
        records = [event for event in events if event['type']=='transcript_segment' and event['text'].strip()]
        assert all(record['stream']==room+'_rtc_smoke_'+nonce+'b' and record['session_id']==session for record in records)
        stop_feeding.set()
        await asyncio.wait_for(asyncio.shield(feed),3)
        if stop_mode == 'host':
            await send(guest,type='recorder_control',action='stop',request_id='stop')
            await receive(guest,'recorder_result')
        elif stop_mode == 'empty':
            await publisher.disconnect()
            await send(guest,type='leave')
            await send(guest,type='ping')
            await receive(guest,'pong')
        else:
            child.terminate()
            await child.wait()
            for attempt in range(20):
                state = await receive(guest,'members')
                if state['recorder_state']=='off':
                    break
            else:
                raise AssertionError('Lost worker retained recorder authorization')
        await asyncio.wait_for(child.wait(),15)
        if stop_mode != 'worker-loss':
            assert child.returncode == 0
        async with connect(endpoint,open_timeout=5,proxy=None) as replay:
            await send(replay,type='recorder_attach',token=grant['token'])
            assert (await receive(replay,'recorder_error'))['code']=='attach_denied'
        assert await asyncio.to_thread(media_replay_denied,grant['url'],grant['token']), 'Stopped media credential was admitted'
        await errors_reader
        assert not worker_errors, 'Recorder SDK failures: '+','.join(sorted(worker_errors))
        summary = dict(ok=True,room=room,creator_departure_survived=True,transcripts=len(records),
                       stop_mode=stop_mode,stop_and_replay_denial=True,media_replay_http_status=403,
                       temporary_users=['rtc_smoke_'+nonce+'a','rtc_smoke_'+nonce+'b'])
    finally:
        if feed:
            stop_feeding.set()
            try:
                await asyncio.wait_for(asyncio.shield(feed),3)
            except asyncio.TimeoutError:
                feed.cancel()
                await asyncio.gather(feed,return_exceptions=True)
        if source:
            await source.aclose()
        await publisher.disconnect()
        for connection in (host,guest):
            if connection:
                await connection.close()
        if child and child.returncode is None:
            try:
                await asyncio.wait_for(child.wait(),10)
            except asyncio.TimeoutError:
                child.terminate()
                await child.wait()
        if reader:
            reader.cancel()
            await asyncio.gather(reader,return_exceptions=True)
        if errors_reader:
            errors_reader.cancel()
            await asyncio.gather(errors_reader,return_exceptions=True)
    print(json.dumps(summary))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    parser.add_argument('--stop-mode',choices=('host','empty','worker-loss'),default='host')
    arguments = parser.parse_args()
    asyncio.run(run(arguments.endpoint,arguments.stop_mode))
