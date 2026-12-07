import argparse
import json
import re
import subprocess


def query(statement):
    return subprocess.run(['mysql','--no-defaults','--protocol=socket','--user=root','--batch','--skip-column-names','smartmeet'],input=statement,text=True,capture_output=True,check=True).stdout.strip()


def require(condition):
    if not condition:
        raise SystemExit('Synthetic scope or expected row counts differ; no cleanup approved')


parser=argparse.ArgumentParser()
parser.add_argument('--nonce',required=True)
parser.add_argument('--cleanup',action='store_true')
arguments=parser.parse_args()
if not re.fullmatch(r'[0-9a-f]{8}',arguments.nonce):
    raise SystemExit('Invalid exact synthetic test identity')
rooms=','.join("'d6_smoke_"+arguments.nonce+suffix+"'" for suffix in ('_one','_two'))
users=','.join("'rtc_smoke_"+arguments.nonce+suffix+"'" for suffix in ('a','b','c'))
sessions=query('SELECT id FROM meeting_sessions WHERE room IN ('+rooms+');').splitlines()
require(len(sessions)==3 and all(re.fullmatch(r'[A-Z2-7]{26}',session) for session in sessions))
scope=','.join("'"+session+"'" for session in sessions)
require(query('SELECT COUNT(*) FROM meeting_participants WHERE session_id IN ('+scope+') AND actor_user NOT IN ('+users+');')=='0')
require(query("SELECT COUNT(*) FROM meeting_archives WHERE session_id IN ("+scope+") AND state<>'ended';")=='0')
for table,count in (('meeting_chat_messages',2),('meeting_private_assistant_turns',1),('meeting_participants',4),('meeting_archives',3),('meeting_summaries',0),('meeting_minutes',0)):
    require(query('SELECT COUNT(*) FROM '+table+' WHERE session_id IN ('+scope+');')==str(count))
if arguments.cleanup:
    query('START TRANSACTION; '+''.join('DELETE FROM '+table+' WHERE session_id IN ('+scope+');' for table in ('meeting_minutes','meeting_summaries','meeting_private_assistant_turns','meeting_transcripts','meeting_chat_messages'))+'DELETE FROM meeting_sessions WHERE id IN ('+scope+');DELETE FROM meeting_events WHERE room IN ('+rooms+') AND actor_user IN ('+users+');DELETE FROM user_profiles WHERE actor_user IN ('+users+');DELETE FROM users WHERE user IN ('+users+');COMMIT;')
print(json.dumps(dict(ok=True,meetings=3,participants=4,shared_messages=2,private_turns=1,cleanup=arguments.cleanup)))
