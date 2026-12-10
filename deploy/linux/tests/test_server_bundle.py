import copy
import importlib.util
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import zipfile


ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location('server_bundle', ROOT / 'deploy/linux/server_bundle.py')
bundle = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(bundle)
ARTIFACTS = ROOT / 'build/server-bundle-tests'
ARTIFACTS.mkdir(parents=True, exist_ok=True)


class BundleChecks(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(dir=ARTIFACTS)
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.source = self.root / 'source'
        self.source.mkdir()
        self.sfu = self.root / 'sfu.tar.gz'
        self.sfu.write_bytes(b'fixture-pinned-sfu')
        files = {**{'golangSignaling/deploy/linux/' + name: b'fixture' for name in bundle.SIGNAL_FILES},
                 **{'deploy/livekit/' + name: b'fixture' for name in bundle.SFU_FILES},
                 **{name: b'pass\n' if name.endswith('.py') else b'fixture' for name in bundle.SOURCE_FILES},
                 **{'deploy/linux/' + name: b'fixture' for name in ('backup_database.py', 'install_shared_ai.py', 'check_shared_ai.py', 'server_bundle.py', 'server-bundle.md')}}
        versions = {'server': {'version': '1.2.3', 'sha256': bundle.sha256(self.sfu)}}
        files['deploy/livekit/versions.json'] = json.dumps(versions).encode()
        for name, data in files.items():
            path = self.source / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        models = self.source / 'pythonMeetingService/models/sensevoice'
        models.mkdir(parents=True)
        hashes = {}
        for name in bundle.MODEL_FILES:
            path = models / name
            path.write_bytes(b'fixture-' + name.encode())
            hashes[name] = bundle.sha256(path)
        pin = {'archive_sha256': 'a' * 64, 'files': list(hashes)}
        (models.parent / 'manifest.json').write_text(json.dumps(pin))
        (models / 'download.json').write_text(json.dumps({'archive_sha256': pin['archive_sha256'], 'files': hashes}))
        for name in ('pythonAiService/ai_service.ini', 'golangSignaling/signalserver.ini', 'pythonMeetingService/meeting_service.ini', 'pythonAiService/private.log', 'backup.sql'):
            path = self.source / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'private-fixture-must-not-copy')

    def build(self, models=False):
        def run(command, **arguments):
            self.assertEqual(command[:2], ['go', 'build'])
            self.assertIn('-mod=readonly', command)
            self.assertIn('-buildvcs=false', command)
            for name, expected in (('GOOS', 'linux'), ('GOARCH', 'amd64'), ('CGO_ENABLED', '0'), ('GOTOOLCHAIN', 'local')):
                self.assertEqual(arguments['env'][name], expected)
            executable = Path(command[command.index('-o') + 1])
            executable.write_bytes(b'\x7fELF\x02\x01' + b'\0' * 12 + b'\x3e\x00' + b'fixture')
            return subprocess.CompletedProcess(command, 0)
        def output(command, **arguments):
            if command[:2] == ['go', 'version']:
                return 'go version go1.26.1 fixture/amd64'
            if command[1] == 'rev-parse':
                return 'b' * 40
            return b''
        with patch.object(bundle.subprocess, 'run', side_effect=run), patch.object(bundle.subprocess, 'check_output', side_effect=output):
            result = bundle.build_bundle(self.root / 'output', self.sfu, models, root=self.source)
        archive = Path(result['archive'])
        directory = archive.with_suffix('')
        return result, directory

    def rewrite_inventory(self, directory):
        manifest_path = directory / 'manifest.json'
        manifest = json.loads(manifest_path.read_text())
        for name in manifest['files']:
            path = directory / name
            manifest['files'][name] = {'bytes': path.stat().st_size, 'sha256': bundle.sha256(path)}
        manifest_path.write_text(json.dumps(manifest))
        return manifest

    def test_exact_allowlist_excludes_credentials_and_runtime_data(self):
        result, directory = self.build()
        manifest = bundle.verify_directory(directory)
        self.assertFalse(result['cloud_ready'])
        self.assertFalse(result['offline_complete'])
        self.assertFalse(manifest['source_dirty'])
        self.assertFalse(manifest['with_asr_models'])
        self.assertNotIn('private-fixture-must-not-copy', (directory / 'templates/ai.private.example.ini').read_text(encoding='utf-8'))
        with zipfile.ZipFile(directory / 'services.zip') as archive:
            self.assertEqual(set(archive.namelist()), set(bundle.SOURCE_FILES))
        with zipfile.ZipFile(result['archive']) as archive:
            self.assertFalse(any(name.endswith(('.ini', '.log', '.sql')) for name in archive.namelist() if not name.startswith('templates/')))

    def test_models_and_source_metadata_are_verified(self):
        result, directory = self.build(models=True)
        manifest = bundle.verify_directory(directory)
        self.assertTrue(manifest['with_asr_models'])
        self.assertTrue((directory / 'assets/sensevoice/LICENSE').is_file())
        (directory / 'assets/sensevoice/model.int8.onnx').write_bytes(b'bad model')
        self.rewrite_inventory(directory)
        with self.assertRaisesRegex(ValueError, 'ASR model checksum'):
            bundle.verify_directory(directory)

    def test_bad_download_provenance_and_sfu_fail_build(self):
        metadata = self.source / 'pythonMeetingService/models/sensevoice/download.json'
        contents = json.loads(metadata.read_text())
        contents['archive_sha256'] = 'f' * 64
        metadata.write_text(json.dumps(contents))
        with self.assertRaisesRegex(ValueError, 'ASR download metadata'):
            self.build(models=True)
        self.sfu.write_bytes(b'bad SFU')
        with self.assertRaisesRegex(ValueError, 'pinned release'):
            self.build()

    def test_bad_go_header_is_rejected(self):
        result, directory = self.build()
        (directory / 'signal/signalserver').write_bytes(b'not ELF')
        self.rewrite_inventory(directory)
        with self.assertRaisesRegex(ValueError, 'Linux amd64'):
            bundle.verify_directory(directory)

    def test_incomplete_installer_checksums_rejected(self):
        result, directory = self.build()
        (directory / 'signal/SHA256SUMS').write_text(bundle.sha256(directory / 'signal/signalserver') + '  signalserver\n')
        self.rewrite_inventory(directory)
        with self.assertRaisesRegex(ValueError, 'Incomplete signal'):
            bundle.verify_directory(directory)

    def test_payload_corruption_extra_file_and_false_ready_rejected(self):
        result, directory = self.build()
        source = directory / 'operations/install_shared_ai.py'
        source.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'checksum'):
            bundle.verify_directory(directory)
        self.rewrite_inventory(directory)
        extra = directory / 'signal/signalserver.ini'
        extra.write_text('private')
        with self.assertRaisesRegex(ValueError, 'Unexpected file'):
            bundle.verify_directory(directory)
        extra.unlink()
        manifest = self.rewrite_inventory(directory)
        for flag in ('cloud_ready', 'offline_complete'):
            modified = copy.deepcopy(manifest)
            modified[flag] = True
            with self.subTest(flag=flag), self.assertRaises(ValueError):
                bundle.validate_manifest(modified)

    def test_service_source_zip_requires_complete_safe_source(self):
        result, directory = self.build()
        source = directory / 'services.zip'
        with zipfile.ZipFile(source, 'w') as archive:
            archive.writestr('pythonAiService/main.py', 'pass')
        self.rewrite_inventory(directory)
        with self.assertRaisesRegex(ValueError, 'exact allowed source'):
            bundle.verify_directory(directory)

    def test_template_cannot_contain_key_or_enable_client_vision(self):
        result, directory = self.build()
        template = directory / 'templates/ai.private.example.ini'
        original = template.read_text(encoding='utf-8')
        template.write_text(original.replace('api_key=\n', 'api_key=fixture-credential\n'), encoding='utf-8')
        self.rewrite_inventory(directory)
        with self.assertRaisesRegex(ValueError, 'blank server-only'):
            bundle.verify_directory(directory)

    def test_extract_verifies_then_sets_executable_without_installing(self):
        result, directory = self.build(models=True)
        target = self.root / 'extracted'
        with patch.object(bundle.subprocess, 'run', side_effect=AssertionError('Must not execute anything')):
            manifest = bundle.extract_verified(Path(result['archive']), result['sha256'], target)
        self.assertTrue(manifest['with_asr_models'])
        self.assertEqual(bundle.sha256(target / 'signal/signalserver'), bundle.sha256(directory / 'signal/signalserver'))
        if os.name != 'nt':
            self.assertEqual(stat.S_IMODE((target / 'signal/signalserver').stat().st_mode), 0o755)

    def test_bad_archive_hash_and_existing_destination_do_not_write(self):
        result, directory = self.build()
        archive = Path(result['archive'])
        target = self.root / 'new'
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            bundle.extract_verified(archive, 'f' * 64, target)
        self.assertFalse(target.exists())
        target.mkdir()
        marker = target / 'existing'
        marker.write_text('preserve')
        with self.assertRaisesRegex(ValueError, 'must not exist'):
            bundle.extract_verified(archive, result['sha256'], target)
        self.assertEqual(marker.read_text(), 'preserve')

    def test_paths_and_link_zip_entries_rejected_before_extract(self):
        for name in ('../escape', '/absolute', 'C:/escape', 'valid\\escape', 'one//two', './entry', 'one/../two', 'entry.', 'entry\x01'):
            with self.subTest(name=name), self.assertRaises(ValueError):
                bundle.safe_name(name)
        archive_path = self.root / 'unsafe.zip'
        entry = zipfile.ZipInfo('manifest.json')
        entry.create_system = 3
        entry.external_attr = (stat.S_IFLNK | 0o777) << 16
        with zipfile.ZipFile(archive_path, 'w') as archive:
            archive.writestr(entry, 'target')
        target = self.root / 'extract-unsafe'
        with self.assertRaisesRegex(ValueError, 'Unsafe archive'):
            bundle.extract_verified(archive_path, bundle.sha256(archive_path), target)
        self.assertFalse(target.exists())

    def test_duplicate_and_unknown_zip_entries_rejected(self):
        result, directory = self.build()
        archive_path = self.root / 'duplicate.zip'
        with zipfile.ZipFile(result['archive']) as original, zipfile.ZipFile(archive_path, 'w') as modified:
            for entry in original.infolist():
                modified.writestr(entry, original.read(entry))
            modified.writestr('MANIFEST.JSON', '{}')
        with self.assertRaisesRegex(ValueError, 'Duplicate'):
            bundle.extract_verified(archive_path, bundle.sha256(archive_path), self.root / 'dup-target')
        with zipfile.ZipFile(result['archive']) as original, zipfile.ZipFile(archive_path, 'w') as modified:
            for entry in original.infolist():
                modified.writestr(entry, original.read(entry))
            modified.writestr('ai_service.ini', 'private-fixture')
        with self.assertRaisesRegex(ValueError, 'does not match manifest'):
            bundle.extract_verified(archive_path, bundle.sha256(archive_path), self.root / 'extra-target')

    def test_directory_hardlink_is_rejected(self):
        result, directory = self.build()
        try:
            os.link(directory / 'README.md', self.root / 'shared-readme')
        except OSError:
            self.skipTest('Hardlinks not available')
        with self.assertRaisesRegex(ValueError, 'ordinary file'):
            bundle.verify_directory(directory)

    def test_host_preflight_never_installs_or_restarts(self):
        with patch.object(bundle.subprocess, 'run', side_effect=AssertionError('Read-only preflight')), \
                patch.object(bundle.shutil, 'which', return_value=None):
            report = bundle.host_report()
        self.assertTrue(report['read_only'])
        self.assertFalse(report['services_restarted'])
        self.assertFalse(report['database_imported'])
        self.assertFalse(any(report['commands_present'].values()))


if __name__ == '__main__':
    unittest.main()
