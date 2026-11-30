import argparse
import hashlib
import json
from pathlib import Path
import shutil
import tarfile
import tempfile
import urllib.request

from settings import ROOT, load_settings


def file_sha256(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def download_model(config_path=None):
    manifest = json.loads((ROOT / 'models' / 'manifest.json').read_text(encoding='utf-8'))
    destination = load_settings(config_path).model_dir
    metadata = destination / 'download.json'
    if destination.exists():
        if metadata.is_file():
            previous = json.loads(metadata.read_text(encoding='utf-8'))
            if (previous.get('archive_sha256') == manifest['archive_sha256']
                    and all((destination / name).is_file() and file_sha256(destination / name) == digest
                            for name, digest in previous.get('files', {}).items())
                    and set(previous.get('files', {})) == set(manifest['files'])):
                print('Model already verified: '+str(destination), flush=True)
                return destination
        raise RuntimeError('Existing model directory is unverified; preserved. Select a different model_dir.')
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.sensevoice-download-', dir=destination.parent) as temporary:
        staging = Path(temporary)
        archive = staging / 'model.tar.bz2'
        request = urllib.request.Request(manifest['archive_url'], headers={'User-Agent': 'SmartMeet-ASR-Setup/0.1'})
        print('Downloading verified official model to '+str(destination), flush=True)
        with urllib.request.urlopen(request, timeout=60) as response, archive.open('wb') as output:
            downloaded = 0
            progress = 0
            while chunk := response.read(1024*1024):
                downloaded += len(chunk)
                if downloaded > manifest['archive_bytes']:
                    raise RuntimeError('Model archive exceeds its declared size')
                output.write(chunk)
                if downloaded // (20*1024*1024) > progress:
                    progress = downloaded // (20*1024*1024)
                    print('Downloaded %d MiB' % (downloaded // (1024*1024)), flush=True)
        if downloaded != manifest['archive_bytes'] or file_sha256(archive) != manifest['archive_sha256']:
            raise RuntimeError('Model archive checksum mismatch; nothing installed')
        extracted = staging / 'verified'
        extracted.mkdir()
        expected = set(manifest['files'])
        extracted_files = {}
        with tarfile.open(archive, mode='r|bz2') as bundle:
            for entry in bundle:
                if not entry.name.startswith(manifest['archive_prefix']):
                    continue
                name = entry.name[len(manifest['archive_prefix']):]
                if name not in expected:
                    continue
                if name in extracted_files or not entry.isfile() or not 0 < entry.size <= 300*1024*1024:
                    raise RuntimeError('Unexpected model archive entry')
                target = extracted / name
                target.parent.mkdir(parents=True, exist_ok=True)
                with bundle.extractfile(entry) as source, target.open('wb') as output:
                    shutil.copyfileobj(source, output, length=1024*1024)
                extracted_files[name] = file_sha256(target)
        if set(extracted_files) != expected:
            raise RuntimeError('The model archive is incomplete')
        (extracted / 'download.json').write_text(json.dumps(dict(archive_sha256=manifest['archive_sha256'], files=extracted_files), indent=2), encoding='utf-8')
        extracted.rename(destination)
    print('Model verified and installed: '+str(destination), flush=True)
    return destination


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--config')
    arguments = parser.parse_args()
    download_model(arguments.config)
