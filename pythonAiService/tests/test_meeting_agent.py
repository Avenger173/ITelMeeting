import json
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import httpx

from meeting_agent import AgentError, MeetingAgent, MeetingAgentRequest, RecordQuery


def config():
    return SimpleNamespace(provider_mode='auto',llm_enabled=True,llm_api_key='unit-model-secret',llm_model='unit-model',
        llm_base_url='https://model.test',llm_timeout_ms=600000,llm_temperature=0.2,llm_max_tokens=1000,
        agent_backend_url='http://records.test')


def request():
    return MeetingAgentRequest(message='明天做什么？',access_token='A'*52,thread_id='a'*32)


class AgentTest(unittest.IsolatedAsyncioTestCase):
    def clients(self,handler):
        original = httpx.AsyncClient
        def factory(*arguments,**options):
            return original(*arguments,**options,transport=httpx.MockTransport(handler))
        return patch('meeting_agent.httpx.AsyncClient',factory)

    async def test_actual_tool_loop_citations_and_private_bearer(self):
        model_messages = []
        async def handle(call):
            if call.url.host=='records.test':
                self.assertEqual(call.headers['Authorization'],'Bearer '+'A'*52)
                if call.url.path=='/agent/session':
                    return httpx.Response(200,json={'session_id':'server-session'})
                self.assertEqual(json.loads(call.content)['source'],'chat')
                return httpx.Response(200,json=dict(source='chat',records=[dict(id='C1',user='alice',text='明天汇报进度',kind='chat',time_ms=1,truncated=False)],has_more=False))
            payload = json.loads(call.content)
            self.assertNotIn('A'*52,json.dumps(payload))
            model_messages.append(payload['messages'])
            if len(model_messages)==1:
                return httpx.Response(200,json=dict(choices=[dict(message=dict(role='assistant',content=None,tool_calls=[dict(id='call-1',type='function',function=dict(name='read_meeting_records',arguments='{"source":"chat"}'))]))]))
            self.assertEqual(payload['messages'][-1]['role'],'tool')
            return httpx.Response(200,json=dict(choices=[dict(message=dict(content='记录中提到明天汇报进度 [C1]。'))]))
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertEqual(result['sources'][0]['id'],'C1')
        self.assertEqual(result['steps'][0]['status'],'succeeded')
        self.assertEqual(result['thread_id'],'a'*32)

    async def test_fabricated_citation_is_not_returned_as_meeting_fact(self):
        count = 0
        async def handle(call):
            nonlocal count
            if call.url.path=='/agent/session':
                return httpx.Response(200,json={})
            if call.url.path=='/agent/records':
                return httpx.Response(200,json=dict(records=[dict(id='T1',text='真实内容')]))
            count += 1
            message = dict(content='虚构决策 [T999]') if count>1 else dict(tool_calls=[dict(id='read',function=dict(name='read_meeting_records',arguments='{"source":"transcript"}'))])
            return httpx.Response(200,json=dict(choices=[dict(message=message)]))
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertIn('未通过校验',result['answer'])
        self.assertEqual(result['sources'],[])

    async def test_revocation_during_model_call_blocks_answer(self):
        checks = 0
        async def handle(call):
            nonlocal checks
            if call.url.path=='/agent/session':
                checks += 1
                return httpx.Response(200 if checks==1 else 401,json={})
            return httpx.Response(200,json=dict(choices=[dict(message=dict(content='unsupported answer'))]))
        with self.clients(handle), self.assertRaises(AgentError) as raised:
            await MeetingAgent(config()).run(request())
        self.assertEqual(raised.exception.status,401)

    async def test_unknown_tool_is_never_executed_and_budget_is_bounded(self):
        count = 0
        async def handle(call):
            nonlocal count
            if call.url.path=='/agent/session':
                return httpx.Response(200,json={})
            self.assertEqual(call.url.host,'model.test')
            count += 1
            return httpx.Response(200,json=dict(choices=[dict(message=dict(tool_calls=[dict(id='call-'+str(count),function=dict(name='execute_sql',arguments='{}'))]))]))
        with self.clients(handle), self.assertRaises(AgentError) as raised:
            await MeetingAgent(config()).run(request())
        self.assertEqual(raised.exception.code,'agent_tool_budget_exceeded')
        self.assertLessEqual(count,5)

    async def test_parameters_and_local_fallback_are_not_privileged(self):
        with self.assertRaises(ValueError):
            RecordQuery.model_validate(dict(source='chat',room='other'))
        with self.assertRaises(ValueError):
            RecordQuery.model_validate(dict(source='chat',limit=1000))
        settings = config()
        settings.provider_mode='local'
        with self.assertRaises(AgentError) as raised:
            await MeetingAgent(settings).run(request())
        self.assertEqual(raised.exception.code,'agent_llm_unavailable')
