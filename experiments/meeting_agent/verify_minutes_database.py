import argparse
import json
import re
import subprocess


def query(statement):
    result = subprocess.run(['mysql','--protocol=socket','--user=root','--batch','--skip-column-names','smartmeet'],
                            input=statement,text=True,capture_output=True,check=True)
    return result.stdout.strip()


parser = argparse.ArgumentParser()
parser.add_argument('--room',required=True)
arguments = parser.parse_args()
room = arguments.room
assert re.fullmatch(r'minutes_smoke_[0-9a-f]{8}',room)
nonce = room.rsplit('_',1)[1]
session = query("SELECT id FROM meeting_sessions WHERE room='"+room+"';")
assert re.fullmatch(r'[A-Z2-7]{26}',session)
for table, count in (('meeting_chat_messages',2),('meeting_transcripts',0),('meeting_private_assistant_turns',0),('meeting_summaries',1),('meeting_minutes',2)):
    assert query("SELECT COUNT(*) FROM "+table+" WHERE session_id='"+session+"';") == str(count)
assert query("SELECT GROUP_CONCAT(revision ORDER BY revision) FROM meeting_minutes WHERE session_id='"+session+"';") == '1,2'
assert query("SELECT COUNT(DISTINCT summary_id) FROM meeting_minutes WHERE session_id='"+session+"';") == '1'
assert query("SELECT COUNT(*) FROM meeting_minutes WHERE session_id='"+session+"' AND actor_user='rtc_smoke_"+nonce+"a';") == '2'
users = ','.join("'rtc_smoke_"+nonce+suffix+"'" for suffix in ('a','b','c'))
query("START TRANSACTION; DELETE FROM meeting_minutes WHERE session_id='"+session+"'; DELETE FROM meeting_summaries WHERE session_id='"+session+"';"
      "DELETE FROM meeting_chat_messages WHERE session_id='"+session+"'; DELETE FROM meeting_sessions WHERE id='"+session+"';"
      "DELETE FROM meeting_events WHERE room='"+room+"' AND actor_user IN ("+users+"); DELETE FROM users WHERE user IN ("+users+"); COMMIT;")
print(json.dumps(dict(ok=True,manual_revisions=2,shared_summaries=1,public_messages=2,private_turns=0,append_only=True,test_only_cleanup=True)))
