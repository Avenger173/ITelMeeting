import configparser
import hmac
import json
import os
from pathlib import Path
import stat
import subprocess
import urllib.error
import urllib.request


def check():
    if os.geteuid() != 0:
        raise RuntimeError('Run with sudo; credentials will not be printed')
    secret_file = Path('/etc/smartmeet/ai.env')
    environment = dict(line.split('=', 1) for line in secret_file.read_text().splitlines() if '=' in line)
    signal = configparser.ConfigParser(interpolation=None)
    signal.read('/opt/smartmeet/golangSignaling/signalserver.ini')
    assert signal.getboolean('ai_services', 'enabled')
    assert hmac.compare_digest(signal.get('ai_services', 'internal_key'), environment['SMARTMEET_INTERNAL_KEY'])
    assert stat.S_IMODE(secret_file.stat().st_mode) == 0o600
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    for port, identity in ((18080, 'smartmeet-ai'), (18081, 'smartmeet-meeting')):
        with opener.open(f'http://127.0.0.1:{port}/healthz', timeout=3) as response:
            assert json.load(response)['service'] == identity
        endpoint = '/meeting-agent' if port == 18080 else '/recorders'
        request = urllib.request.Request(f'http://127.0.0.1:{port}{endpoint}', data=b'{}', headers={'Content-Type':'application/json'})
        try:
            opener.open(request, timeout=3)
        except urllib.error.HTTPError as error:
            assert error.code == 403
        else:
            raise AssertionError('Unauthenticated internal request was accepted')
    units = ('mysql', 'smartmeet-go-signal', 'smartmeet-livekit', 'smartmeet-ai', 'smartmeet-meeting')
    subprocess.run(['systemctl', 'is-active', *units], check=True, stdout=subprocess.DEVNULL)
    subprocess.run(['systemctl', 'is-enabled', 'smartmeet-ai', 'smartmeet-meeting'], check=True, stdout=subprocess.DEVNULL)
    print(json.dumps(dict(services_active=5, ai_autostart=True, internal_auth=True, unauthenticated_requests_denied=True, private_config_mode=True)))


if __name__ == '__main__':
    check()
