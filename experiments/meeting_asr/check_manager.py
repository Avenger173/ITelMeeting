import argparse
import asyncio
import json
from pathlib import Path
import subprocess
import socket
import sys
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
SERVICE = ROOT / 'pythonMeetingService'
sys.path.insert(0,str(SERVICE))

from livekit import rtc
from check_shared import join,receive,send,media_replay_denied
from settings import load_settings
from transcribe_file import read_wave
import secrets


def api(base, path, payload=None):
    request = urllib.request.Request(base+path,data=None if payload is None else json.dumps(payload).encode(),
                                     headers={'Content-Type':'application/json'})
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request,timeout=3) as response:
        return json.load(response)


async def run(endpoint, mode):
    base = 'http://127.0.0.1:18082'
    with socket.socket() as probe:
        probe.bind(('127.0.0.1',18082))
    server = await asyncio.create_subprocess_exec(sys.executable,'-X','utf8','-m','uvicorn','main:app','--host','127.0.0.1','--port','18082','--no-access-log',
        cwd=SERVICE,stdout=asyncio.subprocess.DEVNULL,stderr=asyncio.subprocess.DEVNULL,
        creationflags=subprocess.CREATE_NO_WINDOW if sys.platform=='win32' else 0)
    host = guest = source = None
    publisher = rtc.Room()
    feeding = None
    stop = asyncio.Event()
    summary = None
    nonce = secrets.token_hex(4)
    try:
        for attempt in range(60):
            try:
                await asyncio.to_thread(api,base,'/healthz')
                break
            except Exception:
                if server.returncode is not None:
                    raise RuntimeError('Test service could not start')
                await asyncio.sleep(0.1)
        else:
            raise RuntimeError('Test service health timed out')
        room,password = 'manager_smoke_'+nonce,secrets.token_hex(16)
        host,session = await join(endpoint,'rtc_smoke_'+nonce+'a',password,room)
        guest,_ = await join(endpoint,'rtc_smoke_'+nonce+'b',password,room)
        await send(host,type='recorder_control',action='prepare',request_id='manager')
        grant = await receive(host,'recorder_grant')
        payload = {key:grant[key] for key in ('run_id','session_id','room','url','token')}
        payload['signal_url'] = endpoint
        accepted = await asyncio.to_thread(api,base,'/recorders',payload)
        assert accepted['state']=='starting' and 'token' not in accepted
        path = '/recorders/'+grant['run_id']
        for attempt in range(100):
            state = await asyncio.to_thread(api,base,path)
            if state['state']=='running':
                break
            assert state['state']!='failed', 'Managed recorder failed to start'
            await asyncio.sleep(0.15)
        else:
            raise RuntimeError('Managed recorder did not report running')
        await send(guest,type='rtc_token',request_id='media')
        credential = await receive(guest,'rtc_token')
        await publisher.connect(credential['url'],credential['token'],rtc.RoomOptions(auto_subscribe=False,single_peer_connection=False))
        source = rtc.AudioSource(16000,1,queue_size_ms=100)
        track = rtc.LocalAudioTrack.create_audio_track('manager-speech',source)
        await publisher.local_participant.publish_track(track)
        await send(host,type='leave')
        await send(host,type='ping')
        await receive(host,'pong')
        await host.close()
        host = None
        pcm,rate,channels = read_wave(load_settings().model_dir/'test_wavs'/'zh.wav',30)
        async def feed():
            for count in range(3):
                for offset in range(0,len(pcm),640):
                    if stop.is_set():
                        return
                    frame = pcm[offset:offset+640]
                    await source.capture_frame(rtc.AudioFrame(frame,rate,channels,len(frame)//2))
            await source.wait_for_playout()
        feeding = asyncio.create_task(feed())
        for attempt in range(150):
            state = await asyncio.to_thread(api,base,path)
            assert state['state']=='running', 'Recorder stopped: '+state['error']
            if state['segments']:
                break
            await asyncio.sleep(0.1)
        else:
            raise RuntimeError('Managed ASR did not produce segments')
        stop.set()
        await asyncio.wait_for(feeding,3)
        if mode=='parent-loss':
            server.terminate()
            await server.wait()
        else:
            await send(guest,type='recorder_control',action='stop',request_id='stop')
            await receive(guest,'recorder_result')
            for attempt in range(100):
                state = await asyncio.to_thread(api,base,path)
                if state['state']=='stopped':
                    break
                assert state['state']!='failed', 'Recorder failed while stopping'
                await asyncio.sleep(0.1)
            else:
                raise RuntimeError('Managed worker was not reaped')
        for attempt in range(100):
            if await asyncio.to_thread(media_replay_denied,grant['url'],grant['token']):
                break
            await asyncio.sleep(0.1)
        else:
            raise RuntimeError('Managed worker retained media admission')
        summary = dict(ok=True,mode=mode,managed_asr=True,creator_departure_survived=True,revoked=True,room=room)
    finally:
        stop.set()
        if feeding:
            await asyncio.gather(feeding,return_exceptions=True)
        if source:
            await source.aclose()
        await publisher.disconnect()
        for connection in (host,guest):
            if connection:
                await connection.close()
        if server.returncode is None:
            server.terminate()
            await server.wait()
    print(json.dumps(summary))


if __name__=='__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    parser.add_argument('--mode',choices=('host-stop','parent-loss'),default='host-stop')
    arguments = parser.parse_args()
    asyncio.run(run(arguments.endpoint,arguments.mode))
