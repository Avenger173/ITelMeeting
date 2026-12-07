import argparse
import json
import re
import subprocess

def query(sql):
    return subprocess.run(['mysql','--protocol=socket','--user=root','--batch','--skip-column-names','smartmeet'],input=sql,text=True,capture_output=True,check=True).stdout.strip()

parser=argparse.ArgumentParser();parser.add_argument('--room',required=True);room=parser.parse_args().room
assert re.fullmatch(r'archive_smoke_[0-9a-f]{8}',room)
nonce=room.rsplit('_',1)[1]
sessions=query("SELECT id FROM meeting_sessions WHERE room='"+room+"';").splitlines()
assert len(sessions)==2 and all(re.fullmatch(r'[A-Z2-7]{26}',identity) for identity in sessions)
scope=','.join("'"+identity+"'" for identity in sessions)
for table,count in (('meeting_chat_messages',9),('meeting_summaries',1),('meeting_minutes',1),('meeting_private_assistant_turns',1),('meeting_participants',3),('meeting_archives',2)):
    assert query('SELECT COUNT(*) FROM '+table+' WHERE session_id IN ('+scope+');')==str(count)
users=','.join("'rtc_smoke_"+nonce+suffix+"'" for suffix in ('a','b','c'))
query('START TRANSACTION; '+''.join('DELETE FROM '+table+' WHERE session_id IN ('+scope+');' for table in ('meeting_minutes','meeting_summaries','meeting_private_assistant_turns','meeting_chat_messages'))+'DELETE FROM meeting_sessions WHERE id IN ('+scope+');'+"DELETE FROM meeting_events WHERE room='"+room+"' AND actor_user IN ("+users+");DELETE FROM users WHERE user IN ("+users+');COMMIT;')
print(json.dumps(dict(ok=True,meetings=2,participants=3,private_turns=1,shared_summary=1,minutes=1,test_only_cleanup=True)))
