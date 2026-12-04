import argparse
import asyncio
import json
from pathlib import Path
import secrets
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'experiments'/'meeting_asr'))
sys.path.insert(0,str(ROOT/'experiments'/'shared_ai'))
from check_shared import join, send
from check_server import receive


async def run(endpoint):
    nonce, password = secrets.token_hex(4), secrets.token_hex(16)
    room = 'quality_smoke_'+nonce
    first = second = None
    print(json.dumps(dict(test_room=room)),flush=True)
    try:
        first, session = await join(endpoint,'rtc_smoke_'+nonce+'a',password,room)
        await send(first,type='chat',room=room,msg_id='early-fact',content='本次组会确定周五汇报 WebRTC 测试结果，负责人和具体时间待确认。')
        await receive(first,'chat')
        for index in range(2,26):
            await send(first,type='chat',room=room,msg_id='filler-'+str(index),content='测试占位：此条没有新增决策。')
            await receive(first,'chat')
        second, other_session = await join(endpoint,'rtc_smoke_'+nonce+'b',password,room)
        assert session == other_session
        answers = []
        for index, connection in enumerate((first,second)):
            thread = secrets.token_hex(16)
            await send(connection,type='ai_request',request_id='quality-'+str(index),room=room,session_id=session,
                       thread_id=thread,mode='meeting',message='主要讲了什么？最早确定的汇报安排是什么？请引用来源，不猜负责人或具体时刻。',history=[])
            answer = await receive(connection,'ai_answer',190)
            assert answer['ok'] and answer['answer_status'] == 'answered'
            assert answer['memory_eligible'] and answer['validation']['citation_status'] == 'valid'
            assert any(item['id'] == 'C1' for item in answer['sources'])
            assert any(item['source'] == 'chat' and item['complete'] and item['read_records'] == 25 for item in answer['coverage'])
            answers.append(answer)
        history = [dict(role='user',content='最早确定的汇报安排是什么？'),dict(role='assistant',content=answers[-1]['answer'][:3500])]
        await send(second,type='ai_request',request_id='quality-followup',room=room,session_id=session,
                   thread_id=thread,mode='meeting',message='你说你的看法',history=history)
        followup = await receive(second,'ai_answer',190)
        assert followup['ok'] and followup['answer_status'] == 'answered'
        assert any(item['id'] == 'C1' for item in followup['sources'])
        assert any(word in followup['answer'] for word in ('建议','我认为','我的分析','我的看法'))
        assert '如果你希望我继续' not in followup['answer']
        await send(second,type='chat_history',room=room,session_id=session,after_seq=0,limit=100,request_id='public-check')
        public = await receive(second,'chat_history')
        assert len(public['messages']) == 25
        print(json.dumps(dict(ok=True,room=room,real_llm_questions=3,silent_late_member=True,
                              early_fact_cited=True,followup=True,shared_record_coverage=True,
                              private_questions_not_in_chat=True,no_real_audio_accuracy_claim=True)),flush=True)
    finally:
        for connection in (first,second):
            if connection:
                await connection.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    parser.add_argument('--live-llm',action='store_true',help='Explicitly enable three paid synthetic model questions')
    options = parser.parse_args()
    if not options.live_llm:
        parser.error('Use unit tests for offline checks; --live-llm explicitly enables provider billing')
    asyncio.run(run(options.endpoint))
