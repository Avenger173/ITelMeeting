import argparse
import asyncio
import base64
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import json
import sys
import time
import uuid
from urllib.parse import urlparse

from livekit import rtc
from websockets.asyncio.client import connect

from settings import load_settings
from speech import SpeechEngine, SpeechError
from vad import VadSegmenter


@dataclass(frozen=True)
class Segment:
    user: str
    stream: str
    generation: str
    track_id: str
    start_ms: int
    pcm: bytes


class Segmenter:
    def __init__(self, user, stream, generation, track_id, start_ms, seconds=5):
        if not isinstance(seconds,int) or not 1 <= seconds <= 30:
            raise ValueError('Invalid segment duration')
        self.identity = user, stream, generation, track_id
        self.start_ms = start_ms
        self.limit = seconds*16000*2
        self.buffer = bytearray()
        self.samples = 0

    def push(self, pcm):
        if len(pcm) % 2:
            raise ValueError('Invalid PCM frame')
        self.buffer.extend(pcm)
        chunks = []
        while len(self.buffer) >= self.limit:
            chunks.append(self.take(self.limit))
        return chunks

    def take(self, count):
        pcm = bytes(self.buffer[:count])
        del self.buffer[:count]
        segment = Segment(*self.identity,self.start_ms+self.samples*1000//16000,pcm)
        self.samples += len(pcm)//2
        return segment

    def finish(self):
        return self.take(len(self.buffer)) if len(self.buffer) >= 3200 else None


def emit(event_type, **fields):
    try:
        print(json.dumps(dict(type=event_type, **fields), ensure_ascii=False), flush=True)
        return True
    except OSError:
        return False


class SharedRecorder:
    def __init__(self, grant, engine=None):
        self.grant = grant
        self.engine = engine
        self.room = rtc.Room()
        self.members = {}
        self.tasks = {}
        self.segments = asyncio.Queue(maxsize=4)
        self.stopped = asyncio.Event()
        self.control = None
        self.records = asyncio.Queue(maxsize=16)
        self.pending_ack = None
        self.vad_executor = None
        self.room.on('track_published', lambda publication, participant: self.subscribe(publication, participant))
        self.room.on('track_subscribed', self.on_track)
        self.room.on('track_unsubscribed', self.on_unsubscribed)
        self.room.on('disconnected', lambda *arguments: self.stopped.set())

    def allowed(self, participant):
        member = self.members.get(participant.identity)
        try:
            metadata = json.loads(participant.metadata)
        except (ValueError, TypeError):
            return None
        if isinstance(metadata,dict) and member and member['audio'] and metadata.get('smartmeet_session') == member['generation']:
            return member
        return None

    def update_members(self, members):
        validated = {}
        for member in members:
            if (not isinstance(member, dict) or not isinstance(member.get('user'),str) or member.get('stream') != self.grant['room']+'_'+member.get('user','')
                    or not isinstance(member.get('generation'), str) or len(member['generation']) != 32
                    or not isinstance(member.get('audio'), bool)):
                raise ValueError('Invalid authenticated member snapshot')
            validated[member['stream']] = member
        self.members = validated
        for participant in self.room.remote_participants.values():
            for publication in participant.track_publications.values():
                self.subscribe(publication, participant)
        for track_id, (stream, generation, task) in list(self.tasks.items()):
            member = self.members.get(stream)
            if not member or not member['audio'] or member['generation'] != generation:
                task.cancel()

    def subscribe(self, publication, participant):
        authorised = not self.stopped.is_set() and self.allowed(participant) is not None and publication.kind == rtc.TrackKind.KIND_AUDIO
        publication.set_subscribed(authorised)

    def on_track(self, track, publication, participant):
        member = self.allowed(participant)
        if not member or track.kind != rtc.TrackKind.KIND_AUDIO or self.stopped.is_set():
            publication.set_subscribed(False)
            return
        previous = self.tasks.get(publication.sid)
        if previous:
            previous[2].cancel()
        task = asyncio.create_task(self.capture(track,publication.sid,dict(member)))
        self.tasks[publication.sid] = member['stream'],member['generation'],task

    def on_unsubscribed(self, track, publication, participant):
        entry = self.tasks.get(publication.sid)
        if entry:
            entry[2].cancel()

    def current(self, segment):
        member = self.members.get(segment.stream)
        return not self.stopped.is_set() and member and member['audio'] and member['generation'] == segment.generation

    def enqueue(self, segment):
        if segment is None or not self.current(segment):
            return
        try:
            self.segments.put_nowait(segment)
        except asyncio.QueueFull:
            emit('recorder_gap',run_id=self.grant['run_id'],stream=segment.stream,start_ms=segment.start_ms,reason='asr_queue_full')
            self.archive(segment,'gap',reason='asr_queue_full')

    def archive(self, segment, kind, text='', reason=''):
        if not self.engine or not self.current(segment):
            return
        if kind == 'speech' and not text.strip():
            return
        record = dict(type='recorder_record',run_id=self.grant['run_id'],msg_id=uuid.uuid4().hex,
                      stream=segment.stream,generation=segment.generation,track_id=segment.track_id,
                      start_ms=segment.start_ms,duration_ms=len(segment.pcm)*1000//32000,kind=kind,text=text,reason=reason)
        try:
            self.records.put_nowait(record)
        except asyncio.QueueFull:
            emit('recorder_error',code='archive_queue_full',run_id=self.grant['run_id'])
            self.stopped.set()

    async def save_records(self):
        while not self.stopped.is_set():
            record = await self.records.get()
            self.pending_ack = (record['msg_id'],asyncio.get_running_loop().create_future())
            try:
                reply = None
                for attempt in range(2):
                    await self.control.send(json.dumps(record))
                    try:
                        reply = await asyncio.wait_for(asyncio.shield(self.pending_ack[1]),8)
                    except asyncio.TimeoutError:
                        if attempt == 1:
                            raise SpeechError('archive_ack_timeout') from None
                        continue
                    if reply.get('code') != 'storage_unavailable':
                        break
                    self.pending_ack = (record['msg_id'],asyncio.get_running_loop().create_future())
                    await asyncio.sleep(0.25)
                code = reply.get('code')
                if code == 'source_not_authorized':
                    continue
                if code:
                    known = ('bad_args','storage_unavailable','message_conflict','recorder_not_active')
                    raise SpeechError('archive_'+code if code in known else 'archive_rejected')
                emit('transcript_saved',run_id=self.grant['run_id'],kind=record['kind'],seq=reply['seq'])
            finally:
                if self.pending_ack:
                    self.pending_ack[1].cancel()
                self.pending_ack = None

    async def vad_call(self, operation, *arguments):
        if self.vad_executor is None:
            self.vad_executor = ThreadPoolExecutor(max_workers=1,thread_name_prefix='meeting-vad')
        future = asyncio.get_running_loop().run_in_executor(self.vad_executor,operation,*arguments)
        try:
            return await asyncio.shield(future)
        except SpeechError:
            raise
        except Exception:
            raise SpeechError('vad_failed') from None

    async def close_vad(self):
        if self.vad_executor is not None:
            await asyncio.to_thread(self.vad_executor.shutdown,wait=True,cancel_futures=True)
            self.vad_executor = None

    async def capture(self, track, track_id, member):
        audio = rtc.AudioStream(track,capacity=50,sample_rate=16000,num_channels=1,frame_size_ms=20)
        settings = getattr(self.engine,'settings',None)
        vad_enabled = settings is not None and settings.vad_enabled
        origin = int(time.time()*1000)
        segmenter = None
        def enqueue_vad(portions):
            for offset, pcm in portions:
                self.enqueue(Segment(member['user'],member['stream'],member['generation'],track_id,origin+offset*1000//16000,pcm))
        async def create_segmenter():
            if vad_enabled:
                return await self.vad_call(VadSegmenter,settings)
            seconds = min(5,settings.max_audio_seconds) if settings else 5
            return Segmenter(member['user'],member['stream'],member['generation'],track_id,origin,seconds)
        previous = time.monotonic()
        try:
            segmenter = await create_segmenter()
            previous = time.monotonic()
            async for event in audio:
                now = time.monotonic()
                if now-previous > 0.5:
                    if vad_enabled:
                        enqueue_vad(await self.vad_call(segmenter.finish))
                    else:
                        self.enqueue(segmenter.finish())
                    origin = int(time.time()*1000)
                    segmenter = await create_segmenter()
                    emit('recorder_gap',run_id=self.grant['run_id'],stream=member['stream'],reason='receive_stall')
                    self.archive(Segment(member['user'],member['stream'],member['generation'],track_id,origin,b''),'gap',reason='receive_stall')
                previous = now
                if vad_enabled:
                    enqueue_vad(await self.vad_call(segmenter.push,bytes(event.frame.data)))
                else:
                    for segment in segmenter.push(bytes(event.frame.data)):
                        self.enqueue(segment)
        except asyncio.CancelledError:
            pass
        except SpeechError:
            emit('recorder_error',code='vad_failed',run_id=self.grant['run_id'])
            self.archive(Segment(member['user'],member['stream'],member['generation'],track_id,int(time.time()*1000),b''),'gap',reason='asr_failed')
            self.stopped.set()
        except Exception as error:
            emit('recorder_gap',run_id=self.grant['run_id'],stream=member['stream'],reason=type(error).__name__)
            self.archive(Segment(member['user'],member['stream'],member['generation'],track_id,int(time.time()*1000),b''),'gap',reason='capture_failed')
        finally:
            if segmenter is not None:
                if vad_enabled and self.current(Segment(member['user'],member['stream'],member['generation'],track_id,origin,b'')):
                    try:
                        enqueue_vad(await self.vad_call(segmenter.finish))
                    except Exception:
                        emit('recorder_error',code='vad_failed',run_id=self.grant['run_id'])
                        self.stopped.set()
                elif not vad_enabled:
                    self.enqueue(segmenter.finish())
            await audio.aclose()
            entry = self.tasks.get(track_id)
            if entry and entry[2] is asyncio.current_task():
                del self.tasks[track_id]

    async def process(self):
        while not self.stopped.is_set():
            segment = await self.segments.get()
            if not self.current(segment):
                continue
            fields = dict(run_id=self.grant['run_id'],session_id=self.grant['session_id'],user=segment.user,
                          stream=segment.stream,track_id=segment.track_id,start_ms=segment.start_ms,
                          duration_ms=len(segment.pcm)*1000//32000,timestamp_basis='received_audio')
            if self.engine is None:
                emit('audio_segment',**fields)
                continue
            try:
                result = await self.engine.transcribe(base64.b64encode(segment.pcm).decode('ascii'),16000,1,segment.track_id)
                if self.current(segment):
                    emit('transcript_segment',**fields,text=result['text'],latency_ms=result['latency_ms'])
                    self.archive(segment,'speech',text=result['text'])
            except SpeechError as error:
                if self.current(segment):
                    emit('recorder_gap',**fields,reason=error.code)
                    self.archive(segment,'gap',reason='asr_failed')

    def processor_done(self, task):
        if not task.cancelled() and task.exception() is not None:
            error = task.exception()
            code = error.code if isinstance(error,SpeechError) else 'processor_failed'
            emit('recorder_error',code=code,run_id=self.grant['run_id'])
            self.stopped.set()

    async def listen(self):
        try:
            async for raw in self.control:
                message = json.loads(raw)
                if message.get('run_id') != self.grant['run_id']:
                    continue
                if message['type'] == 'recorder_stop':
                    break
                if message['type'] == 'recorder_members':
                    self.update_members(message['members'])
                if message['type'] == 'recorder_record_ack' and self.pending_ack and message.get('msg_id') == self.pending_ack[0] and not self.pending_ack[1].done():
                    self.pending_ack[1].set_result(message)
        finally:
            self.stopped.set()

    async def heartbeat(self):
        while not self.stopped.is_set():
            if not emit('recorder_heartbeat',run_id=self.grant['run_id']):
                self.stopped.set()
                return
            await asyncio.sleep(2)

    async def run(self):
        listener = processor = heartbeat = writer = None
        try:
            async with connect(self.grant['signal_url'],open_timeout=10,max_size=1024*1024,proxy=None) as control:
                self.control = control
                await control.send(json.dumps(dict(type='recorder_attach',token=self.grant['token'])))
                ready = json.loads(await asyncio.wait_for(control.recv(),10))
                if ready.get('type') != 'recorder_ready' or ready.get('run_id') != self.grant['run_id']:
                    raise ValueError('Recorder admission denied')
                self.update_members(ready['members'])
                listener = asyncio.create_task(self.listen())
                heartbeat = asyncio.create_task(self.heartbeat())
                processor = asyncio.create_task(self.process())
                processor.add_done_callback(self.processor_done)
                await asyncio.wait_for(self.room.connect(self.grant['url'],self.grant['token'],rtc.RoomOptions(auto_subscribe=False,single_peer_connection=False)),15)
                if self.stopped.is_set():
                    return
                self.update_members(list(self.members.values()))
                await control.send(json.dumps(dict(type='recorder_status',run_id=self.grant['run_id'],state='receiving')))
                emit('recorder_receiving',run_id=self.grant['run_id'],session_id=self.grant['session_id'])
                writer = asyncio.create_task(self.save_records())
                writer.add_done_callback(self.processor_done)
                await self.stopped.wait()
        finally:
            self.stopped.set()
            tasks = [entry[2] for entry in self.tasks.values()]
            for task in tasks:
                task.cancel()
            if listener:
                listener.cancel()
            if processor:
                processor.cancel()
            if heartbeat:
                heartbeat.cancel()
            if writer:
                writer.cancel()
            await asyncio.gather(*tasks,*([listener] if listener else []),*([processor] if processor else []),*([heartbeat] if heartbeat else []),*([writer] if writer else []),return_exceptions=True)
            await self.close_vad()
            await self.room.disconnect()
            emit('recorder_stopped',run_id=self.grant['run_id'])


async def main(with_asr):
    raw = sys.stdin.readline(32769)
    if len(raw) > 32768:
        raise ValueError('Grant exceeds limit')
    grant = json.loads(raw)
    for key in ('run_id','room','session_id','token','url','signal_url'):
        if not isinstance(grant.get(key),str) or not grant[key]:
            raise ValueError('Incomplete recorder grant')
    for key in ('url','signal_url'):
        address = urlparse(grant[key])
        if address.scheme not in ('ws','wss') or not address.hostname or address.username or address.password or address.query or address.fragment:
            raise ValueError('Invalid recorder endpoint')
    engine = SpeechEngine(load_settings()) if with_asr else None
    try:
        await SharedRecorder(grant,engine).run()
    finally:
        if engine:
            await asyncio.to_thread(engine.close)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--asr',action='store_true',help='Run CPU ASR; otherwise report audio-segment metadata only')
    arguments = parser.parse_args()
    try:
        asyncio.run(main(arguments.asr))
    except KeyboardInterrupt:
        pass
    except Exception as error:
        emit('recorder_error',code=type(error).__name__)
        raise SystemExit(1)
