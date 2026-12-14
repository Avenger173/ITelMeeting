import importlib.util
import json
from pathlib import Path
import tempfile
import unittest


SPEC = importlib.util.spec_from_file_location("package_client", Path(__file__).resolve().parents[1] / "package_client.py")
package = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(package)


class PackageTest(unittest.TestCase):
    def test_host_cannot_inject_urls_or_configuration(self):
        for value in ("ws://localhost", "user:secret@host", "127.0.0.1\n[llm]", "999.1.1.1", "0.0.0.0", "224.0.0.1", "host/other", ""):
            with self.subTest(value=value), self.assertRaises(ValueError):
                package.client_config(value, True)
        self.assertIn("ws://192.168.16.132:9001", package.client_config("192.168.16.132", True))
        self.assertIn("ws://meeting.example.com:9001", package.client_config("meeting.example.com", False))

    def test_generated_config_is_not_copied_from_developer_settings(self):
        config = package.client_config("localhost", True)
        self.assertIn("assistant_transport=server", config)
        self.assertIn("preview_backend=auto", config)
        self.assertIn("vision_auto_start=true", config)
        self.assertNotIn("api_key", config)
        self.assertNotIn("virtual_bg_image", config)
        self.assertIn("vision_auto_start=false", package.client_config("localhost", False))

    def test_requires_release_and_rtc(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cache = root / "CMakeCache.txt"
            for mode, rtc in (("Debug", "ON"), ("Release", "OFF")):
                cache.write_text(f"CMAKE_BUILD_TYPE:STRING={mode}\nSMARTMEET_ENABLE_RTC:BOOL={rtc}\n")
                with self.assertRaises(ValueError):
                    package.check_release_cache(root)
            cache.write_text("CMAKE_BUILD_TYPE:STRING=Release\nSMARTMEET_ENABLE_RTC:BOOL=ON\n")
            package.check_release_cache(root)

    def test_dependency_copy_is_recursive_and_not_from_system_crt(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            stage, search, system = (root / name for name in ("stage", "search", "system"))
            for folder in (stage, search, system):
                folder.mkdir()
            (stage / "app.exe").touch()
            (search / "first.dll").write_bytes(b"fixture")
            (search / "vcruntime140.dll").write_bytes(b"fixture")
            (system / "kernel32.dll").touch()
            imports = {"app.exe": ["first.dll"], "first.dll": ["vcruntime140.dll", "kernel32.dll", "api-ms-win-fixture.dll"], "vcruntime140.dll": []}
            copied = package.collect_runtime(stage, (search,), lambda path: imports[path.name], system)
            self.assertEqual(set(copied), {"first.dll", "vcruntime140.dll"})
            (stage / "vcruntime140.dll").unlink()
            (search / "vcruntime140.dll").unlink()
            (system / "vcruntime140.dll").touch()
            with self.assertRaisesRegex(ValueError, "Unresolved dependency"):
                package.collect_runtime(stage, (search,), lambda path: imports[path.name], system)

    def test_debug_or_missing_dependency_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "app.exe").touch()
            for dependency in ("Qt6Cored.dll", "vcruntime140d.dll", "ucrtbased.dll", "opencv_world480d.dll", "unknown.dll"):
                with self.subTest(dependency=dependency), self.assertRaises(ValueError):
                    package.collect_runtime(root, (), lambda path: [dependency], root)

    def test_vision_dll_does_not_satisfy_main_executable_import(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "app.exe").touch()
            nested = root / "vision/_internal"
            nested.mkdir(parents=True)
            (nested / "dependency.dll").touch()
            imports = lambda path: ['dependency.dll'] if path.name == 'app.exe' else []
            with self.assertRaisesRegex(ValueError, 'Unresolved dependency'):
                package.collect_runtime(root, (), imports, root / 'empty-system')

    def test_private_settings_and_user_data_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in package.REQUIRED:
                path = root / name
                path.parent.mkdir(exist_ok=True)
                path.touch()
            (root / "smartmeet.ini").write_text(package.client_config("localhost", False), encoding="utf-8")
            package.check_payload(root)
            for name in ("ai_service.ini", "signalserver.ini", "backup.sql", "private.log", "model.pt", "private.login-session"):
                path = root / name
                path.touch()
                with self.subTest(name=name), self.assertRaises(ValueError):
                    package.check_payload(root)
                path.unlink()

    def test_manifest_tracks_hashes_and_excludes_itself(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "package-manifest.json").write_text("old")
            (root / "app.exe").write_bytes(b"first")
            before = package.inventory(root)
            (root / "app.exe").write_bytes(b"second")
            self.assertNotEqual(before["app.exe"]["sha256"], package.inventory(root)["app.exe"]["sha256"])
            self.assertNotIn("package-manifest.json", before)

    def test_face_resources_are_pinned_and_include_both_licenses(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'source'
            source.mkdir()
            entries = {}
            for name in ('face_mesh.onnx', 'yunet.onnx', 'mesh-LICENSE.txt', 'yunet-LICENSE.txt'):
                resource = source / name
                resource.write_bytes(b'fixture')
                entries[name] = {'bytes': resource.stat().st_size, 'sha256': package.sha256(resource)}
            manifest = root / 'manifest.json'
            manifest.write_text(json.dumps({'format': 1, 'files': entries}))
            package.copy_face_resources(root / 'valid', source, manifest)
            self.assertTrue((root / 'valid/models/face/mesh-LICENSE.txt').is_file())
            (source / 'face_mesh.onnx').write_bytes(b'corrupt')
            with self.assertRaises(ValueError):
                package.copy_face_resources(root / 'bad', source, manifest)
            self.assertFalse((root / 'bad').exists())


if __name__ == "__main__":
    unittest.main()
