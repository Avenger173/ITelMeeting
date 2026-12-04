import argparse
from pathlib import Path
import shutil
import tempfile
import urllib.request

from settings import ROOT, load_settings
from speech import SpeechError
from vad import MODEL_BYTES, MODEL_URL, verify_model


def download_vad(config_path=None):
    destination = load_settings(config_path).vad_model
    if destination.exists():
        verify_model(destination)
        print('VAD model already verified: '+str(destination),flush=True)
        return destination
    destination.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.vad-download-',dir=destination.parent) as temporary:
        staged = Path(temporary)/'silero_vad.onnx'
        request = urllib.request.Request(MODEL_URL,headers={'User-Agent':'SmartMeet-VAD-Setup/0.1'})
        with urllib.request.urlopen(request,timeout=60) as response, staged.open('wb') as output:
            total = 0
            while chunk := response.read(65536):
                total += len(chunk)
                if total > MODEL_BYTES:
                    raise SpeechError('vad_model_invalid')
                output.write(chunk)
        verify_model(staged)
        if destination.exists():
            verify_model(destination)
        else:
            staged.rename(destination)
    license_path = ROOT/'models'/'SILERO_VAD_LICENSE.txt'
    if license_path.is_file() and license_path.parent != destination.parent:
        shutil.copy2(license_path,destination.parent/license_path.name)
    print('VAD model verified: '+str(destination),flush=True)
    return destination


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--config')
    options = parser.parse_args()
    download_vad(options.config)
