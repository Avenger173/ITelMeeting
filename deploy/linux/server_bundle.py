import argparse
import ast
import configparser
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shutil
import stat
import subprocess
import sys
import zipfile


ROOT = next((parent for parent in Path(__file__).resolve().parents if (parent / 'golangSignaling/go.mod').is_file()),
            Path(__file__).resolve().parent)
SIGNAL_FILES = ('install_local.py', 'smartmeet-go-signal.service', 'deploy_recorder.py')
SFU_FILES = ('install_local.py', 'smartmeet-livekit.service', 'versions.json', 'wait_for_address.py',
             'configure_signaling.py', 'enable_admission.py')
AI_FILES = ('main.py', 'answer_validation.py', 'llm_options.py', 'meeting_agent.py', 'meeting_records.py',
            'stage_summary.py', 'requirements.txt', 'project_facts.md', 'README.md')
SPEECH_FILES = ('main.py', 'settings.py', 'speech.py', 'recorder.py', 'recorder_manager.py', 'vad.py',
                'download_vad.py', 'requirements.txt', 'requirements-recorder.txt', 'README.md', 'models/SILERO_VAD_LICENSE.txt')
MODEL_FILES = ('model.int8.onnx', 'tokens.txt', 'LICENSE', 'README.md')
SOURCE_FILES = tuple('pythonAiService/' + name for name in AI_FILES) + tuple('pythonMeetingService/' + name for name in SPEECH_FILES)
MODEL_PATHS = {'assets/sensevoice/' + name for name in (*MODEL_FILES, 'checksums.json', 'download.json', 'source.json')}
MAX_FILE = 320 * 1024 * 1024
MAX_TOTAL = 800 * 1024 * 1024


def sha256(path):
    with path.open('rb') as stream:
        return stream_hash(stream)


def stream_hash(stream):
    digest = hashlib.sha256()
    while chunk := stream.read(1024 * 1024):
        digest.update(chunk)
    return digest.hexdigest()


def safe_name(name):
    path = PurePosixPath(name)
    if (not name or len(name) > 240 or any(ord(character) < 32 for character in name) or '\\' in name or ':' in name or path.is_absolute()
            or any(part in ('', '.', '..') or part.endswith((' ', '.')) for part in name.split('/'))):
        raise ValueError('Unsafe bundle path')
    return name


def source_members(source):
    with zipfile.ZipFile(source) as archive:
        entries = archive.infolist()
        if len(entries) != len(SOURCE_FILES) or {entry.filename for entry in entries} != set(SOURCE_FILES):
            raise ValueError('Service source ZIP is not the exact allowed source set')
        for entry in entries:
            if not 0 < entry.file_size <= 4 * 1024 * 1024 or stat.S_ISLNK(entry.external_attr >> 16):
                raise ValueError('Unsafe service source entry')
            content = archive.read(entry)
            if entry.filename.endswith('.py'):
                ast.parse(content.decode('utf-8-sig'), filename=entry.filename)


def catalogue(with_models, server_archive):
    fixed = {'server_bundle.py', 'services.zip', 'README.md', 'templates/ai.private.example.ini',
             'signal/signalserver', 'signal/SHA256SUMS', 'operations/backup_database.py',
             'operations/install_shared_ai.py', 'operations/check_shared_ai.py', 'livekit/' + server_archive}
    fixed.update('signal/' + name for name in SIGNAL_FILES)
    fixed.update('livekit/' + name for name in SFU_FILES)
    if with_models:
        fixed.update(MODEL_PATHS)
    return fixed


def validate_manifest(manifest):
    if (not isinstance(manifest, dict) or manifest.get('format') != 1 or manifest.get('kind') != 'smartmeet-server-preparation'
            or manifest.get('cloud_ready') is not False or manifest.get('offline_complete') is not False
            or type(manifest.get('with_asr_models')) is not bool):
        raise ValueError('Unsupported bundle manifest or misleading readiness flags')
    version = manifest.get('livekit_version', '')
    if not isinstance(version, str) or not re.fullmatch(r'\d+\.\d+\.\d+', version):
        raise ValueError('Invalid pinned SFU version')
    archive_name = f'livekit_{version}_linux_amd64.tar.gz'
    expected = catalogue(manifest['with_asr_models'], archive_name)
    files = manifest.get('files', {})
    if not isinstance(files, dict) or set(files) != expected:
        raise ValueError('Missing or unexpected bundle files')
    for name, metadata in files.items():
        safe_name(name)
        if (not isinstance(metadata, dict) or type(metadata.get('bytes')) is not int
                or not 0 < metadata['bytes'] <= MAX_FILE or not isinstance(metadata.get('sha256'), str)
                or not re.fullmatch(r'[0-9a-f]{64}', metadata['sha256'])):
            raise ValueError('Invalid file inventory')
    if sum(entry['bytes'] for entry in files.values()) > MAX_TOTAL:
        raise ValueError('Bundle exceeds its size limit')
    return manifest


def is_link(path):
    return path.is_symlink() or bool(getattr(path.lstat(), 'st_file_attributes', 0) & 0x400)


def regular_file(path):
    if is_link(path) or not path.is_file() or path.stat().st_nlink != 1:
        raise ValueError('Expected an ordinary file, not a link')


def verify_components(directory, manifest):
    source_members(directory / 'services.zip')
    template = configparser.ConfigParser(interpolation=None)
    template.read(directory / 'templates/ai.private.example.ini', encoding='utf-8')
    if (template.get('llm', 'api_key', fallback='missing') != ''
            or template.get('llm', 'base_url', fallback='') != 'FILL_ON_SERVER'
            or template.get('llm', 'model', fallback='') != 'FILL_ON_SERVER'
            or template.getboolean('segment', 'enabled', fallback=True)
            or template.getboolean('detect', 'enabled', fallback=True)
            or template.get('meeting_agent', 'backend_url', fallback='') != 'http://127.0.0.1:9001'):
        raise ValueError('Expected a blank server-only private configuration template')
    with (directory / 'signal/signalserver').open('rb') as binary:
        header = binary.read(20)
    if header[:6] != b'\x7fELF\x02\x01' or header[18:20] != b'\x3e\x00':
        raise ValueError('Expected a Linux amd64 Go executable')
    versions = json.loads((directory / 'livekit/versions.json').read_text(encoding='utf-8'))
    server = versions['server']
    if server['version'] != manifest['livekit_version']:
        raise ValueError('Pinned SFU version mismatch')
    archive = directory / 'livekit' / f"livekit_{server['version']}_linux_amd64.tar.gz"
    if sha256(archive) != server['sha256']:
        raise ValueError('Pinned SFU archive checksum mismatch')
    sums = {}
    for line in (directory / 'signal/SHA256SUMS').read_text(encoding='ascii').splitlines():
        digest, name = line.split('  ', 1)
        if name in sums or name not in ('signalserver', 'install_local.py', 'smartmeet-go-signal.service'):
            raise ValueError('Invalid signal deployment checksum file')
        sums[name] = digest
    if set(sums) != {'signalserver', 'install_local.py', 'smartmeet-go-signal.service'}:
        raise ValueError('Incomplete signal deployment checksums')
    if any(sha256(directory / 'signal' / name) != digest for name, digest in sums.items()):
        raise ValueError('Signal deployment checksum mismatch')
    if manifest['with_asr_models']:
        checksums = json.loads((directory / 'assets/sensevoice/checksums.json').read_text(encoding='utf-8'))
        download = json.loads((directory / 'assets/sensevoice/download.json').read_text(encoding='utf-8'))
        source = json.loads((directory / 'assets/sensevoice/source.json').read_text(encoding='utf-8'))
        if (download.get('archive_sha256') != source['archive_sha256']
                or set(download.get('files', {})) != set(source['files'])
                or any(download['files'].get(name) != digest for name, digest in checksums.items())):
            raise ValueError('ASR model provenance metadata mismatch')
        if set(checksums) != set(MODEL_FILES):
            raise ValueError('Incomplete ASR model checksum file')
        if any(sha256(directory / 'assets/sensevoice' / name) != digest for name, digest in checksums.items()):
            raise ValueError('ASR model checksum mismatch')


def verify_directory(directory):
    directory = Path(directory).absolute()
    if is_link(directory) or not directory.is_dir():
        raise ValueError('Bundle must be an ordinary directory')
    regular_file(directory / 'manifest.json')
    if (directory / 'manifest.json').stat().st_size > 65536:
        raise ValueError('Manifest exceeds its size limit')
    manifest = validate_manifest(json.loads((directory / 'manifest.json').read_text(encoding='utf-8')))
    actual = set()
    for path in directory.rglob('*'):
        if is_link(path):
            raise ValueError('Links are not permitted in the bundle')
        if path.is_dir():
            continue
        regular_file(path)
        actual.add(path.relative_to(directory).as_posix())
    if actual != set(manifest['files']) | {'manifest.json'}:
        raise ValueError('Unexpected file or private data in bundle directory')
    for name, metadata in manifest['files'].items():
        path = directory / name
        if path.stat().st_size != metadata['bytes'] or sha256(path) != metadata['sha256']:
            raise ValueError('Bundle payload checksum mismatch: ' + name)
    verify_components(directory, manifest)
    return manifest


def extract_verified(archive_path, digest, destination):
    regular_file(archive_path)
    if not re.fullmatch(r'[0-9a-f]{64}', digest) or sha256(archive_path) != digest:
        raise ValueError('Archive checksum mismatch; nothing extracted')
    destination = destination.absolute()
    if destination.exists() or destination.is_symlink():
        raise ValueError('Extraction destination must not exist')
    if any(is_link(parent) for parent in destination.parents if parent.exists()):
        raise ValueError('Extraction parent must not be a link')
    with zipfile.ZipFile(archive_path) as archive:
        entries = archive.infolist()
        names = [safe_name(entry.filename) for entry in entries]
        if len(names) > 100 or len({name.casefold() for name in names}) != len(names) or 'manifest.json' not in names:
            raise ValueError('Duplicate, incomplete or excessive archive entries')
        if any(entry.flag_bits & 1 or entry.is_dir() or stat.S_IFMT(entry.external_attr >> 16) not in (0, stat.S_IFREG)
               or not 0 < entry.file_size <= MAX_FILE for entry in entries):
            raise ValueError('Unsafe archive entry')
        if sum(entry.file_size for entry in entries) > MAX_TOTAL or archive.getinfo('manifest.json').file_size > 65536:
            raise ValueError('Archive size limit exceeded')
        manifest = validate_manifest(json.loads(archive.read('manifest.json')))
        if set(names) != set(manifest['files']) | {'manifest.json'}:
            raise ValueError('Archive does not match manifest')
        for name, metadata in manifest['files'].items():
            if archive.getinfo(name).file_size != metadata['bytes']:
                raise ValueError('Archive size mismatch')
            with archive.open(name) as incoming:
                if stream_hash(incoming) != metadata['sha256']:
                    raise ValueError('Archive payload checksum mismatch')
        destination.mkdir(parents=True)
        for entry in entries:
            target = destination / entry.filename
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(entry) as incoming, target.open('xb') as output:
                shutil.copyfileobj(incoming, output, 1024 * 1024)
            target.chmod(0o755 if entry.filename == 'signal/signalserver' else 0o644)
    return verify_directory(destination)


def host_report():
    release = {}
    path = Path('/etc/os-release')
    if path.is_file():
        release = dict(line.split('=', 1) for line in path.read_text(encoding='utf-8').splitlines() if '=' in line)
    compatible = (sys.platform == 'linux' and platform.machine() == 'x86_64'
                  and release.get('ID', '').strip('"') == 'ubuntu' and release.get('VERSION_ID', '').strip('"') == '22.04'
                  and sys.version_info >= (3, 10))
    return {'platform_supported': compatible, 'architecture': platform.machine(),
            'commands_present': {name: bool(shutil.which(name)) for name in ('systemctl', 'apt-get', 'mysql', 'mysqldump')},
            'read_only': True, 'services_restarted': False, 'database_imported': False}


def copy_source(source, destination):
    regular_file(source)
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination)


def build_bundle(output_root, livekit_archive, with_models=False, root=ROOT):
    output_root = Path(output_root).resolve()
    output_root.mkdir(parents=True, exist_ok=True)
    identifier = 'smartmeet-server-' + datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%S%fZ')
    directory = output_root / identifier
    directory.mkdir()
    work = output_root / (identifier + '-work')
    work.mkdir()
    environment = os.environ.copy()
    temporary = work / 'temp'
    temporary.mkdir()
    environment.update(GOOS='linux', GOARCH='amd64', CGO_ENABLED='0', GOTOOLCHAIN='local',
                       GOCACHE=str(root / 'build/go-cache'), GOMODCACHE=str(root / 'build/go-module-cache'),
                       GOTMPDIR=str(temporary), TEMP=str(temporary), TMP=str(temporary))
    binary = directory / 'signal/signalserver'
    binary.parent.mkdir()
    with (work / 'go-build.log').open('wb') as log:
        result = subprocess.run(['go', 'build', '-mod=readonly', '-trimpath', '-buildvcs=false', '-o', str(binary), './cmd/signalserver'],
                                cwd=root / 'golangSignaling', env=environment, stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError('Go build failed; inspect ' + str(work / 'go-build.log'))
    for name in SIGNAL_FILES:
        copy_source(root / 'golangSignaling/deploy/linux' / name, directory / 'signal' / name)
    (directory / 'signal/SHA256SUMS').write_text(''.join(sha256(directory / 'signal' / name) + '  ' + name + '\n'
                                                          for name in ('signalserver', 'install_local.py', 'smartmeet-go-signal.service')), encoding='ascii')
    for name in SFU_FILES:
        copy_source(root / 'deploy/livekit' / name, directory / 'livekit' / name)
    versions = json.loads((root / 'deploy/livekit/versions.json').read_text(encoding='utf-8'))
    version = versions['server']['version']
    archive_name = f'livekit_{version}_linux_amd64.tar.gz'
    if sha256(livekit_archive) != versions['server']['sha256']:
        raise ValueError('The supplied SFU archive does not match the pinned release')
    copy_source(livekit_archive, directory / 'livekit' / archive_name)
    for name in ('backup_database.py', 'install_shared_ai.py', 'check_shared_ai.py'):
        copy_source(root / 'deploy/linux' / name, directory / 'operations' / name)
    copy_source(root / 'deploy/linux/server_bundle.py', directory / 'server_bundle.py')
    copy_source(root / 'deploy/linux/server-bundle.md', directory / 'README.md')
    template = directory / 'templates/ai.private.example.ini'
    template.parent.mkdir()
    template.write_text('[assistant]\nname=会议助手\nprovider_mode=auto\n\n[llm]\nenabled=true\n'
                        'base_url=FILL_ON_SERVER\napi_key=\nmodel=FILL_ON_SERVER\nthinking_enabled=false\n'
                        'timeout_ms=180000\nmax_tokens=1600\n\n[segment]\nenabled=false\n\n[detect]\nenabled=false\n\n'
                        '[meeting_agent]\nbackend_url=http://127.0.0.1:9001\n', encoding='utf-8')
    with zipfile.ZipFile(directory / 'services.zip', 'x', zipfile.ZIP_DEFLATED) as archive:
        for name in SOURCE_FILES:
            regular_file(root / name)
            archive.write(root / name, name)
    if with_models:
        models = root / 'pythonMeetingService/models/sensevoice'
        metadata = json.loads((models / 'download.json').read_text(encoding='utf-8'))
        pin = json.loads((root / 'pythonMeetingService/models/manifest.json').read_text(encoding='utf-8'))
        if metadata.get('archive_sha256') != pin['archive_sha256'] or set(metadata.get('files', {})) != set(pin['files']):
            raise ValueError('ASR download metadata does not match the pinned source')
        hashes = {}
        for name in MODEL_FILES:
            if sha256(models / name) != metadata['files'][name]:
                raise ValueError('ASR model does not match its verified download metadata')
            copy_source(models / name, directory / 'assets/sensevoice' / name)
            hashes[name] = metadata['files'][name]
        copy_source(models / 'download.json', directory / 'assets/sensevoice/download.json')
        copy_source(root / 'pythonMeetingService/models/manifest.json', directory / 'assets/sensevoice/source.json')
        (directory / 'assets/sensevoice/checksums.json').write_text(json.dumps(hashes, indent=2), encoding='utf-8')
    revision = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=root, text=True).strip()
    dirty = bool(subprocess.check_output(['git', 'status', '--porcelain'], cwd=root))
    toolchain = subprocess.check_output(['go', 'version'], text=True, env=environment).strip()
    manifest = dict(format=1, kind='smartmeet-server-preparation', git_revision=revision, source_dirty=dirty,
                    cloud_ready=False, offline_complete=False, with_asr_models=with_models,
                    livekit_version=version, go_toolchain=toolchain,
                    files={path.relative_to(directory).as_posix(): {'bytes': path.stat().st_size, 'sha256': sha256(path)}
                           for path in sorted(directory.rglob('*')) if path.is_file()})
    (directory / 'manifest.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding='utf-8')
    verify_directory(directory)
    archive_path = output_root / (identifier + '.zip')
    pending = archive_path.with_suffix('.zip.partial')
    with zipfile.ZipFile(pending, 'x', zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for path in sorted(directory.rglob('*')):
            if path.is_file():
                archive.write(path, path.relative_to(directory).as_posix())
    digest = sha256(pending)
    pending.rename(archive_path)
    archive_path.with_suffix('.zip.sha256').write_text(digest + '  ' + archive_path.name + '\n', encoding='ascii')
    copy_source(root / 'deploy/linux/server_bundle.py', output_root / (identifier + '-verify.py'))
    return dict(archive=str(archive_path), sha256=digest, files=len(manifest['files']), with_asr_models=with_models,
                cloud_ready=False, offline_complete=False)


def main():
    parser = argparse.ArgumentParser(description='Build/verify a secret-free server preparation bundle; never installs services')
    commands = parser.add_subparsers(dest='operation', required=True)
    build = commands.add_parser('build')
    build.add_argument('--output-root', type=Path, default=ROOT / 'build/server-packages')
    build.add_argument('--livekit-archive', type=Path, required=True)
    build.add_argument('--with-asr-models', action='store_true')
    verify = commands.add_parser('verify')
    verify.add_argument('--directory', type=Path, required=True)
    verify.add_argument('--check-host', action='store_true')
    extract = commands.add_parser('extract')
    extract.add_argument('--archive', type=Path, required=True)
    extract.add_argument('--sha256', required=True)
    extract.add_argument('--to', type=Path, required=True)
    options = parser.parse_args()
    if options.operation == 'build':
        if not (ROOT / 'golangSignaling/go.mod').is_file():
            parser.error('Building requires the source checkout; detached copies only verify or extract')
        result = build_bundle(options.output_root, options.livekit_archive, options.with_asr_models)
    else:
        manifest = (verify_directory(options.directory) if options.operation == 'verify'
                    else extract_verified(options.archive, options.sha256, options.to))
        result = dict(verified=True, files=len(manifest['files']), cloud_ready=False, offline_complete=False,
                      installs_executed=False, private_data_included=False)
        if options.operation == 'verify' and options.check_host:
            result['host'] = host_report()
            if not result['host']['platform_supported']:
                print(json.dumps(result, ensure_ascii=False))
                return 2
    print(json.dumps(result, ensure_ascii=False))
    return 0


if __name__ == '__main__':
    sys.exit(main())
