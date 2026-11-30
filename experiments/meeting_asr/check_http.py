import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import sys
import time
import urllib.error
import urllib.request


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'pythonMeetingService'))
from settings import load_settings
from transcribe_file import read_wave


def request(base, path, payload=None):
    data = None if payload is None else json.dumps(payload).encode('utf-8')
    outgoing = urllib.request.Request(base+path, data=data, headers={'Content-Type':'application/json'})
    with urllib.request.urlopen(outgoing, timeout=120) as response:
        return json.load(response)


def run(base):
    settings = load_settings()
    health = request(base, '/healthz')
    assert health['asr']['model_files_available'] and health['asr']['dependency_available']
    silence = request(base, '/transcribe', dict(audio_base64=base64.b64encode(bytes(8000)).decode('ascii'), request_id='silence'))
    assert silence['text'] == '' and silence['note'] == 'digital_silence'
    measurements = []
    for language in ('zh', 'zh', 'en'):
        pcm, rate, channels = read_wave(settings.model_dir / 'test_wavs' / (language+'.wav'), settings.max_audio_seconds)
        payload = dict(audio_base64=base64.b64encode(pcm).decode('ascii'), sample_rate=rate, channels=channels,
                       request_id='real-'+language+'-'+str(len(measurements)))
        health_latencies = []
        with ThreadPoolExecutor(max_workers=1) as worker:
            future = worker.submit(request, base, '/transcribe', payload)
            while not future.done():
                start = time.perf_counter()
                assert request(base, '/healthz')['ok']
                health_latencies.append(round((time.perf_counter()-start)*1000))
                time.sleep(0.03)
            result = future.result()
        assert result['ok'] and result['request_id'] == payload['request_id'] and result['text'].strip()
        assert result['backend'] == 'sherpa-onnx' and result['note'] == 'offline_segment'
        assert result['language'] == language
        assert abs(result['audio_ms']-len(pcm)*1000/(rate*channels*2)) < 1
        result['max_health_latency_ms'] = max(health_latencies, default=0)
        measurements.append(result)
    try:
        request(base, '/transcribe', dict(audio_base64='invalid-base64', request_id='invalid'))
        raise AssertionError('Invalid audio was accepted')
    except urllib.error.HTTPError as error:
        assert error.code == 400
    deadline = time.monotonic()+3
    while request(base, '/healthz')['asr']['pending_requests'] and time.monotonic() < deadline:
        time.sleep(0.02)
    health = request(base, '/healthz')['asr']
    assert health['model_loaded'] and health['pending_requests'] == 0
    print(json.dumps(dict(ok=True, measurements=measurements), ensure_ascii=False, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--url', default='http://127.0.0.1:18081')
    run(parser.parse_args().url.rstrip('/'))
