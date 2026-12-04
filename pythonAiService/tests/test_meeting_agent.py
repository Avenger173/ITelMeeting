import asyncio
import json
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import httpx

from meeting_agent import AgentError, AgentTurn, MeetingAgent, MeetingAgentRequest, RecordQuery


def config():
    return SimpleNamespace(provider_mode='auto',llm_enabled=True,llm_api_key='unit-model-secret',llm_model='unit-model',
        llm_base_url='https://model.test',llm_timeout_ms=600000,llm_temperature=0.2,llm_max_tokens=1000,
        agent_backend_url='http://records.test')


def request():
    return MeetingAgentRequest(message='主要讲了什么？',access_token='A'*52,thread_id='a'*32)


def record(source, sequence, text='明天汇报进度'):
    return dict(id=('C' if source == 'chat' else 'T')+str(sequence),user='alice',text=text,
                kind='chat' if source == 'chat' else 'speech',time_ms=sequence,truncated=False)


def draft(answer='明天汇报进度 [C1]。', status='supported'):
    return httpx.Response(200,json={'choices':[{'message':{'content':json.dumps(dict(answer=answer,evidence_status=status),ensure_ascii=False)}}]})


class AgentTest(unittest.IsolatedAsyncioTestCase):
    def clients(self,handler):
        original = httpx.AsyncClient
        def factory(*arguments,**options):
            return original(*arguments,**options,transport=httpx.MockTransport(handler))
        return patch('meeting_agent.httpx.AsyncClient',factory)

    def backend(self, call, chat=None, transcript=None):
        if call.url.host != 'records.test':
            return None
        self.assertEqual(call.headers['Authorization'],'Bearer '+'A'*52)
        if call.url.path == '/agent/session':
            return httpx.Response(200,json={'session_id':'server-session'})
        query = json.loads(call.content)
        rows = (chat or []) if query['source'] == 'chat' else (transcript or [])
        through = query.get('through_seq',len(rows))
        after = max(0,through-query['limit']) if query['position'] == 'recent' else query['after_seq']
        selected = rows[after:min(through,after+query['limit'])]
        next_seq = after+len(selected)
        return httpx.Response(200,json=dict(source=query['source'],records=selected,from_seq=after,
            through_seq=through,next_seq=next_seq,has_more=next_seq<through,has_earlier=after>0))

    async def test_prefetch_both_sources_and_never_send_capability_to_model(self):
        async def handle(call):
            reply = self.backend(call,chat=[record('chat',1)])
            if reply is not None:
                return reply
            payload = json.loads(call.content)
            self.assertNotIn('A'*52,json.dumps(payload))
            self.assertIn('C1',payload['messages'][-2]['content'])
            self.assertEqual(payload['tool_choice'],'auto')
            return draft()
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertEqual(result['sources'][0]['id'],'C1')
        self.assertEqual([step['source'] for step in result['steps']],['chat','transcript'])
        self.assertTrue(result['ok'])
        self.assertTrue(result['memory_eligible'])
        self.assertTrue(all(item['text_complete'] for item in result['coverage']))

    async def test_early_fact_is_loaded_even_when_latest_page_is_unhelpful(self):
        rows = [record('transcript',sequence,'早期确定下周汇报' if sequence == 1 else '。') for sequence in range(1,51)]
        async def handle(call):
            reply = self.backend(call,transcript=rows)
            if reply is not None:
                return reply
            data = json.loads(json.loads(call.content)['messages'][-2]['content'].split('\n',1)[1])
            self.assertIn('T1',[item['id'] for item in data['records']])
            return draft('已保存记录中，早期确定下周汇报 [T1]。')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertTrue(result['coverage'][1]['complete'])
        self.assertEqual(result['coverage'][1]['read_records'],50)

    async def test_tail_has_no_more_but_earlier_holes_still_mean_partial_coverage(self):
        rows = [record('transcript',sequence) for sequence in range(1,151)]
        async def handle(call):
            return self.backend(call,transcript=rows) or draft('本次查到的记录提到汇报 [T1]。')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertFalse(result['steps'][1]['has_more'])
        self.assertTrue(result['steps'][1]['has_earlier'])
        self.assertEqual(result['coverage'][1]['missing_records'],90)
        self.assertIn('不代表整场会议',result['answer'])

    async def test_new_records_during_paging_do_not_change_snapshot(self):
        rows = [record('transcript',sequence) for sequence in range(1,31)]
        requests = []
        async def handle(call):
            if call.url.path == '/agent/records':
                query = json.loads(call.content)
                if query['source'] == 'transcript':
                    requests.append(query)
            reply = self.backend(call,transcript=rows)
            if reply is not None:
                if len(requests) == 1 and len(rows) == 30:
                    rows.append(record('transcript',31,'后续新消息'))
                return reply
            return draft('已保存记录提到进度 [T1]。')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertEqual(requests[1]['through_seq'],30)
        self.assertEqual(result['coverage'][1]['through_seq'],30)
        self.assertTrue(result['coverage'][1]['complete'])

    async def test_invalid_citation_is_repaired_once_without_executing_more_tools(self):
        count = 0
        async def handle(call):
            nonlocal count
            reply = self.backend(call,chat=[record('chat',1)])
            if reply is not None:
                return reply
            count += 1
            if count == 1:
                return draft('错误来源 [C999]')
            self.assertEqual(json.loads(call.content)['tool_choice'],'none')
            return draft()
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertEqual(count,2)
        self.assertEqual(result['answer_status'],'answered')
        self.assertTrue(result['validation']['repair_attempted'])

    async def test_model_can_fill_missing_middle_page_with_same_snapshot(self):
        rows = [record('transcript',sequence) for sequence in range(1,81)]
        count = 0
        async def handle(call):
            nonlocal count
            reply = self.backend(call,transcript=rows)
            if reply is not None:
                return reply
            count += 1
            if count == 1:
                return httpx.Response(200,json={'choices':[{'message':{'tool_calls':[dict(id='middle',function=dict(name='read_meeting_records',arguments='{"source":"transcript","position":"after","after_seq":40,"limit":20}'))]}}]})
            payload = json.loads(call.content)
            self.assertEqual(payload['messages'][-1]['role'],'tool')
            self.assertTrue(json.loads(payload['messages'][-1]['content'])['coverage'][1]['complete'])
            return draft('补读记录提到进度 [T41]。')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertTrue(result['coverage'][1]['complete'])
        self.assertEqual(result['sources'][0]['id'],'T41')

    async def test_failed_repair_is_not_success_or_memory_eligible(self):
        count = 0
        async def handle(call):
            nonlocal count
            reply = self.backend(call,chat=[record('chat',1)])
            if reply is not None:
                return reply
            count += 1
            return draft('虚构决策 [C999]')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertEqual(count,2)
        self.assertFalse(result['ok'])
        self.assertFalse(result['memory_eligible'])
        self.assertEqual(result['answer_status'],'invalid_citations')
        self.assertEqual(result['sources'],[])

    async def test_insufficient_evidence_is_valid_without_forced_fake_citations(self):
        async def handle(call):
            return self.backend(call) or draft('已保存记录不足，不能确认此前讨论内容。','insufficient')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertTrue(result['ok'])
        self.assertEqual(result['answer_status'],'insufficient_evidence')
        self.assertFalse(result['memory_eligible'])
        self.assertFalse(result['validation']['repair_attempted'])

    async def test_gap_and_grouped_or_old_citations_are_not_accepted(self):
        gap = record('transcript',1)
        gap['kind'] = 'gap'
        for answer in ('不能把缺口当发言 [T1]','历史来源未查到 [C999]','不规范组合 [C1,T1]'):
            with self.subTest(answer=answer):
                async def handle(call):
                    return self.backend(call,chat=[record('chat',1)],transcript=[gap]) or draft(answer)
                with self.clients(handle):
                    result = await MeetingAgent(config()).run(request())
                self.assertFalse(result['ok'])

    async def test_ordinary_bracketed_technical_terms_are_not_mistaken_for_citations(self):
        async def handle(call):
            return self.backend(call,chat=[record('chat',1)]) or draft('记录提到进度 [C1]。常识补充：[TCP] 是传输层协议。')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertTrue(result['ok'])
        self.assertFalse(result['validation']['repair_attempted'])

    async def test_character_budget_remains_partial_and_explicit(self):
        rows = [record('chat',sequence,'长'*800) for sequence in range(1,81)]
        async def handle(call):
            reply = self.backend(call,chat=rows)
            if reply is not None:
                return reply
            envelope = json.loads(json.loads(call.content)['messages'][-2]['content'].split('\n',1)[1])
            self.assertLessEqual(sum(len(item['text']) for item in envelope['records']),12000)
            return draft('仅能根据部分记录判断 [C61]。')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(request())
        self.assertFalse(result['coverage'][0]['text_complete'])
        self.assertEqual(result['coverage'][0]['read_records'],15)

    async def test_deepseek_pro_request_disables_implicit_thinking(self):
        async def handle(call):
            reply = self.backend(call)
            if reply is not None:
                return reply
            self.assertEqual(json.loads(call.content)['thinking'],{'type':'disabled'})
            return draft('记录不足。','insufficient')
        settings = config()
        settings.llm_base_url = 'https://api.deepseek.com'
        settings.llm_model = 'deepseek-v4-pro'
        with self.clients(handle):
            await MeetingAgent(settings).run(request())

    async def test_upstream_failures_are_explicit_without_echoing_secrets(self):
        statuses = {400:'agent_llm_request_invalid',401:'agent_llm_auth_failed',402:'agent_llm_balance_insufficient',
                    403:'agent_llm_access_denied',404:'agent_llm_model_unavailable',422:'agent_llm_request_invalid',429:'agent_llm_rate_limited'}
        for status, code in statuses.items():
            with self.subTest(status=status):
                async def handle(call):
                    return self.backend(call) or httpx.Response(status,json={'error':{'message':'unit-model-secret'}})
                with self.clients(handle), self.assertRaises(AgentError) as raised:
                    await MeetingAgent(config()).run(request())
                self.assertEqual(raised.exception.code,code)
                self.assertNotIn('unit-model-secret',str(raised.exception))

    async def test_revocation_before_return_blocks_answer(self):
        checks = 0
        async def handle(call):
            nonlocal checks
            if call.url.path == '/agent/session':
                checks += 1
                return httpx.Response(200 if checks == 1 else 401,json={})
            return self.backend(call,chat=[record('chat',1)]) or draft()
        with self.clients(handle), self.assertRaises(AgentError) as raised:
            await MeetingAgent(config()).run(request())
        self.assertEqual(raised.exception.status,401)

    async def test_unknown_tool_is_never_executed_and_budget_is_bounded(self):
        count = 0
        async def handle(call):
            nonlocal count
            reply = self.backend(call)
            if reply is not None:
                return reply
            count += 1
            return httpx.Response(200,json={'choices':[{'message':{'tool_calls':[dict(id='call-'+str(count),function=dict(name='execute_sql',arguments='{}'))]}}]})
        with self.clients(handle), self.assertRaises(AgentError) as raised:
            await MeetingAgent(config()).run(request())
        self.assertEqual(raised.exception.code,'agent_tool_budget_exceeded')
        self.assertLessEqual(count,5)

    async def test_parameters_and_local_fallback_are_not_privileged(self):
        for values in (dict(source='chat',room='other'),dict(source='chat',limit=1000),dict(source='chat',through_seq=100)):
            with self.assertRaises(ValueError):
                RecordQuery.model_validate(values)
        settings = config()
        settings.provider_mode = 'local'
        with self.assertRaises(AgentError) as raised:
            await MeetingAgent(settings).run(request())
        self.assertEqual(raised.exception.code,'agent_llm_unavailable')

    async def test_total_timeout_is_reported_explicitly_on_ubuntu_python(self):
        async def expire(awaitable, timeout):
            awaitable.close()
            raise asyncio.TimeoutError()
        with patch('meeting_agent.asyncio.wait_for',expire), self.assertRaises(AgentError) as raised:
            await MeetingAgent(config()).run(request())
        self.assertEqual(raised.exception.code,'agent_timeout')
        self.assertEqual(raised.exception.status,504)

    async def test_opinion_followup_keeps_topic_and_separates_assistant_advice(self):
        query = request()
        query.message = '你说你的看法'
        query.history = [AgentTurn(role='user',content='总结刚刚说的话'),
                         AgentTurn(role='assistant',content='讨论了音视频技术的发展必要性 [T1]。')]
        async def handle(call):
            reply = self.backend(call,transcript=[record('transcript',1,'讨论音视频技术的发展必要性')])
            if reply is not None:
                return reply
            messages = json.loads(call.content)['messages']
            self.assertIn('默认指助手',messages[0]['content'])
            self.assertEqual(messages[2]['content'],query.history[1].content)
            return draft('主题是音视频技术的发展必要性 [T1]。\n\n【我的分析/建议（非会议结论）】我认为仍值得研究，具体岗位需求存在不确定性。')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(query)
        self.assertEqual(result['answer_status'],'answered')
        self.assertIn('非会议结论',result['answer'])

    async def test_analysis_instructions_cover_subquestions_and_do_not_invent_statistics(self):
        query = request()
        query.message = '请分析各个问题，不要只复述主题'
        text = '讨论音视频方向、岗位变化、程序员未来及图像处理和 AI 的结合。'
        async def handle(call):
            reply = self.backend(call,chat=[record('chat',1,text)])
            if reply is not None:
                return reply
            system = json.loads(call.content)['messages'][0]['content']
            for instruction in ('主要子问题','具体可执行建议','不能给出百分比','没有联网检索工具','回顾还是要分析','evidence_status 使用 supported','不能进一步断言现实中根本不存在'):
                self.assertIn(instruction,system)
            self.assertNotIn('PROJECT_FACTS',system)
            return draft('讨论主题见 [C1]。\n\n【我的分析/建议（非会议结论）】逐项分析；现有数据不足以给出岗位缩减比例，可先明确地区、岗位类别及对照指标。')
        with self.clients(handle):
            result = await MeetingAgent(config()).run(query)
        self.assertTrue(result['ok'])
        self.assertIn('非会议结论',result['answer'])
