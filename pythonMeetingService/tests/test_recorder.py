import asyncio
import io
import json
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from recorder import Segment, Segmenter, SharedRecorder, emit


class FakeRoom:
    remote_participants = {}
    def on(self, event, callback):
        pass


def member(generation='a'*32, audio=True):
    return dict(user='alice',stream='r_alice',generation=generation,audio=audio)


class SegmentTest(unittest.TestCase):
    def test_archive_status_metadata_has_no_event_name_collision(self):
        output = io.StringIO()
        with patch('sys.stdout',output):
            self.assertTrue(emit('transcript_saved',kind='speech',seq=1))
        self.assertEqual(json.loads(output.getvalue()),dict(type='transcript_saved',kind='speech',seq=1))

    def test_frame_boundaries_and_tail_have_sample_based_timestamps(self):
        segmenter = Segmenter('alice','r_alice','a'*32,'track1',1000)
        self.assertEqual(segmenter.push(bytes(320*10)),[])
        chunks = segmenter.push(bytes(160000))
        self.assertEqual(len(chunks),1)
        self.assertEqual(chunks[0].start_ms,1000)
        self.assertEqual(len(chunks[0].pcm),160000)
        self.assertEqual(segmenter.finish().start_ms,6000)
        self.assertIsNone(segmenter.finish())
        with self.assertRaises(ValueError):
            segmenter.push(b'x')


class RecorderTest(unittest.IsolatedAsyncioTestCase):
    def recorder(self, engine=None):
        with patch('recorder.rtc.Room',FakeRoom):
            instance = SharedRecorder(dict(room='r',run_id='run',session_id='session'),engine)
        instance.update_members([member()])
        return instance

    async def test_authenticated_generation_and_audio_subscription(self):
        recorder = self.recorder()
        participant = SimpleNamespace(identity='r_alice',metadata='{"smartmeet_session":"'+('a'*32)+'"}')
        self.assertIsNotNone(recorder.allowed(participant))
        participant.metadata='{"smartmeet_session":"'+('b'*32)+'"}'
        self.assertIsNone(recorder.allowed(participant))
        participant.metadata='not json'
        self.assertIsNone(recorder.allowed(participant))
        participant.metadata='[]'
        self.assertIsNone(recorder.allowed(participant))
        with self.assertRaises(ValueError):
            recorder.update_members([dict(member(),stream='r_bob')])

    async def test_bounded_queue_and_revoked_member(self):
        recorder = self.recorder()
        segment = Segment('alice','r_alice','a'*32,'track1',1000,bytes(160000))
        with patch('recorder.emit') as output:
            for count in range(5):
                recorder.enqueue(segment)
            self.assertEqual(recorder.segments.qsize(),4)
            self.assertEqual(output.call_args.kwargs['reason'],'asr_queue_full')
            recorder.update_members([member(generation='b'*32)])
            self.assertFalse(recorder.current(segment))
            recorder.enqueue(segment)
            self.assertEqual(recorder.segments.qsize(),4)

    async def test_stop_during_asr_discards_the_result(self):
        entered, release = asyncio.Event(),asyncio.Event()
        class Engine:
            async def transcribe(self, *arguments):
                entered.set()
                await release.wait()
                return dict(text='never publish after stop',latency_ms=1)
        recorder = self.recorder(Engine())
        recorder.enqueue(Segment('alice','r_alice','a'*32,'track1',1000,bytes(160000)))
        with patch('recorder.emit') as output:
            task = asyncio.create_task(recorder.process())
            await asyncio.wait_for(entered.wait(),1)
            recorder.stopped.set()
            release.set()
            await asyncio.wait_for(task,1)
            output.assert_not_called()

    async def test_member_rejoin_discards_old_queued_generation(self):
        recorder = self.recorder()
        segment = Segment('alice','r_alice','a'*32,'track1',1000,bytes(160000))
        recorder.enqueue(segment)
        recorder.update_members([member(generation='b'*32)])
        with patch('recorder.emit') as output:
            task = asyncio.create_task(recorder.process())
            await asyncio.sleep(0)
            recorder.stopped.set()
            task.cancel()
            await asyncio.gather(task,return_exceptions=True)
            output.assert_not_called()

    async def test_archive_waits_for_save_ack_and_retries_same_identity(self):
        recorder = self.recorder(object())
        segment = Segment('alice','r_alice','a'*32,'track1',1000,bytes(160000))
        recorder.archive(segment,'speech',text='  ')
        self.assertEqual(recorder.records.qsize(),0)
        recorder.archive(segment,'speech',text='private transcript')
        messages = []
        class Control:
            async def send(self, raw):
                import json
                record = json.loads(raw)
                messages.append(record)
                recorder.pending_ack[1].set_result(dict(code='storage_unavailable' if len(messages)==1 else '',seq=1))
        recorder.control = Control()
        with patch('recorder.emit') as output:
            task = asyncio.create_task(recorder.save_records())
            for attempt in range(100):
                if output.called:
                    break
                await asyncio.sleep(0.01)
            self.assertEqual(len(messages),2)
            self.assertEqual(messages[0]['msg_id'],messages[1]['msg_id'])
            self.assertEqual(messages[0]['generation'],'a'*32)
            self.assertEqual(output.call_args.args[0],'transcript_saved')
            self.assertNotIn('private',str(output.call_args))
            task.cancel()
            await asyncio.gather(task,return_exceptions=True)
        self.assertIsNone(recorder.pending_ack)

    async def test_archive_backpressure_stops_instead_of_silent_success(self):
        recorder = self.recorder(object())
        segment = Segment('alice','r_alice','a'*32,'track1',1000,bytes(160000))
        with patch('recorder.emit') as output:
            for count in range(17):
                recorder.archive(segment,'gap',reason='asr_failed')
            self.assertTrue(recorder.stopped.is_set())
            self.assertEqual(output.call_args.kwargs['code'],'archive_queue_full')


if __name__ == '__main__':
    unittest.main()
