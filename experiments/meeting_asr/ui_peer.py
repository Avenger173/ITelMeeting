import asyncio
import json
import os
from pathlib import Path
import time

from check_shared import join,receive,send
from check_shared import rtc,load_settings,read_wave


async def run():
    prefix = Path(os.environ['SMARTMEET_RECORDER_TEST_PREFIX'])
    nonce = os.environ['SMARTMEET_RECORDER_TEST_NONCE']
    password = os.environ['SMARTMEET_RECORDER_TEST_PASSWORD']
    deadline = time.monotonic()+100
    while not prefix.with_suffix('.join').exists():
        if time.monotonic()>deadline:
            raise RuntimeError('Host did not join')
        await asyncio.sleep(0.1)
    peer,session = await join('ws://192.168.16.132:9001','rtc_smoke_'+nonce+'b',password,'ui_smoke_'+nonce)
    publisher = rtc.Room()
    source = None
    feeding = None
    try:
        prefix.with_suffix('.ready').write_text(json.dumps(dict(session_id=session)),encoding='utf-8')
        while time.monotonic()<deadline:
            if source is None and prefix.with_suffix('.publish').exists():
                await send(peer,type='rtc_token',request_id='ui-media')
                credential = await receive(peer,'rtc_token')
                await publisher.connect(credential['url'],credential['token'],rtc.RoomOptions(auto_subscribe=False,single_peer_connection=False))
                source = rtc.AudioSource(16000,1,queue_size_ms=100)
                await publisher.local_participant.publish_track(rtc.LocalAudioTrack.create_audio_track('ui-speech',source))
                pcm,rate,channels = read_wave(load_settings().model_dir/'test_wavs'/'zh.wav',30)
                async def feed():
                    for count in range(2):
                        for offset in range(0,len(pcm),640):
                            frame = pcm[offset:offset+640]
                            await source.capture_frame(rtc.AudioFrame(frame,rate,channels,len(frame)//2))
                    await source.wait_for_playout()
                    prefix.with_suffix('.audio').write_text('sent',encoding='ascii')
                feeding = asyncio.create_task(feed())
            if prefix.with_suffix('.stop').exists():
                await send(peer,type='recorder_control',action='stop',request_id='ui-stop')
                await receive(peer,'recorder_result')
                return
            try:
                await asyncio.wait_for(peer.recv(),0.1)
            except asyncio.TimeoutError:
                pass
        raise RuntimeError('UI test did not finish')
    finally:
        if feeding:
            await asyncio.gather(feeding,return_exceptions=True)
        if source:
            await source.aclose()
        await publisher.disconnect()
        await peer.close()


if __name__=='__main__':
    asyncio.run(run())
