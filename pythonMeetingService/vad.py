import hashlib
from pathlib import Path

import numpy as np

from speech import SpeechError


MODEL_URL = 'https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/silero_vad.onnx'
MODEL_BYTES = 643854
MODEL_SHA256 = '9e2449e1087496d8d4caba907f23e0bd3f78d91fa552479bb9c23ac09cbb1fd6'


def verify_model(path):
    path = Path(path)
    if not path.is_file():
        raise SpeechError('vad_model_missing')
    if path.stat().st_size != MODEL_BYTES or hashlib.sha256(path.read_bytes()).hexdigest() != MODEL_SHA256:
        raise SpeechError('vad_model_invalid')


def load_detector(settings):
    verify_model(settings.vad_model)
    import sherpa_onnx
    config = sherpa_onnx.VadModelConfig()
    config.silero_vad.model = str(settings.vad_model)
    config.silero_vad.threshold = settings.vad_threshold
    config.silero_vad.min_speech_duration = settings.vad_min_speech_seconds
    config.silero_vad.min_silence_duration = settings.vad_min_silence_seconds
    config.silero_vad.max_speech_duration = min(settings.vad_max_segment_seconds,settings.max_audio_seconds)
    config.sample_rate = 16000
    config.num_threads = 1
    config.provider = 'cpu'
    return sherpa_onnx.VoiceActivityDetector(config,buffer_size_in_seconds=32)


class VadSegmenter:
    def __init__(self, settings, factory=load_detector):
        self.detector = factory(settings)
        self.limit = min(settings.vad_max_segment_seconds,settings.max_audio_seconds,20)*16000
        self.buffer = bytearray()
        self.received = 0
        self.emitted_end = 0
        self.finished = False

    def drain(self):
        segments = []
        while not self.detector.empty():
            detected = self.detector.front
            start = int(detected.start)
            samples = np.array(detected.samples,dtype=np.float32,copy=True)
            self.detector.pop()
            if start < 0 or len(samples) > 32*16000 or not np.all(np.isfinite(samples)):
                raise SpeechError('vad_failed')
            first = max(start,self.emitted_end)
            end = min(start+len(samples),self.received)
            if end-first < 1600:
                continue
            selected = samples[first-start:end-start]
            pieces = (len(selected)+self.limit-1)//self.limit
            for portion in np.array_split(selected,pieces):
                pcm = np.rint(np.clip(portion,-1,32767/32768)*32768).astype('<i2').tobytes()
                segments.append((first,pcm))
                first += len(portion)
            self.emitted_end = end
        return segments

    def push(self, pcm):
        if self.finished or len(pcm) % 2 or len(pcm) > 32000:
            raise ValueError('Invalid VAD PCM frame')
        self.buffer.extend(pcm)
        self.received += len(pcm)//2
        segments = []
        while len(self.buffer) >= 1024:
            samples = np.frombuffer(bytes(self.buffer[:1024]),dtype='<i2').astype(np.float32)/32768
            del self.buffer[:1024]
            self.detector.accept_waveform(samples)
            if self.detector.is_speech_detected() and len(self.detector.current_segment.samples) >= self.limit-512:
                self.detector.flush()
            segments.extend(self.drain())
        return segments

    def finish(self):
        if self.finished:
            return []
        self.finished = True
        if self.buffer:
            samples = np.frombuffer(bytes(self.buffer),dtype='<i2').astype(np.float32)/32768
            self.detector.accept_waveform(samples)
            self.buffer.clear()
        self.detector.flush()
        return self.drain()
