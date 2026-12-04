import asyncio
from collections import OrderedDict
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

from speech import SpeechError
from vad import verify_model


class RecorderManager:
    def __init__(self, settings):
        self.settings = settings
        self.jobs = OrderedDict()
        self.lock = asyncio.Lock()
        self.closed = False

    def health(self):
        return dict(enabled=self.settings.recorder_enabled,active=sum(not job['task'].done() for job in self.jobs.values()),
                    capacity=self.settings.recorder_max_workers,vad_enabled=self.settings.vad_enabled,
                    vad_model_available=self.settings.vad_model.is_file(),vad_backend='silero-vad/sherpa-onnx')

    def validate(self, grant):
        if not self.settings.recorder_enabled or self.closed:
            raise SpeechError('recorder_manager_disabled')
        if grant['signal_url'].rstrip('/') != self.settings.recorder_signal_url.rstrip('/') or grant['url'].rstrip('/') != self.settings.recorder_rtc_url.rstrip('/'):
            raise SpeechError('recorder_endpoint_not_allowed',400)
        for field in ('run_id','session_id'):
            if not re.fullmatch(r'[A-Z2-7]{26}',grant[field]):
                raise SpeechError('invalid_recorder_identity',400)
        try:
            installed = importlib.util.find_spec('livekit.rtc') is not None and importlib.util.find_spec('websockets') is not None
        except ModuleNotFoundError:
            installed = False
        if not installed:
            raise SpeechError('recorder_dependency_missing')
        if not self.settings.enabled or not all((self.settings.model_dir/name).is_file() for name in ('model.int8.onnx','tokens.txt')):
            raise SpeechError('asr_model_missing')
        if self.settings.vad_enabled:
            verify_model(self.settings.vad_model)

    def view(self, job):
        return {field:job[field] for field in ('run_id','state','segments','error')}

    async def start(self, grant):
        self.validate(grant)
        async with self.lock:
            if self.closed:
                raise SpeechError('recorder_manager_disabled')
            existing = self.jobs.get(grant['run_id'])
            if existing:
                return self.view(existing)
            if self.health()['active'] >= self.settings.recorder_max_workers:
                raise SpeechError('recorder_capacity_reached',429)
            for identity in list(self.jobs):
                if len(self.jobs) < 32:
                    break
                if self.jobs[identity]['task'].done():
                    del self.jobs[identity]
            job = dict(run_id=grant['run_id'],state='starting',segments=0,error='',process=None,last_progress=time.monotonic())
            self.jobs[grant['run_id']] = job
            job['task'] = asyncio.create_task(self.supervise(job,dict(grant)))
            return self.view(job)

    async def terminate(self, process):
        if process.returncode is not None:
            return
        try:
            process.terminate()
        except ProcessLookupError:
            return
        try:
            await asyncio.wait_for(process.wait(),5)
        except asyncio.TimeoutError:
            process.kill()
            await process.wait()

    async def supervise(self, job, grant):
        readers = []
        process = None
        try:
            process = await asyncio.create_subprocess_exec(sys.executable,'-X','utf8',str(Path(__file__).with_name('recorder.py')),'--asr',
                stdin=asyncio.subprocess.PIPE,stdout=asyncio.subprocess.PIPE,stderr=asyncio.subprocess.PIPE,
                creationflags=subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0)
            job['process'] = process
            process.stdin.write((json.dumps(grant)+'\n').encode())
            await process.stdin.drain()
            process.stdin.close()
            grant.clear()

            async def output():
                async for line in process.stdout:
                    try:
                        event = json.loads(line)
                    except ValueError:
                        continue
                    if event.get('run_id',job['run_id']) != job['run_id']:
                        continue
                    kind = event.get('type')
                    if kind == 'recorder_heartbeat':
                        job['last_progress'] = time.monotonic()
                    elif kind == 'recorder_receiving':
                        job['state'] = 'running'
                        job['last_progress'] = time.monotonic()
                    elif kind == 'transcript_saved' and event.get('kind') == 'speech':
                        job['segments'] += 1
                    elif kind == 'recorder_error':
                        code = event.get('code')
                        safe_codes = ('archive_bad_args','archive_storage_unavailable','archive_message_conflict','archive_recorder_not_active','archive_rejected','archive_ack_timeout','archive_queue_full','processor_failed','vad_failed','vad_model_missing','vad_model_invalid')
                        job['error'] = code if code in safe_codes else 'worker_failed'

            async def errors():
                async for line in process.stderr:
                    pass

            readers = [asyncio.create_task(output()),asyncio.create_task(errors())]
            while process.returncode is None:
                deadline = 35 if job['state'] == 'starting' else 15
                if time.monotonic()-job['last_progress'] > deadline:
                    job['error'] = 'worker_unresponsive'
                    await self.terminate(process)
                    break
                await asyncio.sleep(0.25)
            await process.wait()
            await asyncio.gather(*readers)
            if process.returncode != 0 and not job['error']:
                job['error'] = 'worker_failed'
            job['state'] = 'failed' if job['error'] else 'stopped'
        except asyncio.CancelledError:
            job['state'] = 'stopped'
        except Exception:
            job['state'],job['error'] = 'failed','worker_start_failed'
        finally:
            grant.clear()
            if process:
                await self.terminate(process)
            for reader in readers:
                reader.cancel()
            await asyncio.gather(*readers,return_exceptions=True)
            job['process'] = None

    async def close(self):
        self.closed = True
        tasks = [job['task'] for job in self.jobs.values() if not job['task'].done()]
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks,return_exceptions=True)
        for job in self.jobs.values():
            if job['task'].cancelled():
                job['state'] = 'stopped'
