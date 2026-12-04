import configparser
from dataclasses import dataclass
import os
from pathlib import Path


ROOT = Path(__file__).resolve().parent


@dataclass(frozen=True)
class Settings:
    enabled: bool = True
    model_dir: Path = ROOT / 'models' / 'sensevoice'
    num_threads: int = 2
    language: str = 'auto'
    use_itn: bool = True
    max_audio_seconds: int = 30
    max_pending_requests: int = 2
    recorder_enabled: bool = True
    recorder_signal_url: str = 'ws://192.168.16.132:9001'
    recorder_rtc_url: str = 'ws://192.168.16.132:7880'
    recorder_max_workers: int = 2
    vad_enabled: bool = True
    vad_model: Path = ROOT / 'models' / 'silero_vad.onnx'
    vad_threshold: float = 0.5
    vad_min_speech_seconds: float = 0.15
    vad_min_silence_seconds: float = 0.6
    vad_max_segment_seconds: int = 8


def load_settings(config_path=None):
    path = Path(config_path or os.environ.get('SMARTMEET_MEETING_CONFIG', ROOT / 'meeting_service.ini')).expanduser().resolve()
    parser = configparser.ConfigParser(interpolation=None)
    if not parser.read(path, encoding='utf-8-sig'):
        raise ValueError('Meeting service configuration is missing')
    if not parser.has_section('asr'):
        raise ValueError('Missing [asr] configuration section')
    section = parser['asr']
    model_dir = Path(section.get('model_dir', 'models/sensevoice')).expanduser()
    if not model_dir.is_absolute():
        model_dir = path.parent / model_dir
    vad_model = Path(parser.get('vad','model',fallback='models/silero_vad.onnx')).expanduser()
    if not vad_model.is_absolute():
        vad_model = path.parent / vad_model
    settings = Settings(
        enabled=section.getboolean('enabled', True),
        model_dir=model_dir.resolve(),
        num_threads=section.getint('num_threads', 2),
        language=section.get('language', 'auto').strip(),
        use_itn=section.getboolean('use_itn', True),
        max_audio_seconds=section.getint('max_audio_seconds', 30),
        max_pending_requests=section.getint('max_pending_requests', 2),
        recorder_enabled=parser.getboolean('recorder','enabled',fallback=True),
        recorder_signal_url=parser.get('recorder','signal_url',fallback='ws://192.168.16.132:9001').strip(),
        recorder_rtc_url=parser.get('recorder','rtc_url',fallback='ws://192.168.16.132:7880').strip(),
        recorder_max_workers=parser.getint('recorder','max_workers',fallback=2),
        vad_enabled=parser.getboolean('vad','enabled',fallback=True),
        vad_model=vad_model.resolve(),
        vad_threshold=parser.getfloat('vad','threshold',fallback=0.5),
        vad_min_speech_seconds=parser.getfloat('vad','min_speech_seconds',fallback=0.15),
        vad_min_silence_seconds=parser.getfloat('vad','min_silence_seconds',fallback=0.6),
        vad_max_segment_seconds=parser.getint('vad','max_segment_seconds',fallback=8),
    )
    if not 1 <= settings.num_threads <= 8:
        raise ValueError('asr.num_threads must be between 1 and 8')
    if settings.language not in ('auto', 'zh', 'en', 'ja', 'ko', 'yue'):
        raise ValueError('Unsupported ASR language')
    if not 1 <= settings.max_audio_seconds <= 60 or not 1 <= settings.max_pending_requests <= 4:
        raise ValueError('Invalid audio duration or queue capacity')
    if not 1 <= settings.recorder_max_workers <= 4:
        raise ValueError('Invalid recorder process capacity')
    if (not 0.1 <= settings.vad_threshold <= 0.9 or not 0.05 <= settings.vad_min_speech_seconds <= 0.5
            or not 0.2 <= settings.vad_min_silence_seconds <= 2
            or not 1 <= settings.vad_max_segment_seconds <= 20):
        raise ValueError('Invalid VAD parameters')
    return settings
