import argparse
import configparser
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import time
import urllib.request
import uuid
import zipfile


TARGET = Path('/opt/smartmeet/services')
SIGNAL_CONFIG = Path('/opt/smartmeet/golangSignaling/signalserver.ini')


def replace_section(original, name, text):
    pattern = re.compile(r'^\[' + re.escape(name) + r'\][^\n]*\n.*?(?=^\[|\Z)', re.MULTILINE | re.DOTALL)
    if pattern.search(original):
        return pattern.sub(lambda _: text + '\n', original)
    return original.rstrip() + '\n\n' + text + '\n'


def write_private(path, text, owner=None, mode=0o640):
    temporary = path.with_name(path.name + '.stage-' + uuid.uuid4().hex)
    try:
        descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL, mode)
        with os.fdopen(descriptor, 'w', encoding='utf-8') as stream:
            stream.write(text)
        if owner:
            os.chown(temporary, owner.pw_uid, owner.pw_gid)
        os.replace(temporary, path)
    finally:
        if temporary.exists():
            temporary.unlink()


def healthy(port):
    try:
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        with opener.open(f'http://127.0.0.1:{port}/healthz', timeout=2) as response:
            body = response.read(65536)
            if response.status != 200:
                return False
            if port == 9001:
                return body == b'ok'
            document = json.loads(body)
            return isinstance(document, dict) and document.get('service') == {18080:'smartmeet-ai',18081:'smartmeet-meeting'}.get(port)
    except (OSError, ValueError):
        return False


def install(bundle, digest, private_config, models):
    import pwd
    if os.geteuid() != 0:
        raise RuntimeError('Run with sudo')
    if not re.fullmatch(r'[0-9a-f]{64}', digest) or hashlib.sha256(bundle.read_bytes()).hexdigest() != digest:
        raise ValueError('Source bundle checksum mismatch')
    try:
        owner = pwd.getpwnam('smartmeet-ai')
    except KeyError:
        subprocess.run(['useradd', '--system', '--user-group', '--home-dir', '/var/lib/smartmeet-ai', '--shell', '/usr/sbin/nologin', 'smartmeet-ai'], check=True)
        owner = pwd.getpwnam('smartmeet-ai')
    for directory in (Path('/var/lib/smartmeet-ai'), Path('/var/cache/smartmeet-ai')):
        directory.mkdir(parents=True, exist_ok=True)
        os.chown(directory, owner.pw_uid, owner.pw_gid)
    TARGET.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(bundle) as archive:
        for entry in archive.infolist():
            relative = Path(entry.filename)
            if relative.is_absolute() or '..' in relative.parts or relative.parts[0] not in ('pythonAiService', 'pythonMeetingService') or relative.suffix not in ('.py', '.txt', '.md'):
                raise ValueError('Unexpected service source in bundle')
            destination = TARGET / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(archive.read(entry))
            destination.chmod(0o644)
    manifest = json.loads((models / 'checksums.json').read_text())
    model_target = TARGET / 'pythonMeetingService' / 'models' / 'sensevoice'
    model_target.mkdir(parents=True, exist_ok=True)
    for name, expected in manifest.items():
        if name not in ('model.int8.onnx', 'tokens.txt', 'LICENSE', 'README.md'):
            raise ValueError('Unexpected ASR model file')
        source = models / name
        if hashlib.sha256(source.read_bytes()).hexdigest() != expected:
            raise ValueError('ASR model checksum mismatch')
        shutil.copy2(source, model_target / name)
    if not all((model_target / name).is_file() for name in ('model.int8.onnx', 'tokens.txt')):
        raise ValueError('ASR model files missing')
    for name in ('pythonAiService', 'pythonMeetingService'):
        directory = TARGET / name
        interpreter = directory / '.venv' / 'bin' / 'python'
        if not interpreter.exists():
            subprocess.run(['python3', '-m', 'venv', str(directory / '.venv')], check=True)
        requirements = directory / ('requirements.txt' if name == 'pythonAiService' else 'requirements-recorder.txt')
        subprocess.run([str(interpreter), '-m', 'pip', 'install', '--disable-pip-version-check', '--only-binary=:all:', '-r', str(requirements)], check=True)
    private = configparser.ConfigParser(interpolation=None)
    private.read(private_config, encoding='utf-8')
    if not private.get('llm', 'api_key', fallback='').strip():
        raise ValueError('A private LLM key is required')
    write_private(TARGET / 'pythonAiService' / 'ai_service.ini', private_config.read_text(encoding='utf-8'), owner)
    original_signal = SIGNAL_CONFIG.read_text(encoding='utf-8')
    signal = configparser.ConfigParser(interpolation=None)
    signal.read_string(original_signal)
    key = signal.get('ai_services', 'internal_key', fallback='') or secrets.token_urlsafe(48)
    if not re.fullmatch(r'[A-Za-z0-9_-]{32,256}', key):
        raise ValueError('Invalid internal authentication key')
    internal_directory = Path('/etc/smartmeet')
    internal_directory.mkdir(mode=0o700, exist_ok=True)
    write_private(internal_directory / 'ai.env', 'SMARTMEET_SERVICE_ROLE=server\nSMARTMEET_INTERNAL_KEY=' + key + '\n', mode=0o600)
    rtc_url = signal.get('rtc', 'url')
    meeting_config = '[asr]\nenabled=true\nmodel_dir=models/sensevoice\nnum_threads=1\nlanguage=auto\nuse_itn=true\nmax_audio_seconds=30\nmax_pending_requests=2\n\n[recorder]\nenabled=true\nsignal_url=ws://127.0.0.1:9001\nrtc_url=' + rtc_url + '\nmax_workers=1\n'
    write_private(TARGET / 'pythonMeetingService' / 'meeting_service.ini', meeting_config, owner)
    subprocess.run([str(TARGET / 'pythonMeetingService/.venv/bin/python'),'-B',str(TARGET / 'pythonMeetingService/download_vad.py'),
                    '--config',str(TARGET / 'pythonMeetingService/meeting_service.ini')],check=True)
    for name, port in (('pythonAiService', 18080), ('pythonMeetingService', 18081)):
        unit = 'smartmeet-ai' if name == 'pythonAiService' else 'smartmeet-meeting'
        directory = TARGET / name
        config_env = 'SMARTMEET_AI_CONFIG' if name == 'pythonAiService' else 'SMARTMEET_MEETING_CONFIG'
        config_name = 'ai_service.ini' if name == 'pythonAiService' else 'meeting_service.ini'
        service = f'''[Unit]
Description=SmartMeet {unit} internal service
After=network.target smartmeet-go-signal.service smartmeet-livekit.service
StartLimitIntervalSec=60
StartLimitBurst=3

[Service]
Type=simple
User=smartmeet-ai
Group=smartmeet-ai
WorkingDirectory={directory}
EnvironmentFile=/etc/smartmeet/ai.env
Environment={config_env}={directory / config_name}
Environment=HOME=/var/lib/smartmeet-ai
Environment=XDG_CACHE_HOME=/var/cache/smartmeet-ai
Environment=PYTHONUNBUFFERED=1
ExecStart={directory / '.venv/bin/python'} -m uvicorn main:app --host 127.0.0.1 --port {port} --no-use-colors --timeout-graceful-shutdown 120
Restart=on-failure
RestartSec=3
KillMode=mixed
TimeoutStopSec=140
NoNewPrivileges=true
PrivateTmp=true
ProtectHome=true
ProtectSystem=strict
ReadWritePaths=/var/lib/smartmeet-ai /var/cache/smartmeet-ai

[Install]
WantedBy=multi-user.target
'''
        Path('/etc/systemd/system', unit + '.service').write_text(service, encoding='utf-8')
    subprocess.run(['systemctl', 'daemon-reload'], check=True)
    subprocess.run(['systemctl', 'enable', '--now', 'smartmeet-ai', 'smartmeet-meeting'], check=True)
    subprocess.run(['systemctl', 'restart', 'smartmeet-ai', 'smartmeet-meeting'], check=True)
    for attempt in range(60):
        if all(healthy(port) for port in (18080, 18081)):
            break
        time.sleep(1)
    else:
        raise RuntimeError('Internal AI services failed health checks; gateway was not enabled')
    backup = SIGNAL_CONFIG.with_name('signalserver.ini.pre-shared-ai-' + uuid.uuid4().hex)
    shutil.copy2(SIGNAL_CONFIG, backup)
    section = '[ai_services]\nenabled=true\nassistant_url=http://127.0.0.1:18080\nmeeting_url=http://127.0.0.1:18081\nworker_signal_url=ws://127.0.0.1:9001\ninternal_key=' + key + '\n'
    updated = replace_section(original_signal, 'ai_services', section)
    stat = SIGNAL_CONFIG.stat()
    write_private(SIGNAL_CONFIG, updated, mode=stat.st_mode & 0o777)
    os.chown(SIGNAL_CONFIG, stat.st_uid, stat.st_gid)
    try:
        subprocess.run(['systemctl', 'restart', 'smartmeet-go-signal'], check=True)
        if not healthy(9001):
            time.sleep(2)
        if not healthy(9001):
            raise RuntimeError('Gateway did not pass startup health')
    except BaseException:
        shutil.copy2(backup, SIGNAL_CONFIG)
        subprocess.run(['systemctl', 'restart', 'smartmeet-go-signal'], check=True)
        raise
    private_config.unlink()
    print('Shared AI and ASR services are active on loopback only; private settings preserved, gateway enabled.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--bundle', type=Path, required=True)
    parser.add_argument('--sha256', required=True)
    parser.add_argument('--private-config', type=Path, required=True)
    parser.add_argument('--models', type=Path, required=True)
    options = parser.parse_args()
    install(options.bundle, options.sha256, options.private_config, options.models)
