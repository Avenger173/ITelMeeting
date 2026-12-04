import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch


ROOT = Path(__file__).resolve().parents[2]
specification = importlib.util.spec_from_file_location('shared_ai_install', ROOT / 'deploy/linux/install_shared_ai.py')
deployment = importlib.util.module_from_spec(specification)
specification.loader.exec_module(deployment)


class SharedAIInstallTest(unittest.TestCase):
    def test_gateway_update_preserves_unrelated_private_sections(self):
        original = '; retained\n[database]\npassword=unit-only%sentinel\n[rtc]\napi_secret=unit-only\n[ai_services]\nenabled=false\n[other]\nvalue=keep\n'
        section = '[ai_services]\nenabled=true\ninternal_key=unit-private-only\n'
        updated = deployment.replace_section(original, 'ai_services', section)
        self.assertIn('[database]\npassword=unit-only%sentinel', updated)
        self.assertIn('[rtc]\napi_secret=unit-only', updated)
        self.assertIn('[other]\nvalue=keep', updated)
        self.assertEqual(updated.count('[ai_services]'), 1)
        self.assertEqual(deployment.replace_section(updated, 'ai_services', section), updated)

    def test_private_write_uses_restricted_creation_and_replaces_atomically(self):
        directory = ROOT / 'build/asr'
        directory.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=directory) as temporary:
            destination = Path(temporary) / 'unit-private.ini'
            with patch.object(deployment.os, 'open', wraps=deployment.os.open) as opening:
                deployment.write_private(destination, 'unit-private-sentinel', mode=0o600)
            self.assertEqual(opening.call_args.args[2], 0o600)
            self.assertEqual(destination.read_text(), 'unit-private-sentinel')
            self.assertEqual(list(Path(temporary).glob('*.stage-*')), [])

    def test_http_200_from_another_service_is_not_readiness(self):
        response = Mock()
        response.__enter__ = Mock(return_value=response)
        response.__exit__ = Mock(return_value=False)
        response.status = 200
        for port, body, expected in ((9001,b'ok',True),(18080,b'{"service":"smartmeet-ai"}',True),
                                     (18081,b'{"service":"smartmeet-meeting"}',True),(18080,b'{"service":"unrelated"}',False)):
            with self.subTest(port=port, body=body):
                response.read.return_value = body
                opener = Mock()
                opener.open.return_value = response
                with patch.object(deployment.urllib.request, 'build_opener', return_value=opener):
                    self.assertEqual(deployment.healthy(port), expected)
