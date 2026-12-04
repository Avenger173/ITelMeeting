import asyncio
import base64
from dataclasses import replace
from pathlib import Path
import tempfile
import threading
from types import SimpleNamespace
import unittest

import numpy as np
from fastapi.testclient import TestClient

from main import create_app
from settings import ROOT, Settings, load_settings
from speech import decode_pcm, SpeechEngine, SpeechError


def encoded_audio(frames=1600):
    return base64.b64encode(np.full(frames, 1000, dtype='<i2').tobytes()).decode('ascii')


def model_settings(test):
    directory = ROOT.parent / 'build' / 'asr'
    directory.mkdir(parents=True, exist_ok=True)
    temporary = tempfile.TemporaryDirectory(prefix='unit-', dir=directory)
    test.addCleanup(temporary.cleanup)
    model = Path(temporary.name)
    for name in ('model.int8.onnx', 'tokens.txt'):
        (model / name).write_bytes(b'unit-test-only')
    return replace(Settings(), model_dir=model,vad_enabled=False)


class FakeRecognizer:
    def __init__(self, started=None, release=None):
        self.started, self.release = started, release
        self.calls = 0

    def create_stream(self):
        return SimpleNamespace(accept_waveform=lambda rate, samples: None,
                               result=SimpleNamespace(text='  测试结果  ', lang='<|zh|>'))

    def decode_stream(self, stream):
        self.calls += 1
        if self.started:
            self.started.set()
        if self.release and not self.release.wait(5):
            raise RuntimeError('Test worker did not release')


class PcmTest(unittest.TestCase):
    def test_mono_and_stereo_conversion(self):
        mono = decode_pcm(encoded_audio(), 16000, 1, 30)
        self.assertEqual(len(mono), 1600)
        self.assertAlmostEqual(float(mono[0]), 1000/32768)
        stereo = np.tile(np.array([2000, -1000], dtype='<i2'), 1600)
        mixed = decode_pcm(base64.b64encode(stereo).decode('ascii'), 16000, 2, 30)
        self.assertAlmostEqual(float(mixed[0]), 500/32768)

    def test_invalid_and_bounded_input(self):
        inputs = [ ('***',16000,1,30,400), (base64.b64encode(b'x').decode(),16000,1,30,400),
                   (encoded_audio(100),16000,1,30,400), (encoded_audio(16001),16000,1,1,413),
                   (encoded_audio(),12345,1,30,400), (encoded_audio(),16000,3,30,400) ]
        for encoded, rate, channels, duration, status in inputs:
            with self.subTest(rate=rate, channels=channels, status=status):
                with self.assertRaises(SpeechError) as raised:
                    decode_pcm(encoded, rate, channels, duration)
                self.assertEqual(raised.exception.status, status)

    def test_relative_configuration_paths(self):
        settings = model_settings(self)
        configuration = settings.model_dir / 'test.ini'
        configuration.write_text('[asr]\nmodel_dir=relative\nnum_threads=2\n', encoding='utf-8')
        self.assertEqual(load_settings(configuration).model_dir, settings.model_dir / 'relative')
        configuration.write_text('[asr]\nnum_threads=0\n', encoding='utf-8')
        with self.assertRaises(ValueError):
            load_settings(configuration)


class EngineTest(unittest.IsolatedAsyncioTestCase):
    async def test_model_reuse_and_digital_silence(self):
        settings = model_settings(self)
        calls = []
        recognizer = FakeRecognizer()
        engine = SpeechEngine(settings, loader=lambda config: calls.append(config) or recognizer)
        try:
            first = await engine.transcribe(encoded_audio(), 16000, 1, 'first')
            second = await engine.transcribe(encoded_audio(), 16000, 1, 'second')
            self.assertEqual(first['text'], '测试结果')
            self.assertEqual(second['language'], 'zh')
            self.assertEqual(len(calls), 1)
            self.assertEqual(engine.health()['pending_requests'], 0)
            silent = base64.b64encode(bytes(3200)).decode('ascii')
            result = await engine.transcribe(silent, 16000, 1, 'silent')
            self.assertEqual(result['text'], '')
            self.assertEqual(result['note'], 'digital_silence')
            self.assertEqual(recognizer.calls, 2)
        finally:
            await asyncio.to_thread(engine.close)

    async def test_cancellation_does_not_release_busy_worker(self):
        settings = replace(model_settings(self), max_pending_requests=1)
        started, release = threading.Event(), threading.Event()
        engine = SpeechEngine(settings, loader=lambda config: FakeRecognizer(started, release))
        task = asyncio.create_task(engine.transcribe(encoded_audio(), 16000, 1, 'cancelled'))
        try:
            self.assertTrue(await asyncio.to_thread(started.wait, 2))
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task
            self.assertEqual(engine.health()['pending_requests'], 1)
            with self.assertRaises(SpeechError) as raised:
                await engine.transcribe(encoded_audio(), 16000, 1, 'busy')
            self.assertEqual(raised.exception.status, 429)
            release.set()
            for attempt in range(100):
                if engine.health()['pending_requests'] == 0:
                    break
                await asyncio.sleep(0.01)
            self.assertEqual(engine.health()['pending_requests'], 0)
            self.assertTrue((await engine.transcribe(encoded_audio(), 16000, 1, 'next'))['ok'])
        finally:
            release.set()
            await asyncio.to_thread(engine.close)

    async def test_shutdown_waits_for_running_work_and_cancels_queued_work(self):
        settings = model_settings(self)
        started, release = threading.Event(), threading.Event()
        engine = SpeechEngine(settings, loader=lambda config: FakeRecognizer(started, release))
        first = asyncio.create_task(engine.transcribe(encoded_audio(), 16000, 1, 'running'))
        second = None
        closing = None
        try:
            self.assertTrue(await asyncio.to_thread(started.wait, 2))
            second = asyncio.create_task(engine.transcribe(encoded_audio(), 16000, 1, 'queued'))
            await asyncio.sleep(0.01)
            self.assertEqual(engine.health()['pending_requests'], 2)
            closing = asyncio.create_task(asyncio.to_thread(engine.close))
            for attempt in range(100):
                if not engine.health()['accepting']:
                    break
                await asyncio.sleep(0.01)
            self.assertFalse(closing.done())
            release.set()
            self.assertTrue((await first)['ok'])
            with self.assertRaises(asyncio.CancelledError):
                await second
            await closing
            self.assertEqual(engine.health()['pending_requests'], 0)
            self.assertFalse(engine.health()['model_loaded'])
        finally:
            release.set()
            await asyncio.to_thread(engine.close)
            await asyncio.gather(first, *([second] if second else []), *([closing] if closing else []), return_exceptions=True)

    async def test_missing_model_disabled_and_shutdown(self):
        settings = model_settings(self)
        engine = SpeechEngine(replace(settings, model_dir=settings.model_dir / 'missing'))
        with self.assertRaisesRegex(SpeechError, 'asr_model_missing'):
            await engine.transcribe(encoded_audio(), 16000, 1, 'missing')
        engine.close()
        engine = SpeechEngine(replace(settings, enabled=False))
        with self.assertRaisesRegex(SpeechError, 'asr_disabled'):
            await engine.transcribe(encoded_audio(), 16000, 1, 'disabled')
        engine.close()
        engine = SpeechEngine(settings)
        engine.close()
        with self.assertRaisesRegex(SpeechError, 'asr_shutting_down'):
            await engine.transcribe(encoded_audio(), 16000, 1, 'shutdown')

    async def test_inference_failure_is_not_a_fabricated_answer(self):
        def failed(config):
            raise RuntimeError('private path or native error')
        engine = SpeechEngine(model_settings(self), loader=failed)
        try:
            with self.assertRaisesRegex(SpeechError, '^asr_inference_failed$'):
                await engine.transcribe(encoded_audio(), 16000, 1, 'failed')
            self.assertEqual(engine.health()['last_error'], 'asr_inference_failed')
        finally:
            await asyncio.to_thread(engine.close)


class HttpTest(unittest.TestCase):
    def test_health_recognition_and_validation(self):
        settings = model_settings(self)
        engine = SpeechEngine(settings, loader=lambda config: FakeRecognizer())
        with TestClient(create_app(settings, engine)) as client:
            self.assertFalse(client.get('/healthz').json()['asr']['model_loaded'])
            response = client.post('/transcribe', json=dict(audio_base64=encoded_audio(), request_id='api'))
            self.assertEqual(response.status_code, 200)
            self.assertEqual(response.json()['text'], '测试结果')
            self.assertEqual(response.json()['request_id'], 'api')
            self.assertEqual(client.post('/transcribe', json=dict(audio_base64=encoded_audio(), room='forged')).status_code, 422)
            self.assertEqual(client.post('/transcribe', json=dict(audio_base64=encoded_audio(), sample_rate=True)).status_code, 422)
            self.assertEqual(client.post('/transcribe', json=dict(audio_base64='***invalid')).status_code, 400)
        self.assertFalse(engine.health()['accepting'])

    def test_missing_model_returns_503_and_health_remains_available(self):
        settings = model_settings(self)
        settings = replace(settings, model_dir=settings.model_dir / 'missing')
        with TestClient(create_app(settings)) as client:
            self.assertEqual(client.post('/transcribe', json=dict(audio_base64=encoded_audio())).status_code, 503)
            self.assertEqual(client.get('/healthz').status_code, 200)

    def test_request_body_is_bounded_including_chunked_input(self):
        settings = replace(model_settings(self), max_audio_seconds=1)
        with TestClient(create_app(settings)) as client:
            for content in (b'x'*300000, (b'x'*100000 for count in range(4))):
                response = client.post('/transcribe', content=content, headers={'Content-Type':'application/json'})
                self.assertEqual(response.status_code, 413)


if __name__ == '__main__':
    unittest.main()
