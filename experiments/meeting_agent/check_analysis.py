import argparse
import asyncio
import json
from pathlib import Path
import re
import secrets
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'experiments'/'meeting_asr'))
sys.path.insert(0,str(ROOT/'experiments'/'shared_ai'))
from check_shared import join, send
from check_server import receive


async def run(endpoint, artifact):
    artifact = artifact.resolve()
    allowed = (ROOT/'build').resolve()
    if not artifact.is_relative_to(allowed):
        raise ValueError('Evaluation artifacts must remain under the ignored build directory')
    artifact.parent.mkdir(parents=True,exist_ok=True)
    nonce, password = secrets.token_hex(4), secrets.token_hex(16)
    room = 'quality_smoke_'+nonce
    host = guest = None
    print(json.dumps(dict(test_room=room)),flush=True)
    try:
        host, session = await join(endpoint,'rtc_smoke_'+nonce+'a',password,room)
        fact = '本次讨论四个问题：6G 时代音视频技术方向；音视频岗位会否缩水；AI 会令程序员岗位缩减百分之多少、未来是否还有程序员；音视频与图像处理和 AI 的结合方向。尚无统计数据或已达成的决策。'
        for number in range(1,26):
            await send(host,type='chat',room=room,msg_id='early-fact' if number == 1 else 'filler-'+str(number),content=fact if number == 1 else '暂无新增观点或决策。')
            await receive(host,'chat')
        guest, other = await join(endpoint,'rtc_smoke_'+nonce+'b',password,room)
        assert session == other
        for mode in ('general','project'):
            await send(guest,type='ai_request',request_id='retired-'+mode,room=room,session_id=session,
                       thread_id=secrets.token_hex(16),mode=mode,message='retired mode check',history=[])
            retired = await receive(guest,'ai_error')
            assert retired['code'] == 'assistant_mode_retired'
        await send(guest,type='ai_request',request_id='analysis',room=room,session_id=session,thread_id=secrets.token_hex(16),
                   mode='meeting',message='请分析刚刚讨论的各个主要问题，给出你的判断、理由、限制及具体建议；不要只复述主题，也不要把分析当成会议结论。没有可靠依据的岗位缩减比例不要编造。',history=[])
        answer = await receive(guest,'ai_answer',190)
        artifact.write_text(answer.get('answer',''),encoding='utf-8')
        artifact.with_suffix('.json').write_text(json.dumps({key:answer.get(key) for key in ('ok','answer_status','validation','coverage')},ensure_ascii=False,indent=2),encoding='utf-8')
        print(json.dumps(dict(answer_status=answer.get('answer_status'),validation=answer.get('validation'))),flush=True)
        assert answer['ok'] and answer['answer_status'] == 'answered'
        assert any(item['id'] == 'C1' for item in answer['sources'])
        body = answer['answer']
        assert all(topic in body for topic in ('6G','音视频','程序员','图像','AI'))
        assert any(word in body for word in ('建议','实验','验证','指标'))
        assert any(word in body for word in ('无法','不能','缺乏','不足','不确定'))
        assert not re.search(r'\d+(?:\.\d+)?\s*[%％]',body)
        assert any(word in body for word in ('非会议结论','不是会议结论','不代表会议结论'))
        print(json.dumps(dict(ok=True,room=room,real_model=True,early_topic_cited=True,multiple_topics=True,
                              no_fabricated_percentages=True,analysis_separated=True,legacy_modes_rejected=True,artifact=str(artifact))),flush=True)
    finally:
        for connection in (host,guest):
            if connection:
                await connection.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--endpoint',default='ws://192.168.16.132:9001')
    parser.add_argument('--live-llm',action='store_true',help='Explicitly enable one paid synthetic analysis request')
    parser.add_argument('--artifact',type=Path,default=ROOT/'build/asr/meeting-analysis-evaluation.md')
    options = parser.parse_args()
    if not options.live_llm:
        parser.error('--live-llm explicitly enables provider billing')
    asyncio.run(run(options.endpoint,options.artifact))
