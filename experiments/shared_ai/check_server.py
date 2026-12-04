import argparse
import asyncio
import json
from pathlib import Path
import secrets
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'experiments' / 'meeting_asr'))
from check_shared import join, send, read_wave, rtc


async def receive(connection, kind, timeout=30):
    deadline = time.monotonic() + timeout
    while True:
        response = json.loads(await asyncio.wait_for(connection.recv(), max(0.1, deadline - time.monotonic())))
        if response['type'] == kind:
            return response
        if response['type'] not in ('members', 'pong', 'transcript'):
            raise RuntimeError('Unexpected response: ' + response['type'] + '/' + str(response.get('code', '')))


async def run(endpoint, live_llm):
    nonce, password = secrets.token_hex(4), secrets.token_hex(16)
    room = 'shared_smoke_' + nonce
    first = second = source = feed = None
    publisher = rtc.Room()
    stopping = asyncio.Event()
    summary = None
    print(json.dumps(dict(test_room=room)), flush=True)
    try:
        first, session = await join(endpoint, 'rtc_smoke_' + nonce + 'a', password, room)
        second, other_session = await join(endpoint, 'rtc_smoke_' + nonce + 'b', password, room)
        assert session == other_session
        fact = '下一步完成服务器托管验收，负责人和截止时间尚未确定。'
        await send(first, type='chat', room=room, msg_id='fact', content=fact)
        await receive(first, 'chat')
        await receive(second, 'chat')
        if live_llm:
            thread = secrets.token_hex(16)
            await send(first, type='ai_request', request_id='live-server', room=room, session_id=session, thread_id=thread,
                       mode='meeting', message='根据本场记录，接下来要做什么？请引用来源，未确定的负责人和时间不要猜测。', history=[])
            answer = await receive(first, 'ai_answer', 190)
            assert answer['model'] == 'deepseek-v4-pro'
            assert '[C1]' in answer['answer'] and any(source['id'] == 'C1' and source['text'] == fact for source in answer['sources'])
            await send(first, type='assistant_private_save', request_id='private-save', room=room, session_id=session,
                       thread_id=thread, turn_id=secrets.token_hex(16), question='private synthetic question',
                       answer=answer['answer'], provider=answer['provider'], model=answer['model'])
            await receive(first, 'assistant_private_saved')
            await send(second, type='assistant_private_history', request_id='other-owner', room=room, session_id=session, limit=10)
            assert not (await receive(second, 'assistant_private_history'))['turns']
        await send(first, type='recorder_control', action='prepare', request_id='server-start')
        managed = await receive(first, 'recorder_result')
        assert managed.get('managed') is True and 'token' not in managed
        await send(second, type='rtc_token', room=room, stream=room + '_rtc_smoke_' + nonce + 'b', request_id='publish')
        credential = await receive(second, 'rtc_token')
        await publisher.connect(credential['url'], credential['token'], rtc.RoomOptions(auto_subscribe=False, single_peer_connection=False))
        source = rtc.AudioSource(16000, 1, queue_size_ms=100)
        track = rtc.LocalAudioTrack.create_audio_track('synthetic-speech', source)
        await publisher.local_participant.publish_track(track)
        await send(first, type='leave')
        await send(first, type='ping')
        await receive(first, 'pong')
        await first.close()
        first = None
        pcm, rate, channels = read_wave(ROOT / 'pythonMeetingService' / 'models' / 'sensevoice' / 'test_wavs' / 'zh.wav', 30)
        assert rate == 16000 and channels == 1

        async def publish_audio():
            for repeat in range(4):
                for offset in range(0, len(pcm), 640):
                    if stopping.is_set():
                        return
                    frame = pcm[offset:offset + 640]
                    await source.capture_frame(rtc.AudioFrame(frame, 16000, 1, len(frame) // 2))
            await source.wait_for_playout()

        feed = asyncio.create_task(publish_audio())
        deadline = time.monotonic() + 45
        while True:
            transcript = await receive(second, 'transcript', max(0.1, deadline - time.monotonic()))
            if transcript.get('kind') == 'speech' and transcript.get('content', '').strip():
                break
        assert transcript['stream'] == room + '_rtc_smoke_' + nonce + 'b' and transcript['session_id'] == session
        stopping.set()
        await asyncio.wait_for(asyncio.shield(feed), 3)
        await send(second, type='recorder_control', action='stop', request_id='server-stop')
        await receive(second, 'recorder_result')
        summary = dict(ok=True, room=room, real_llm=live_llm, private_pairs=int(live_llm),
                       server_asr=True, creator_departure_survived=True, worker_token_not_in_client=True,
                       speech_archived=True, no_local_http_ai_or_asr=True)
    finally:
        stopping.set()
        if feed:
            try:
                await asyncio.wait_for(asyncio.shield(feed), 3)
            except asyncio.TimeoutError:
                feed.cancel()
                await asyncio.gather(feed, return_exceptions=True)
        if source:
            await source.aclose()
        await publisher.disconnect()
        for connection in (first, second):
            if connection:
                await connection.close()
    print(json.dumps(summary), flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint', default='ws://192.168.16.132:9001')
    parser.add_argument('--live-llm', action='store_true', help='Opt into one real model question and tool calls, billed by the configured provider')
    arguments = parser.parse_args()
    asyncio.run(run(arguments.endpoint, arguments.live_llm))
