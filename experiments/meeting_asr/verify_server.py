import base64
import configparser
import hashlib
import hmac
import json
from pathlib import Path
import re
import subprocess
import time
import urllib.request


def token(configuration, grant):
    now = int(time.time())
    encode = lambda value: base64.urlsafe_b64encode(value).rstrip(b'=')
    header = encode(json.dumps(dict(alg='HS256',typ='JWT')).encode())
    payload = encode(json.dumps(dict(iss=configuration['api_key'],iat=now,nbf=now-5,exp=now+60,video=grant)).encode())
    message = header+b'.'+payload
    return (message+b'.'+encode(hmac.new(configuration['api_secret'].encode(),message,hashlib.sha256).digest())).decode()


def api(configuration, method, grant, payload):
    address = configuration['upstream_url'].rstrip('/')+'/twirp/livekit.RoomService/'+method
    request = urllib.request.Request(address,data=json.dumps(payload).encode(),
                headers={'Authorization':'Bearer '+token(configuration,grant),'Content-Type':'application/json'})
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request,timeout=5) as response:
        return json.load(response)


def run():
    configuration = configparser.ConfigParser(interpolation=None)
    configuration.read('/opt/smartmeet/golangSignaling/signalserver.ini')
    rtc = configuration['rtc']
    assert rtc.getboolean('recorder_enabled') and rtc.getboolean('admission_enabled')
    assert rtc['upstream_url'] == 'http://127.0.0.1:7885'
    assert Path('/opt/smartmeet/golangSignaling/signalserver.ini').stat().st_mode & 0o007 == 0
    rooms = api(rtc,'ListRooms',dict(roomList=True),{}).get('rooms',[])
    checked = 0
    for room in rooms:
        name = room['name']
        if not re.fullmatch(r'(?:recorder|manager|ui)_smoke_[0-9a-f]{8}',name):
            continue
        participants = api(rtc,'ListParticipants',dict(roomAdmin=True,room=name),dict(room=name)).get('participants',[])
        assert all(not participant['identity'].startswith('__sm_recorder_') for participant in participants), 'Stopped test recorder remains in SFU'
        checked += 1
    for service in ('mysql','smartmeet-go-signal','smartmeet-livekit'):
        assert subprocess.check_output(['systemctl','is-active',service],text=True).strip() == 'active'
        assert subprocess.check_output(['systemctl','is-enabled',service],text=True).strip() == 'enabled'
    print(json.dumps(dict(recorder_enabled=True,private_upstream_preserved=True,checked_test_rooms=checked,
                          test_recorders_remaining=0,services_enabled_and_active=True)))
    subprocess.run(['python3','/home/user/smartmeet-deploy/cleanup_rtc_smoke.py'],check=True)


if __name__ == '__main__':
    run()
