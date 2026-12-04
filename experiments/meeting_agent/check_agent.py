import asyncio
import json
from pathlib import Path
import secrets
import sys
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'experiments'/'meeting_asr'))
sys.path.insert(0,str(ROOT/'pythonAiService'))

import httpx
from check_shared import join,receive,send
from meeting_agent import MeetingAgent, MeetingAgentRequest, AgentError


async def run():
    nonce,password = secrets.token_hex(4),secrets.token_hex(16)
    room = 'agent_smoke_'+nonce
    first = second = None
    try:
        first,session = await join('ws://192.168.16.132:9001','rtc_smoke_'+nonce+'a',password,room)
        second,_ = await join('ws://192.168.16.132:9001','rtc_smoke_'+nonce+'b',password,room)
        await send(first,type='chat',room=room,msg_id='fact',content='明天汇报研究进度；负责人和截止时间尚未确定。')
        await receive(first,'chat')
        await receive(second,'chat')
        settings = SimpleNamespace(provider_mode='auto',llm_enabled=True,llm_api_key='controlled-model-key',llm_model='controlled-tool-model',
            llm_base_url='https://controlled-model.test',llm_timeout_ms=60000,llm_temperature=0.2,llm_max_tokens=500,agent_backend_url='http://192.168.16.132:9001')
        original = httpx.AsyncClient
        def model(call):
            payload = json.loads(call.content)
            tools = [message for message in payload['messages'] if message['role']=='tool']
            if tools:
                assert json.loads(tools[-1]['content'])['records'][0]['id']=='C1'
                reply = dict(content=json.dumps(dict(answer='记录提到明天汇报进度，负责人待确认 [C1]。',evidence_status='supported'),ensure_ascii=False))
            else:
                reply = dict(content=None,tool_calls=[dict(id='read-1',type='function',function=dict(name='read_meeting_records',arguments='{"source":"chat"}'))])
            return httpx.Response(200,json=dict(choices=[dict(message=reply)]))
        def factory(*arguments,**options):
            if 'base_url' not in options:
                options['transport'] = httpx.MockTransport(model)
            return original(*arguments,**options)
        with patch('meeting_agent.httpx.AsyncClient',factory):
            agent = MeetingAgent(settings)
            for index,connection in enumerate((first,second)):
                await send(connection,type='agent_grant',request_id='personal')
                grant = await receive(connection,'agent_grant')
                query = MeetingAgentRequest(message='我的个人问题'+str(index),access_token=grant['token'],thread_id=secrets.token_hex(16))
                result = await agent.run(query)
                assert result['sources'][0]['id']=='C1' and result['steps'][0]['status']=='succeeded'
                await send(connection,type='chat_history',room=room,session_id=session,after_seq=0,limit=100,request_id='private-check')
                history = await receive(connection,'chat_history')
                assert len(history['messages'])==1 and '个人问题' not in history['messages'][0]['content']
            await send(second,type='leave')
            await send(second,type='ping')
            await receive(second,'pong')
            try:
                await agent.run(query)
            except AgentError as error:
                assert error.status==401
            else:
                raise AssertionError('Departed member retained access')
        print(json.dumps(dict(ok=True,room=room,real_go_mysql=True,controlled_llm=True,two_private_questions=True,citations=True,leave_revoked=True)))
    finally:
        for connection in (first,second):
            if connection:
                await connection.close()


if __name__=='__main__':
    asyncio.run(run())
