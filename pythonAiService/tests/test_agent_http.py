import importlib
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from fastapi.testclient import TestClient


class AgentHttpTest(unittest.TestCase):
    def test_meeting_only_api_retires_legacy_chat_without_exposing_capabilities(self):
        root = Path(__file__).resolve().parents[2]
        (root/'build'/'asr').mkdir(parents=True,exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root/'build'/'asr') as directory:
            configuration = Path(directory)/'test-ai.ini'
            configuration.write_text('[assistant]\nprovider_mode=local\n[llm]\nenabled=false\n[segment]\nenabled=false\n[detect]\nenabled=false\n',encoding='utf-8')
            with patch.dict(os.environ,{'SMARTMEET_AI_CONFIG':str(configuration),'SMARTMEET_AI_PROVIDER_MODE':'local','SMARTMEET_SEGMENT_ENABLED':'false','SMARTMEET_DETECT_ENABLED':'false'}):
                module = importlib.import_module('main')
                with TestClient(module.app) as client:
                    reply = client.post('/meeting-agent',json=dict(message='question',access_token='never-echo-this-secret',thread_id='a'*32))
                    self.assertEqual(reply.status_code,422)
                    self.assertNotIn('never-echo',reply.text)
                    reply = client.post('/meeting-agent',json=dict(message='question',access_token='A'*52,thread_id='a'*32))
                    self.assertEqual(reply.status_code,503)
                    self.assertEqual(reply.json()['detail'],'agent_llm_unavailable')
                    self.assertEqual(client.get('/healthz').json()['assistant_modes'],['meeting'])
                    for mode in ('general','project'):
                        reply = client.post('/assistant',json=dict(message='你好',assistant_mode=mode))
                        self.assertEqual(reply.status_code,410)
                        self.assertEqual(reply.json()['detail'],'assistant_endpoint_retired_use_meeting_agent')
                    with patch.object(module, 'INTERNAL_KEY', 'unit-internal-key'*4):
                        self.assertEqual(client.get('/healthz').status_code,200)
                        denied = client.post('/assistant',json=dict(message='hello'))
                        self.assertEqual(denied.status_code,403)
                        self.assertNotIn('unit-internal-key',denied.text)
                        accepted = client.post('/assistant',json=dict(message='hello'),headers={'X-SmartMeet-Internal-Key':'unit-internal-key'*4})
                        self.assertEqual(accepted.status_code,410)
                    self.assertFalse(hasattr(module,'_build_local_answer'))
                    self.assertFalse(hasattr(module,'PROJECT_FACTS'))
