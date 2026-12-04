import importlib.util
import os
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest.mock import Mock, patch


ROOT = Path(__file__).resolve().parents[3]
specification = importlib.util.spec_from_file_location('local_services', ROOT / 'deploy' / 'windows' / 'local_services.py')
launcher = importlib.util.module_from_spec(specification)
sys.modules[specification.name] = launcher
specification.loader.exec_module(launcher)


class LocalServicesTest(unittest.TestCase):
    def setUp(self):
        self.services = launcher.services(ROOT, 18580, 18581)
        temporary_root = ROOT / 'build' / 'local-services-tests'
        temporary_root.mkdir(parents=True, exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(dir=temporary_root)
        self.addCleanup(self.temporary.cleanup)
        self.logs = Path(self.temporary.name)

    def test_service_ports_and_separate_process_definitions(self):
        self.assertNotEqual(self.services[0].python, self.services[1].python)
        self.assertEqual(self.services[0].identity, 'smartmeet-ai')
        self.assertEqual(self.services[1].identity, 'smartmeet-meeting')
        self.assertEqual(self.services[1].extra_arguments, ('--timeout-graceful-shutdown', '120'))
        for ports in ((18080, 18080), (80, 18081), (18080, 65536)):
            with self.subTest(ports=ports), self.assertRaises(ValueError):
                launcher.services(ROOT, *ports)

    def test_environment_preserves_private_config_and_normalizes_path(self):
        directory = self.logs / 'fixture'
        service = launcher.Service('fixture', directory, 18580, 'unit', 'SMARTMEET_UNIT_CONFIG', 'unit.ini')
        service.python.parent.mkdir(parents=True)
        service.python.touch()
        config = directory / 'unit.ini'
        original = 'unit-private-sentinel'
        config.write_text(original, encoding='utf-8')
        with patch.dict(os.environ, {'SMARTMEET_UNIT_CONFIG': str(config)}):
            values = launcher.environment(service)
        self.assertEqual(values['SMARTMEET_UNIT_CONFIG'], str(config.resolve()))
        self.assertEqual(config.read_text(encoding='utf-8'), original)
        self.assertNotIn(original, values['SMARTMEET_UNIT_CONFIG'])

    def test_existing_services_are_reused_without_ownership_or_stop(self):
        with patch.object(launcher, 'port_open', return_value=True), patch.object(launcher, 'healthy', return_value=True), \
             patch.object(launcher, 'start') as start, patch.object(launcher, 'stop_owned') as stop:
            launcher.run(self.services, self.logs, threading.Event())
        start.assert_not_called()
        stop.assert_not_called()

    def test_wrong_service_is_not_replaced_or_stopped(self):
        with patch.object(launcher, 'port_open', return_value=True), patch.object(launcher, 'healthy', return_value=False), \
             patch.object(launcher, 'start') as start, patch.object(launcher, 'stop_owned') as stop:
            with self.assertRaisesRegex(RuntimeError, 'nothing on that port was stopped'):
                launcher.run(self.services, self.logs, threading.Event())
        start.assert_not_called()
        stop.assert_not_called()

    def test_mixed_reuse_only_stops_process_it_started(self):
        stopping = threading.Event()
        owned = launcher.OwnedService(self.services[1], Mock(), self.logs)
        with patch.object(launcher, 'port_open', side_effect=[True, False]), patch.object(launcher, 'healthy', return_value=True), \
             patch.object(launcher, 'environment', return_value={}), patch.object(launcher, 'start', return_value=owned), \
             patch.object(launcher, 'wait_ready', side_effect=lambda *_: stopping.set()), patch.object(launcher, 'stop_owned') as stop:
            launcher.run(self.services, self.logs, stopping)
        stop.assert_called_once_with([owned], 130)

    def test_startup_failure_rolls_back_owned_processes(self):
        owned = [launcher.OwnedService(service, Mock(), self.logs) for service in self.services]
        with patch.object(launcher, 'port_open', return_value=False), patch.object(launcher, 'environment', return_value={}), \
             patch.object(launcher, 'start', side_effect=owned), patch.object(launcher, 'wait_ready', side_effect=RuntimeError('fixture failure')), \
             patch.object(launcher, 'stop_owned') as stop:
            with self.assertRaisesRegex(RuntimeError, 'fixture failure'):
                launcher.run(self.services, self.logs, threading.Event())
        stop.assert_called_once_with(owned, 130)

    def test_wait_ready_detects_early_exit_and_timeout(self):
        process = Mock()
        owned = launcher.OwnedService(self.services[0], process, self.logs)
        process.poll.return_value = 1
        with self.assertRaisesRegex(RuntimeError, 'startup exited'):
            launcher.wait_ready(owned, threading.Event(), 0)
        process.poll.return_value = None
        with patch.object(launcher, 'healthy', return_value=False), self.assertRaisesRegex(RuntimeError, 'startup timed out'):
            launcher.wait_ready(owned, threading.Event(), 0)

    def test_shutdown_uses_console_break_before_force(self):
        active, finished = Mock(), Mock()
        active.poll.return_value = None
        finished.poll.return_value = 0
        owned = [launcher.OwnedService(self.services[0], active, self.logs), launcher.OwnedService(self.services[1], finished, self.logs)]
        with patch.object(launcher, 'force_stop') as force, patch.object(launcher.os, 'killpg', create=True) as kill_group:
            launcher.stop_owned(owned)
        if os.name == 'nt':
            active.send_signal.assert_called_once_with(launcher.signal.CTRL_BREAK_EVENT)
        else:
            kill_group.assert_called_once()
        active.wait.assert_called_once()
        finished.wait.assert_not_called()
        force.assert_not_called()


if __name__ == '__main__':
    unittest.main()
