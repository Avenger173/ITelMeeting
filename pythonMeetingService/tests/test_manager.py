import asyncio
import json
import time
import unittest
from dataclasses import replace
from unittest.mock import patch

from fastapi.testclient import TestClient
from main import create_app
from recorder_manager import RecorderManager
from speech import SpeechError
from test_speech import model_settings


def grant(**changes):
    data = dict(run_id='A'*26,session_id='B'*26,room='r',token='unit-private-token',
                signal_url='ws://192.168.16.132:9001',url='ws://192.168.16.132:7880')
    data.update(changes)
    return data


class FakeProcess:
    def __init__(self):
        self.returncode = None
        self.stdout,self.stderr = asyncio.StreamReader(),asyncio.StreamReader()
        self.done = asyncio.Event()
        self.stdin = self
    def write(self, data):
        pass
    async def drain(self):
        pass
    def close(self):
        pass
    def exit(self, code):
        self.returncode = code
        self.stdout.feed_eof()
        self.stderr.feed_eof()
        self.done.set()
    def terminate(self):
        self.exit(-15)
    def kill(self):
        self.exit(-9)
    async def wait(self):
        await self.done.wait()
        return self.returncode


class ManagerTest(unittest.IsolatedAsyncioTestCase):
    async def test_capacity_idempotence_and_shutdown(self):
        manager = RecorderManager(replace(model_settings(self),recorder_max_workers=1))
        async def spawn(*arguments, **options):
            return FakeProcess()
        with patch('recorder_manager.asyncio.create_subprocess_exec',spawn):
            first = await manager.start(grant())
            second = await manager.start(grant())
            self.assertEqual(first,second)
            with self.assertRaises(SpeechError) as raised:
                await manager.start(grant(run_id='C'*26))
            self.assertEqual(raised.exception.status,429)
            await manager.close()
            self.assertEqual(manager.health()['active'],0)
            self.assertEqual(manager.jobs['A'*26]['state'],'stopped')
            with self.assertRaises(SpeechError):
                await manager.start(grant())

    async def test_only_safe_metadata_is_retained(self):
        manager = RecorderManager(model_settings(self))
        processes = []
        async def spawn(*arguments, **options):
            process = FakeProcess()
            processes.append(process)
            return process
        with patch('recorder_manager.asyncio.create_subprocess_exec',spawn):
            await manager.start(grant())
            await asyncio.sleep(0)
            process = processes[0]
            for event in (dict(type='recorder_receiving',run_id='A'*26),dict(type='transcript_saved',kind='speech',text='private speech')):
                process.stdout.feed_data((json.dumps(event)+'\n').encode())
            process.stderr.feed_data(b'private credential from SDK\n')
            process.exit(0)
            await manager.jobs['A'*26]['task']
            view = manager.view(manager.jobs['A'*26])
            self.assertEqual(view['segments'],1)
            self.assertEqual(view['state'],'stopped')
            self.assertNotIn('private',json.dumps(view))
            await manager.close()

    async def test_watchdog_and_endpoint_allowlist(self):
        manager = RecorderManager(model_settings(self))
        with self.assertRaisesRegex(SpeechError,'recorder_endpoint_not_allowed'):
            await manager.start(grant(url='ws://example.com:7880'))
        async def spawn(*arguments, **options):
            return FakeProcess()
        with patch('recorder_manager.asyncio.create_subprocess_exec',spawn):
            await manager.start(grant())
            job = manager.jobs['A'*26]
            job['last_progress'] = time.monotonic()-100
            await job['task']
            self.assertEqual(job['error'],'worker_unresponsive')
            self.assertEqual(job['state'],'failed')
            await manager.close()


class ManagerHttpTest(unittest.TestCase):
    def test_internal_endpoints_require_service_key_when_configured(self):
        with patch.dict('os.environ', {'SMARTMEET_INTERNAL_KEY':'unit-internal-key'*4}):
            application = create_app(model_settings(self))
        with TestClient(application) as client:
            self.assertEqual(client.get('/healthz').status_code,200)
            denied = client.post('/recorders',json={})
            self.assertEqual(denied.status_code,403)
            self.assertNotIn('unit-internal-key',denied.text)
            accepted = client.post('/recorders',json={},headers={'X-SmartMeet-Internal-Key':'unit-internal-key'*4})
            self.assertEqual(accepted.status_code,422)
    def test_validation_does_not_echo_bearer(self):
        with TestClient(create_app(model_settings(self))) as client:
            response = client.post('/recorders',json=grant(run_id='invalid',token='never-echo-this-bearer'))
            self.assertEqual(response.status_code,422)
            self.assertNotIn('never-echo',response.text)
            self.assertEqual(client.post('/recorders',json=grant(url='http://example.com')).status_code,400)
            self.assertEqual(client.get('/recorders/missing').status_code,404)
