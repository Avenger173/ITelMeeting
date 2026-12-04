import json
import unittest

import httpx
from pydantic import ValidationError

from meeting_agent import AgentTurn, MeetingAgent
from stage_summary import SummaryPoint
import test_meeting_agent as agent_fixture
from test_meeting_agent import config, record, request


class SummaryTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.fixture = agent_fixture.AgentTest()

    def response(self, identity='C1', status='supported'):
        body = dict(topics=[dict(text='讨论下一步汇报',refs=[identity])],progress=[],decisions=[],open_questions=[])
        message = dict(content=json.dumps(dict(summary=body,evidence_status=status),ensure_ascii=False))
        return httpx.Response(200,json={'choices':[{'message':message}]})

    def test_reference_ids_cannot_be_hidden_in_point_text(self):
        with self.assertRaises(ValidationError):
            SummaryPoint(text='Progress [C2]',refs=['C1'])

    async def test_summary_uses_only_public_records_and_has_no_private_memory(self):
        query = request()
        query.task = 'summary'
        query.message = 'private-user-secret-do-not-transmit'
        query.history = [AgentTurn(role='user',content='private-history-secret')]
        async def handle(call):
            reply = self.fixture.backend(call,chat=[record('chat',1)])
            if reply is not None: return reply
            payload = json.loads(call.content)
            self.assertNotIn('private-user-secret',json.dumps(payload))
            self.assertNotIn('private-history-secret',json.dumps(payload))
            self.assertIn('供当前会议成员共享',payload['messages'][0]['content'])
            return self.response()
        with self.fixture.clients(handle):
            result = await MeetingAgent(config()).run(query)
        self.assertTrue(result['ok'])
        self.assertFalse(result['memory_eligible'])
        self.assertEqual(result['summary']['decisions'],[])
        self.assertEqual(result['summary']['topics'][0]['refs'],['C1'])
        self.assertIn('阶段进展',result['answer'])

    async def test_empty_or_gap_only_snapshot_does_not_call_the_model(self):
        for gap_only in (False,True):
            with self.subTest(gap_only=gap_only):
                query = request()
                query.task = 'summary'
                gap = record('transcript',1)
                gap['kind'] = 'gap'
                async def handle(call):
                    self.assertEqual(call.url.host,'records.test')
                    return self.fixture.backend(call,transcript=[gap] if gap_only else [])
                with self.fixture.clients(handle):
                    result = await MeetingAgent(config()).run(query)
                self.assertEqual(result['answer_status'],'insufficient_evidence')
                self.assertIsNone(result['summary'])

    async def test_bad_sources_do_not_become_a_publishable_summary(self):
        query = request()
        query.task = 'summary'
        calls = 0
        async def handle(call):
            nonlocal calls
            reply = self.fixture.backend(call,chat=[record('chat',1)])
            if reply is not None: return reply
            calls += 1
            return self.response('C999')
        with self.fixture.clients(handle):
            result = await MeetingAgent(config()).run(query)
        self.assertEqual(calls,2)
        self.assertFalse(result['ok'])
        self.assertIsNone(result['summary'])
        self.assertEqual(result['sources'],[])

    async def test_long_meeting_summary_keeps_partial_coverage(self):
        query = request()
        query.task = 'summary'
        rows = [record('chat',sequence) for sequence in range(1,151)]
        async def handle(call):
            return self.fixture.backend(call,chat=rows) or self.response()
        with self.fixture.clients(handle):
            result = await MeetingAgent(config()).run(query)
        self.assertTrue(result['ok'])
        self.assertFalse(result['coverage'][0]['complete'])
        self.assertEqual(result['coverage'][0]['missing_records'],90)
        self.assertIn('不代表整场会议',result['answer'])
