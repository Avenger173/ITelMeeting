import unittest
import httpx
from answer_validation import parse_content, normalize_references, normalize_answer_text
from meeting_agent import MeetingAgent
import test_meeting_agent as fixture


class AnswerValidationTest(unittest.IsolatedAsyncioTestCase):
    def test_escaped_prose_breaks_are_normalized_without_damaging_code(self):
        self.assertEqual(normalize_answer_text('分析\\n第一项\\n\\n第二项'),'分析\n第一项\n\n第二项')
        self.assertEqual(normalize_answer_text('```python\\nprint("\\n")\\n```'),'```python\\nprint("\\n")\\n```')
        self.assertEqual(normalize_answer_text(r'C:\new\notes'),r'C:\new\notes')
        self.assertEqual(normalize_answer_text('正文\\n`a\\nb`\\n正文'),'正文\n`a\\nb`\n正文')
    def test_normalization_does_not_invent_references(self):
        self.assertEqual(normalize_references('事实 [T1, T2，C3]'), '事实 [T1][T2][C3]')
        self.assertEqual(normalize_references('事实 [T1-T9]'), '事实 [T1-T9]')
        self.assertEqual(parse_content('```json\n{"answer":"x"}\n```')[0], {'answer':'x'})
        self.assertEqual(parse_content('prefix {"answer":"x"}')[1], 'invalid_json')

    async def test_truncated_output_is_never_accepted_and_reports_reason(self):
        backend=fixture.AgentTest()
        async def handle(call):
            response=backend.backend(call,chat=[fixture.record('chat',1)])
            if response is not None:return response
            return httpx.Response(200,json={'choices':[{'finish_reason':'length','message':{'content':'{"answer":"partial'}}]})
        with backend.clients(handle):
            result=await MeetingAgent(fixture.config()).run(fixture.request())
        self.assertFalse(result['ok'])
        self.assertFalse(result['memory_eligible'])
        self.assertEqual(result['validation']['failure_code'],'output_truncated')
        self.assertEqual(result['validation']['model_rounds'],2)

    async def test_grouped_real_references_need_no_second_model_call(self):
        backend=fixture.AgentTest()
        calls=0
        async def handle(call):
            nonlocal calls
            response=backend.backend(call,chat=[fixture.record('chat',1),fixture.record('chat',2)])
            if response is not None:return response
            calls+=1
            return fixture.draft('进展已明确 [C1, C2]。')
        with backend.clients(handle):
            result=await MeetingAgent(fixture.config()).run(fixture.request())
        self.assertTrue(result['ok'])
        self.assertEqual(calls,1)
        self.assertEqual(len(result['sources']),2)
