import asyncio
from dataclasses import replace
import os
from pathlib import Path
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import wave

import numpy as np

from download_vad import download_vad
from recorder import SharedRecorder
from recorder_manager import RecorderManager
from settings import ROOT, Settings, load_settings
from speech import SpeechError
from test_manager import grant
from test_recorder import FakeRoom, member
from test_speech import model_settings
from vad import MODEL_BYTES, MODEL_SHA256, VadSegmenter, verify_model


class FakeDetector:
    def __init__(self):
        self.position = 0
        self.start = None
        self.active = []
        self.completed = []

    def accept_waveform(self, samples):
        if np.any(samples > 0.01):
            if self.start is None:
                self.start = self.position
            self.active.extend(samples)
        elif self.start is not None:
            self.flush()
        self.position += len(samples)

    def is_speech_detected(self):
        return self.start is not None

    @property
    def current_segment(self):
        return SimpleNamespace(samples=self.active)

    def flush(self):
        if self.start is not None:
            self.completed.append(SimpleNamespace(start=self.start,samples=list(self.active)))
            self.start, self.active = None, []

    def empty(self):
        return not self.completed

    @property
    def front(self):
        return self.completed[0]

    def pop(self):
        self.completed.pop(0)


class VadTest(unittest.TestCase):
    def feed(self, segmenter, samples):
        raw = samples.astype('<i2').tobytes()
        result = []
        for offset in range(0,len(raw),640):
            result.extend(segmenter.push(raw[offset:offset+640]))
        result.extend(segmenter.finish())
        return result

    def test_offsets_follow_audio_not_wall_clock_and_round_trip_pcm(self):
        segmenter = VadSegmenter(Settings(),factory=lambda settings:FakeDetector())
        samples = np.concatenate((np.zeros(32000,dtype=np.int16),np.full(8000,1000,dtype=np.int16),np.zeros(16000,dtype=np.int16)))
        result = self.feed(segmenter,samples)
        self.assertEqual(result[0][0],31744)
        for start, pcm in result:
            np.testing.assert_array_equal(np.frombuffer(pcm,dtype='<i2'),samples[start:start+len(pcm)//2])
        self.assertEqual(segmenter.finish(),[])
        with self.assertRaises(ValueError):
            segmenter.push(b'xx')

    def test_continuous_speech_is_bounded_without_losing_the_tail(self):
        segmenter = VadSegmenter(replace(Settings(),vad_max_segment_seconds=1),factory=lambda settings:FakeDetector())
        samples = np.full(40000,1000,dtype=np.int16)
        result = self.feed(segmenter,samples)
        self.assertGreaterEqual(len(result),3)
        self.assertEqual(sum(len(pcm)//2 for start, pcm in result),len(samples))
        cursor = 0
        for start, pcm in result:
            self.assertEqual(start,cursor)
            self.assertLessEqual(len(pcm),32000)
            cursor += len(pcm)//2

    def test_silence_does_not_generate_segments_and_tracks_are_isolated(self):
        first = VadSegmenter(Settings(),factory=lambda settings:FakeDetector())
        second = VadSegmenter(Settings(),factory=lambda settings:FakeDetector())
        self.assertEqual(self.feed(first,np.zeros(16000*30,dtype=np.int16)),[])
        self.assertTrue(self.feed(second,np.full(3200,1000,dtype=np.int16)))

    def test_invalid_frames_and_corrupt_models_fail_closed(self):
        segmenter = VadSegmenter(Settings(),factory=lambda settings:FakeDetector())
        for frame in (b'x',bytes(32002)):
            with self.assertRaises(ValueError):
                segmenter.push(frame)
        directory = ROOT.parent/'build'/'asr'
        directory.mkdir(parents=True,exist_ok=True)
        with tempfile.TemporaryDirectory(dir=directory) as temporary:
            missing = Path(temporary)/'missing.onnx'
            with self.assertRaisesRegex(SpeechError,'vad_model_missing'):
                verify_model(missing)
            missing.write_bytes(b'not a model')
            with self.assertRaisesRegex(SpeechError,'vad_model_invalid'):
                verify_model(missing)

    def test_configuration_and_downloader_preserve_unverified_files(self):
        settings = model_settings(self)
        configuration = settings.model_dir/'vad.ini'
        configuration.write_text('[asr]\nnum_threads=1\n[vad]\nmodel=bad.onnx\nthreshold=0.5\n',encoding='utf-8')
        parsed = load_settings(configuration)
        self.assertEqual(parsed.vad_model,settings.model_dir/'bad.onnx')
        parsed.vad_model.write_bytes(b'preserve this')
        with self.assertRaisesRegex(SpeechError,'vad_model_invalid'):
            download_vad(configuration)
        self.assertEqual(parsed.vad_model.read_bytes(),b'preserve this')
        configuration.write_text('[asr]\n[vad]\nthreshold=nan\n',encoding='utf-8')
        with self.assertRaises(ValueError):
            load_settings(configuration)

    @unittest.skipUnless(os.environ.get('SMARTMEET_TEST_VAD') == '1','Set SMARTMEET_TEST_VAD=1 for real CPU VAD checks')
    def test_real_model_suppresses_noise_and_accepts_chinese_english_and_soft_speech(self):
        settings = Settings()
        verify_model(settings.vad_model)
        self.assertEqual(settings.vad_model.stat().st_size,MODEL_BYTES)
        import hashlib
        self.assertEqual(hashlib.sha256(settings.vad_model.read_bytes()).hexdigest(),MODEL_SHA256)
        noise = np.random.default_rng(42).normal(0,60,16000*30).astype(np.int16)
        self.assertEqual(self.feed(VadSegmenter(settings),noise),[])
        for language, gain in (('zh',1),('en',1),('zh',0.3)):
            with self.subTest(language=language,gain=gain):
                with wave.open(str(settings.model_dir/'test_wavs'/(language+'.wav')),'rb') as audio:
                    self.assertEqual(audio.getframerate(),16000)
                    samples = np.frombuffer(audio.readframes(audio.getnframes()),dtype='<i2')
                speech = (samples.astype(np.float32)*gain).astype(np.int16)
                data = np.concatenate((noise[:32000],speech,np.zeros(32000,dtype=np.int16)))
                result = self.feed(VadSegmenter(settings),data)
                self.assertTrue(result)
                self.assertGreater(result[0][0],16000)
                self.assertTrue(all(3200 <= len(pcm) <= 8*32000 for start, pcm in result))


class VadAsyncTest(unittest.IsolatedAsyncioTestCase):
    async def test_capture_binds_vad_offsets_to_authorized_member_and_honors_revocation(self):
        settings = replace(model_settings(self),vad_enabled=True)
        for revoked in (False,True):
            with self.subTest(revoked=revoked):
                with patch('recorder.rtc.Room',FakeRoom):
                    recorder = SharedRecorder(dict(room='r',run_id='run',session_id='session'),SimpleNamespace(settings=settings))
                recorder.update_members([member()])
                class Audio:
                    async def __aiter__(self):
                        yield SimpleNamespace(frame=SimpleNamespace(data=bytes(640)))
                    async def aclose(self):
                        pass
                class Segmenter:
                    def __init__(self, configuration):
                        self.configuration = configuration
                    def push(self, pcm):
                        if revoked:
                            recorder.members['r_alice'] = member(audio=False)
                        return [(16000,bytes(3200))]
                    def finish(self):
                        return []
                try:
                    with patch('recorder.VadSegmenter',Segmenter), patch('recorder.rtc.AudioStream',return_value=Audio()), patch('recorder.time.time',return_value=1):
                        await recorder.capture(object(),'track',member())
                    self.assertEqual(recorder.segments.qsize(),0 if revoked else 1)
                    if not revoked:
                        segment = recorder.segments.get_nowait()
                        self.assertEqual((segment.user,segment.generation,segment.track_id,segment.start_ms),('alice','a'*32,'track',2000))
                finally:
                    await recorder.close_vad()

    async def test_inference_is_off_loop_and_native_errors_are_sanitized(self):
        with patch('recorder.rtc.Room'):
            recorder = SharedRecorder(dict(room='r',run_id='run',session_id='session'))
        started, release = threading.Event(), threading.Event()
        def blocking():
            started.set()
            if not release.wait(3):
                raise RuntimeError('worker did not release')
            return 'done'
        work = asyncio.create_task(recorder.vad_call(blocking))
        try:
            self.assertTrue(await asyncio.to_thread(started.wait,1))
            await asyncio.sleep(0.01)
            self.assertFalse(work.done())
            release.set()
            self.assertEqual(await work,'done')
            def failed():
                raise RuntimeError('private native error')
            with self.assertRaisesRegex(SpeechError,'^vad_failed$'):
                await recorder.vad_call(failed)
        finally:
            release.set()
            await recorder.close_vad()

    async def test_manager_rejects_missing_vad_before_launching_a_worker(self):
        settings = replace(model_settings(self),vad_enabled=True,vad_model=ROOT.parent/'build/asr/nonexistent-vad.onnx')
        with self.assertRaisesRegex(SpeechError,'vad_model_missing'):
            RecorderManager(settings).validate(grant())
