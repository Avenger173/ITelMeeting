import asyncio
import json
from pathlib import Path
import sys
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT / 'pythonMeetingService'))

from livekit import rtc
from recorder import SharedRecorder
from settings import load_settings
from speech import SpeechEngine
from transcribe_file import read_wave


async def run():
    settings = load_settings()
    engine = SpeechEngine(settings)
    recorder = SharedRecorder(dict(room='native_test',session_id='native_session',run_id='native_run'),engine)
    generation = 'a'*32
    recorder.update_members([dict(user='speaker',stream='native_test_speaker',generation=generation,audio=True)])
    source = rtc.AudioSource(16000,1,queue_size_ms=100)
    track = rtc.LocalAudioTrack.create_audio_track('native-test',source)
    participant = SimpleNamespace(identity='native_test_speaker',metadata=json.dumps(dict(smartmeet_session=generation)))
    publication = SimpleNamespace(sid='native_track',set_subscribed=lambda subscribed: None)
    pcm, rate, channels = read_wave(settings.model_dir / 'test_wavs' / 'zh.wav',30)
    assert rate == 16000 and channels == 1
    output = []
    processor = None
    try:
        with patch('recorder.emit',side_effect=lambda kind,**fields: output.append(dict(type=kind,**fields))):
            recorder.on_track(track,publication,participant)
            processor = asyncio.create_task(recorder.process())
            await asyncio.sleep(0.1)
            for offset in range(0,len(pcm),640):
                frame = pcm[offset:offset+640]
                await source.capture_frame(rtc.AudioFrame(frame,16000,1,len(frame)//2))
            await source.wait_for_playout()
            for attempt in range(100):
                if any(item['type']=='transcript_segment' and item['text'] for item in output):
                    break
                await asyncio.sleep(0.05)
            transcripts = [item for item in output if item['type']=='transcript_segment' and item['text']]
            assert transcripts, 'No ASR result from the native SDK audio stream'
            assert all(item['stream']=='native_test_speaker' and item['session_id']=='native_session' for item in transcripts)
            print(json.dumps(dict(ok=True,chain='native AudioSource -> AudioStream -> segment -> real CPU ASR',
                                  segments=len(transcripts),network_sfu_tested=False),ensure_ascii=False))
    finally:
        recorder.stopped.set()
        tasks = [entry[2] for entry in recorder.tasks.values()]
        for task in tasks:
            task.cancel()
        if processor:
            processor.cancel()
        await asyncio.gather(*tasks,*([processor] if processor else []),return_exceptions=True)
        await source.aclose()
        await recorder.room.disconnect()
        await asyncio.to_thread(engine.close)


if __name__ == '__main__':
    asyncio.run(run())
