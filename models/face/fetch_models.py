import hashlib
import json
from pathlib import Path
import tempfile
import urllib.request


def prepare(directory=None):
    destination = Path(directory or Path(__file__).resolve().parent)
    destination.mkdir(parents=True, exist_ok=True)
    manifest = json.loads(Path(__file__).with_name('manifest.json').read_text(encoding='utf-8'))
    for name, expected in manifest['files'].items():
        target = destination / name
        if target.exists():
            if target.is_symlink() or target.stat().st_size != expected['bytes'] or hashlib.sha256(target.read_bytes()).hexdigest() != expected['sha256']:
                raise ValueError('Existing model resource differs; preserved: ' + name)
            continue
        with tempfile.TemporaryDirectory(prefix='.face-download-', dir=destination) as temporary:
            staged = Path(temporary) / name
            request = urllib.request.Request(expected['url'], headers={'User-Agent': 'SmartMeet-Face-Setup/1'})
            with urllib.request.urlopen(request, timeout=30) as response, staged.open('wb') as output:
                total = 0
                while chunk := response.read(65536):
                    total += len(chunk)
                    if total > expected['bytes']:
                        raise ValueError('Resource exceeds pinned size: ' + name)
                    output.write(chunk)
            if total != expected['bytes'] or hashlib.sha256(staged.read_bytes()).hexdigest() != expected['sha256']:
                raise ValueError('Resource checksum mismatch: ' + name)
            staged.rename(target)
    print('Face model resources verified; no camera, service or API was started.')


if __name__ == '__main__':
    prepare()
