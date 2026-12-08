import importlib.util
import os
from pathlib import Path
import sys
import types
import unittest
from unittest.mock import Mock, patch


SPEC = importlib.util.spec_from_file_location('vision_worker_check', Path(__file__).resolve().parents[1] / 'vision_worker.py')
worker = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(worker)


class VisionStartupTest(unittest.TestCase):
    def test_imports_models_before_blocking_owner_pipe_reader(self):
        events = []
        server = Mock()
        server.config.load.side_effect = lambda: events.append('load_models')
        server.run.side_effect = lambda: events.append('serve')
        uvicorn = types.SimpleNamespace(Config=Mock(), Server=Mock(return_value=server))
        thread = Mock()
        thread.return_value.start.side_effect = lambda: events.append('watch_owner')
        with patch.dict(sys.modules, {'uvicorn': uvicorn}), patch.object(worker.threading, 'Thread', thread), \
                patch.object(sys, 'argv', ['vision_worker.py', '--port', '18080']), \
                patch.dict(os.environ, {'SMARTMEET_LLM_API_KEY': 'fixture-only'}):
            worker.main()
            self.assertEqual(events, ['load_models', 'watch_owner', 'serve'])
            self.assertNotIn('SMARTMEET_LLM_API_KEY', os.environ)
            self.assertEqual(os.environ['SMARTMEET_SERVICE_ROLE'], 'vision')
            self.assertEqual(Path(os.environ['SMARTMEET_AI_CONFIG']).name, 'vision_service.ini')


if __name__ == '__main__':
    unittest.main()
