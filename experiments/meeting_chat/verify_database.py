import json
import re
import subprocess


def query(statement):
    result = subprocess.run(['mysql', '--protocol=socket', '--user=root', '--batch', '--skip-column-names', 'smartmeet'],
                            input=statement, text=True, capture_output=True, check=True)
    return result.stdout.strip()


sessions = query("SELECT id,room,last_seq FROM meeting_sessions WHERE room REGEXP '^chat_smoke_[0-9a-f]{8}$';").splitlines()
assert 0 < len(sessions) < 100
for row in sessions:
    session, room, last_seq = row.split('\t')
    assert re.fullmatch(r'[A-Z2-7]{26}', session) and re.fullmatch(r'chat_smoke_[0-9a-f]{8}', room)
    nonce = room.removeprefix('chat_smoke_')
    users = "'rtc_smoke_"+nonce+"a','rtc_smoke_"+nonce+"b'"
    assert query("SELECT COUNT(*) FROM meeting_chat_messages WHERE session_id='"+session+"' AND actor_user NOT IN ("+users+");") == '0'
    count, maximum = query("SELECT COUNT(*),COALESCE(MAX(seq),0) FROM meeting_chat_messages WHERE session_id='"+session+"';").split('\t')
    assert int(last_seq) == int(count) == int(maximum) and int(last_seq) >= 106
print(json.dumps(dict(persisted_sessions=len(sessions), contiguous_sequences=True, unrelated_data_preserved=True)))

for row in sessions:
    session, room, last_seq = row.split('\t')
    nonce = room.removeprefix('chat_smoke_')
    users = "'rtc_smoke_"+nonce+"a','rtc_smoke_"+nonce+"b'"
    query("START TRANSACTION; DELETE FROM meeting_chat_messages WHERE session_id='"+session+"';"
          "DELETE FROM meeting_sessions WHERE id='"+session+"';"
          "DELETE FROM meeting_events WHERE room='"+room+"' AND actor_user IN ("+users+");"
          "DELETE FROM users WHERE user IN ("+users+"); COMMIT;")
print('Temporary chat test records and accounts cleaned up.')
