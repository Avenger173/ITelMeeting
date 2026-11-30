import argparse
import asyncio
import base64
import json
from pathlib import Path
import urllib.request
import wave

from settings import load_settings
from speech import SpeechEngine


def read_wave(path, max_seconds):
    with wave.open(str(path), 'rb') as audio:
        if audio.getsampwidth() != 2 or audio.getcomptype() != 'NONE' or audio.getnchannels() not in (1, 2):
            raise ValueError('Use an uncompressed mono/stereo 16-bit PCM WAV file')
        if audio.getnframes() > audio.getframerate()*max_seconds:
            raise ValueError('WAV exceeds the configured segment duration')
        pcm = audio.readframes(audio.getnframes())
        if len(pcm) != audio.getnframes()*audio.getnchannels()*2:
            raise ValueError('WAV audio data is incomplete')
        return pcm, audio.getframerate(), audio.getnchannels()


async def run(arguments):
    settings = load_settings(arguments.config)
    pcm, rate, channels = read_wave(Path(arguments.audio), settings.max_audio_seconds)
    payload = dict(audio_base64=base64.b64encode(pcm).decode('ascii'), sample_rate=rate,
                   channels=channels, request_id='file-check')
    if arguments.url:
        endpoint = arguments.url.rstrip('/')+'/transcribe'
        request = urllib.request.Request(endpoint, data=json.dumps(payload).encode('utf-8'), headers={'Content-Type': 'application/json'})
        with urllib.request.urlopen(request, timeout=120) as response:
            result = json.load(response)
    else:
        engine = SpeechEngine(settings)
        try:
            result = await engine.transcribe(payload['audio_base64'], rate, channels, payload['request_id'])
        finally:
            await asyncio.to_thread(engine.close)
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('audio')
    parser.add_argument('--config')
    parser.add_argument('--url', help='HTTP base URL; omit for local offline inference')
    asyncio.run(run(parser.parse_args()))
