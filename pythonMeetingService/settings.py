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
    )
    if not 1 <= settings.num_threads <= 8:
        raise ValueError('asr.num_threads must be between 1 and 8')
    if settings.language not in ('auto', 'zh', 'en', 'ja', 'ko', 'yue'):
        raise ValueError('Unsupported ASR language')
    if not 1 <= settings.max_audio_seconds <= 60 or not 1 <= settings.max_pending_requests <= 4:
        raise ValueError('Invalid audio duration or queue capacity')
    if not 1 <= settings.recorder_max_workers <= 4:
        raise ValueError('Invalid recorder process capacity')
    return settings
