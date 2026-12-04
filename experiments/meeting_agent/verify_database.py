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
requested_room = parser.parse_args().room
assert re.fullmatch(r'agent_smoke_[0-9a-f]{8}',requested_room)
sessions = query("SELECT id,room FROM meeting_sessions WHERE room='"+requested_room+"';").splitlines()
assert len(sessions) == 1
for row in sessions:
    session,room = row.split('\t')
    assert re.fullmatch(r'[A-Z2-7]{26}',session) and re.fullmatch(r'agent_smoke_[0-9a-f]{8}',room)
    nonce = room.rsplit('_',1)[1]
    users = "'rtc_smoke_"+nonce+"a','rtc_smoke_"+nonce+"b'"
    assert query("SELECT COUNT(*) FROM meeting_chat_messages WHERE session_id='"+session+"';")=='1'
    assert query("SELECT COUNT(*) FROM meeting_chat_messages WHERE session_id='"+session+"' AND msg_id='fact' AND actor_user='rtc_smoke_"+nonce+"a';")=='1'
    assert query("SELECT COUNT(*) FROM meeting_transcripts WHERE session_id='"+session+"';")=='0'
    query("START TRANSACTION; DELETE FROM meeting_chat_messages WHERE session_id='"+session+"'; DELETE FROM meeting_sessions WHERE id='"+session+"';"
          "DELETE FROM meeting_events WHERE room='"+room+"' AND actor_user IN ("+users+"); DELETE FROM users WHERE user IN ("+users+"); COMMIT;")
print(json.dumps(dict(sessions_checked=len(sessions),private_questions_not_in_chat=True,test_cleanup=True,unrelated_data_preserved=True)))
