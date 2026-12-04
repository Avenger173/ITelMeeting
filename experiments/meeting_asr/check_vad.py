import argparse
import asyncio
import json
import re
from pathlib import Path
import secrets
import sys
import time

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'experiments'/'shared_ai'))
from check_server import receive
from check_shared import join, send, read_wave, rtc


async def run(endpoint):
    nonce, password = secrets.token_hex(4), secrets.token_hex(16)
    room = 'shared_smoke_'+nonce
    host = guest = source = None
    publisher = rtc.Room()
    print(json.dumps(dict(test_room=room)),flush=True)
    try:
        host, session = await join(endpoint,'rtc_smoke_'+nonce+'a',password,room)
        guest, other = await join(endpoint,'rtc_smoke_'+nonce+'b',password,room)
        assert session == other
        await send(host,type='chat',room=room,msg_id='fact',content='合成 VAD 音轨验证，不是真人录音。')
        await receive(host,'chat')
        await receive(guest,'chat')
        await send(host,type='recorder_control',action='prepare',request_id='vad-start')
        managed = await receive(host,'recorder_result')
        assert managed.get('managed') and 'token' not in managed
        deadline = time.monotonic()+30
        while True:
            snapshot = await receive(guest,'members',max(0.1,deadline-time.monotonic()))
            if snapshot.get('recorder_state') == 'receiving':
                break
        await send(guest,type='rtc_token',room=room,stream=room+'_rtc_smoke_'+nonce+'b',request_id='vad-media')
        credential = await receive(guest,'rtc_token')
        await publisher.connect(credential['url'],credential['token'],rtc.RoomOptions(auto_subscribe=False,single_peer_connection=False))
        source = rtc.AudioSource(16000,1,queue_size_ms=100)
        track = rtc.LocalAudioTrack.create_audio_track('synthetic-vad',source)
        await publisher.local_participant.publish_track(track)
        async def publish(raw):
            for offset in range(0,len(raw),640):
                frame = raw[offset:offset+640]
                await source.capture_frame(rtc.AudioFrame(frame,16000,1,len(frame)//2))
            await source.wait_for_playout()
        async def history(identity):
            await send(guest,type='transcript_history',room=room,session_id=session,request_id=identity,after_seq=0,limit=100)
            return await receive(guest,'transcript_history')
        noise = np.random.default_rng(42).normal(0,60,16000*8).astype('<i2').tobytes()
        await publish(noise)
        await asyncio.sleep(1)
        quiet = await history('quiet')
        assert not [item for item in quiet['messages'] if item['kind'] == 'speech']
        await send(host,type='leave')
        await send(host,type='ping')
        await receive(host,'pong')
        for language in ('zh','en'):
            pcm, rate, channels = read_wave(ROOT/'pythonMeetingService/models/sensevoice/test_wavs'/(language+'.wav'),30)
            assert (rate,channels) == (16000,1)
            await publish(pcm+bytes(32000*2))
        deadline = time.monotonic()+20
        while True:
            saved = await history('speech')
            speech = [item for item in saved['messages'] if item['kind'] == 'speech']
            has_chinese = any(re.search(r'[\u4e00-\u9fff]',item.get('content','')) for item in speech)
            has_english = any(len(re.findall(r'[A-Za-z]{3,}',item.get('content',''))) >= 3 for item in speech)
            if len(speech) >= 2 and has_chinese and has_english:
                break
            if time.monotonic() >= deadline:
                raise AssertionError('Speech was not archived')
            await asyncio.sleep(0.5)
        assert all(item['stream'] == room+'_rtc_smoke_'+nonce+'b' and 100 <= item['duration_ms'] <= 8000 for item in speech)
        await send(guest,type='recorder_control',action='stop',request_id='vad-stop')
        await receive(guest,'recorder_result')
        print(json.dumps(dict(ok=True,room=room,noise_speech_records=0,speech_records=len(speech),
                              bounded_duration=True,creator_departure_survived=True,real_sfu_asr=True,
                              chinese_and_english_archived=True,
                              real_microphone_accuracy_claim=False)),flush=True)
    finally:
        if source:
            await source.aclose()
        await publisher.disconnect()
        for connection in (host,guest):
            if connection:
                await connection.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    asyncio.run(run(parser.parse_args().endpoint))
