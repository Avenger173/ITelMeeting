import asyncio
import base64
import binascii
from concurrent.futures import ThreadPoolExecutor
import importlib.util
import threading
import time

import numpy as np


class SpeechError(Exception):
    def __init__(self, code, status=503):
        super().__init__(code)
        self.code = code
        self.status = status


def decode_pcm(encoded, sample_rate, channels, max_seconds):
    if sample_rate not in (8000, 16000, 22050, 24000, 32000, 44100, 48000) or channels not in (1, 2):
        raise SpeechError('unsupported_audio_format', 400)
    max_bytes = sample_rate * channels * 2 * max_seconds
    if not isinstance(encoded, str) or len(encoded) > ((max_bytes + 2) // 3) * 4:
        raise SpeechError('audio_too_large', 413)
    try:
        raw = base64.b64decode(encoded, validate=True)
    except (ValueError, binascii.Error):
        raise SpeechError('invalid_audio_base64', 400) from None
    if not raw or len(raw) % (channels * 2):
        raise SpeechError('invalid_pcm_s16le', 400)
    if len(raw) > max_bytes:
        raise SpeechError('audio_too_large', 413)
    samples = np.frombuffer(raw, dtype='<i2').astype(np.float32)
    if channels == 2:
        samples = samples.reshape(-1, 2).mean(axis=1)
    samples *= 1.0 / 32768.0
    if len(samples) < sample_rate // 10:
        raise SpeechError('audio_too_short', 400)
    return samples


def load_recognizer(settings):
    if not importlib.util.find_spec('sherpa_onnx'):
        raise SpeechError('asr_dependency_missing')
    import sherpa_onnx
    return sherpa_onnx.OfflineRecognizer.from_sense_voice(
        model=str(settings.model_dir / 'model.int8.onnx'),
        tokens=str(settings.model_dir / 'tokens.txt'),
        num_threads=settings.num_threads,
        language=settings.language,
        use_itn=settings.use_itn,
        provider='cpu',
        debug=False,
    )


class SpeechEngine:
    def __init__(self, settings, loader=load_recognizer):
        self.settings = settings
        self.loader = loader
        self.recognizer = None
        self.executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix='meeting-asr')
        self.lock = threading.Lock()
        self.pending = 0
        self.closed = False
        self.last_error = None

    def health(self):
        with self.lock:
            return dict(
                enabled=self.settings.enabled,
                dependency_available=importlib.util.find_spec('sherpa_onnx') is not None,
                model_files_available=self.model_files_available(),
                model_loaded=self.recognizer is not None,
                provider='cpu',
                backend='sherpa-onnx',
                model='sensevoice-int8-2024-07-17',
                pending_requests=self.pending,
                max_pending_requests=self.settings.max_pending_requests,
                accepting=self.settings.enabled and not self.closed,
                last_error=self.last_error,
            )

    def model_files_available(self):
        return all((self.settings.model_dir / name).is_file() for name in ('model.int8.onnx', 'tokens.txt'))

    def recognize(self, samples, sample_rate, request_id):
        start = time.perf_counter()
        audio_ms = len(samples) * 1000 / sample_rate
        if not np.any(samples):
            return dict(ok=True, request_id=request_id, text='', language='', model='sensevoice-int8-2024-07-17',
                        backend='sherpa-onnx', audio_ms=round(audio_ms), latency_ms=0, rtf=0.0, note='digital_silence')
        try:
            if self.recognizer is None:
                recognizer = self.loader(self.settings)
                with self.lock:
                    self.recognizer = recognizer
            stream = self.recognizer.create_stream()
            stream.accept_waveform(sample_rate, samples)
            self.recognizer.decode_stream(stream)
            result = stream.result
            language = getattr(result, 'lang', '') or ''
            if language.startswith('<|') and language.endswith('|>'):
                language = language[2:-2]
            elapsed_ms = (time.perf_counter() - start) * 1000
            with self.lock:
                self.last_error = None
            return dict(ok=True, request_id=request_id, text=result.text.strip(),
                        language=language, model='sensevoice-int8-2024-07-17',
                        backend='sherpa-onnx', audio_ms=round(audio_ms), latency_ms=round(elapsed_ms),
                        rtf=round(elapsed_ms / audio_ms, 4), note='offline_segment')
        except SpeechError as error:
            with self.lock:
                self.last_error = error.code
            raise
        except Exception:
            with self.lock:
                self.last_error = 'asr_inference_failed'
            raise SpeechError('asr_inference_failed', 500) from None

    def release(self, future):
        with self.lock:
            self.pending -= 1

    async def transcribe(self, encoded, sample_rate, channels, request_id):
        if not self.settings.enabled:
            raise SpeechError('asr_disabled')
        if not self.model_files_available():
            raise SpeechError('asr_model_missing')
        samples = decode_pcm(encoded, sample_rate, channels, self.settings.max_audio_seconds)
        with self.lock:
            if self.closed:
                raise SpeechError('asr_shutting_down')
            if self.pending >= self.settings.max_pending_requests:
                raise SpeechError('asr_busy', 429)
            self.pending += 1
            try:
                future = self.executor.submit(self.recognize, samples, sample_rate, request_id)
            except RuntimeError:
                self.pending -= 1
                raise SpeechError('asr_shutting_down') from None
        future.add_done_callback(self.release)
        return await asyncio.shield(asyncio.wrap_future(future))

    def close(self):
        with self.lock:
            self.closed = True
        self.executor.shutdown(wait=True, cancel_futures=True)
        with self.lock:
            self.recognizer = None
