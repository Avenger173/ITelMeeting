import importlib
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from fastapi.testclient import TestClient


class AgentHttpTest(unittest.TestCase):
    def test_capability_validation_is_redacted_and_general_chat_still_works(self):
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
                    reply = client.post('/assistant',json=dict(message='你好',assistant_mode='general'))
                    self.assertEqual(reply.status_code,200)
                    self.assertEqual(reply.json()['provider'],'local')
