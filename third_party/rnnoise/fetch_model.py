import argparse
import hashlib
import os
from pathlib import Path
import shutil
import tarfile
import tempfile
import urllib.request


ROOT = Path(__file__).resolve().parent
ARCHIVE_SHA256 = '0a8755f8e2d834eff6a54714ecc7d75f9932e845df35f8b59bc52a7cfe6e8b37'
FILES = {
    'rnnoise_data.c':'d6021b7697677c4d2274c912975e143765552b0e6f25500aa660fdb4a9849be5',
    'rnnoise_data.h':'09ff880bddd0fc74a2ae0e5ec6c8d65714031b08d0c3f672493acd9e189c5855',
    'rnnoise_data_little.c':'eea1aa6fd8726d161876508a6f7d79022bf6ec82508660b4c1ac27c4f9b76c04',
    'rnnoise_data_little.h':'09ff880bddd0fc74a2ae0e5ec6c8d65714031b08d0c3f672493acd9e189c5855',
}


def digest(path):
    checksum = hashlib.sha256()
    with path.open('rb') as incoming:
        while chunk := incoming.read(1024*1024):
            checksum.update(chunk)
    return checksum.hexdigest()


def run(verify_download):
    if (ROOT/'model_version').read_text().strip()!=ARCHIVE_SHA256:
        raise RuntimeError('RNNoise model version differs from the pinned manifest')
    present = []
    for name,expected in FILES.items():
        path = ROOT/'src'/name
        if path.exists():
            if digest(path)!=expected:
                raise RuntimeError('Refusing to overwrite an unrecognized local model file: '+name)
            present.append(name)
    if len(present)==len(FILES) and not verify_download:
        print('RNNoise model files are present and SHA256-verified.')
        return
    cache = ROOT.parents[1]/'build'/'rnnoise'
    cache.mkdir(parents=True,exist_ok=True)
    archive = cache/('rnnoise_data-'+ARCHIVE_SHA256+'.tar.gz')
    if not archive.is_file() or digest(archive)!=ARCHIVE_SHA256:
        url = 'https://media.xiph.org/rnnoise/models/'+archive.name
        with tempfile.NamedTemporaryFile(dir=cache,delete=False) as temporary:
            staged = Path(temporary.name)
            try:
                with urllib.request.urlopen(url,timeout=60) as response:
                    count = 0
                    while chunk := response.read(1024*1024):
                        count += len(chunk)
                        if count>128*1024*1024:
                            raise RuntimeError('Model archive exceeds size limit')
                        temporary.write(chunk)
                temporary.close()
                if digest(staged)!=ARCHIVE_SHA256:
                    raise RuntimeError('Official model archive SHA256 mismatch')
                os.replace(staged,archive)
            finally:
                temporary.close()
                staged.unlink(missing_ok=True)
    with tarfile.open(archive,'r:gz') as bundle, tempfile.TemporaryDirectory(dir=cache) as directory:
        extracted = Path(directory)
        for name,expected in FILES.items():
            members = [member for member in bundle.getmembers() if member.name.lstrip('./')=='src/'+name]
            if len(members)!=1 or not members[0].isfile() or members[0].size>100*1024*1024:
                raise RuntimeError('Model archive member is missing or invalid: '+name)
            with bundle.extractfile(members[0]) as incoming, (extracted/name).open('wb') as output:
                shutil.copyfileobj(incoming,output)
            if digest(extracted/name)!=expected:
                raise RuntimeError('Model source SHA256 mismatch: '+name)
        if not verify_download:
            for name in FILES:
                if name not in present:
                    os.replace(extracted/name,ROOT/'src'/name)
    print('Official RNNoise archive and all model sources SHA256-verified.' if verify_download else 'RNNoise model sources installed and SHA256-verified.')


if __name__=='__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--verify-download',action='store_true')
    run(parser.parse_args().verify_download)
