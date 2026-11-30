import argparse
import configparser
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import time
import urllib.error
import urllib.request
import uuid


TARGET = Path('/opt/smartmeet/golangSignaling')
UNIT = 'smartmeet-go-signal.service'


def recorder_config(raw):
    parser = configparser.ConfigParser(interpolation=None)
    parser.read_string(raw)
    if not parser.getboolean('rtc', 'enabled', fallback=False) or not parser.getboolean('rtc', 'admission_enabled', fallback=False):
        raise ValueError('Recorder requires an existing enabled RTC admission deployment')
    output = []
    section = ''
    inserted = False
    for line in raw.splitlines(keepends=True):
        header = re.match(r'^\s*\[([^\]]+)\]\s*(?:[;#].*)?$', line)
        if header:
            section = header.group(1)
            output.append(line)
            if section == 'rtc':
                output.append('recorder_enabled=true\n')
                inserted = True
        elif section == 'rtc' and re.match(r'^\s*recorder_enabled\s*=', line):
            continue
        else:
            output.append(line)
    if not inserted:
        raise ValueError('Missing RTC configuration')
    updated = ''.join(output)
    checked = configparser.ConfigParser(interpolation=None)
    checked.read_string(updated)
    for section in parser.sections():
        for key, value in parser[section].items():
            if (section, key) != ('rtc', 'recorder_enabled') and checked[section].get(key) != value:
                raise ValueError('Refusing unrelated server configuration changes')
    return updated


def atomic_copy(source, destination, metadata):
    descriptor, staged = tempfile.mkstemp(prefix='.recorder-deploy-', dir=destination.parent)
    try:
        with os.fdopen(descriptor, 'wb') as output, source.open('rb') as incoming:
            shutil.copyfileobj(incoming, output)
            output.flush()
            os.fsync(output.fileno())
        os.chown(staged, metadata.st_uid, metadata.st_gid)
        os.chmod(staged, stat.S_IMODE(metadata.st_mode))
        os.replace(staged, destination)
    finally:
        if os.path.exists(staged):
            os.unlink(staged)


def wait_ready():
    for attempt in range(20):
        try:
            with urllib.request.urlopen('http://127.0.0.1:9001/healthz', timeout=1) as response:
                if response.read() == b'ok':
                    return
        except (urllib.error.URLError, TimeoutError):
            pass
        time.sleep(0.5)
    raise RuntimeError('Signal service did not pass startup health check')


def deploy(source, digest):
    if os.geteuid() != 0:
        raise RuntimeError('Run this deployment helper with sudo')
    if not re.fullmatch(r'[0-9a-f]{64}', digest):
        raise ValueError('Expected a SHA256 digest')
    with source.open('rb') as binary:
        header = binary.read(20)
        binary.seek(0)
        hasher = hashlib.sha256()
        while chunk := binary.read(1024*1024):
            hasher.update(chunk)
        actual = hasher.hexdigest()
    if actual != digest or header[:6] != b'\x7fELF\x02\x01' or header[18:20] != b'\x3e\x00':
        raise ValueError('Expected the verified Linux amd64 signal binary')
    binary_path = TARGET / 'signalserver'
    config_path = TARGET / 'signalserver.ini'
    binary_stat, config_stat = binary_path.stat(), config_path.stat()
    original = config_path.read_text(encoding='utf-8')
    updated = recorder_config(original)
    backup = TARGET / 'deployment-backups' / ('recorder-'+uuid.uuid4().hex)
    backup.mkdir(mode=0o700, parents=True)
    backup.parent.chmod(0o700)
    shutil.copy2(binary_path, backup / 'signalserver')
    shutil.copy2(config_path, backup / 'signalserver.ini')
    prepared_config = backup / 'enabled.ini'
    prepared_config.write_text(updated, encoding='utf-8')
    try:
        atomic_copy(source, binary_path, binary_stat)
        atomic_copy(prepared_config, config_path, config_stat)
        subprocess.run(['systemctl', 'restart', UNIT], check=True)
        wait_ready()
        subprocess.run(['systemctl', 'is-active', 'mysql', UNIT, 'smartmeet-livekit'], check=True)
    except BaseException:
        atomic_copy(backup / 'signalserver', binary_path, binary_stat)
        atomic_copy(backup / 'signalserver.ini', config_path, config_stat)
        subprocess.run(['systemctl', 'restart', UNIT], check=True)
        raise
    print('Recorder binary deployed; private RTC/DB settings preserved; recorder_enabled=true.')
    print('Private rollback backup: '+str(backup))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--binary', type=Path, required=True)
    parser.add_argument('--sha256', required=True)
    arguments = parser.parse_args()
    deploy(arguments.binary.resolve(), arguments.sha256.lower())
