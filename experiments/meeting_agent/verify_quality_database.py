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
parser.add_argument('--cleanup',action='store_true')
options = parser.parse_args()
room = options.room
assert re.fullmatch(r'quality_smoke_[0-9a-f]{8}',room)
sessions = query("SELECT id FROM meeting_sessions WHERE room='"+room+"';").splitlines()
assert len(sessions) == 1 and re.fullmatch(r'[A-Z2-7]{26}',sessions[0])
session = sessions[0]
nonce = room.rsplit('_',1)[1]
users = "'rtc_smoke_"+nonce+"a','rtc_smoke_"+nonce+"b'"
assert query("SELECT COUNT(*) FROM meeting_chat_messages WHERE session_id='"+session+"';") == '25'
assert query("SELECT COUNT(*) FROM meeting_chat_messages WHERE session_id='"+session+"' AND seq=1 AND msg_id='early-fact';") == '1'
for table in ('meeting_transcripts','meeting_private_assistant_turns'):
    assert query("SELECT COUNT(*) FROM "+table+" WHERE session_id='"+session+"';") == '0'
if options.cleanup:
    query("START TRANSACTION; DELETE FROM meeting_chat_messages WHERE session_id='"+session+"'; DELETE FROM meeting_sessions WHERE id='"+session+"';"
          "DELETE FROM meeting_events WHERE room='"+room+"' AND actor_user IN ("+users+"); DELETE FROM users WHERE user IN ("+users+"); COMMIT;")
print(json.dumps(dict(ok=True,public_messages=25,private_questions_not_in_chat=True,test_room_only_cleanup=options.cleanup)))
