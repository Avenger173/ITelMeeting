import argparse
import json
import re
import subprocess


def query(statement):
    result = subprocess.run(['mysql', '--protocol=socket', '--user=root', '--batch', '--skip-column-names', 'smartmeet'],
                            input=statement, text=True, capture_output=True, check=True)
    return result.stdout.strip()


parser = argparse.ArgumentParser()
parser.add_argument('--room', required=True)
room = parser.parse_args().room
assert re.fullmatch(r'private_smoke_[0-9a-f]{8}', room)
nonce = room.rsplit('_', 1)[1]
sessions = query("SELECT id FROM meeting_sessions WHERE room='" + room + "';").splitlines()
assert len(sessions) == 1 and re.fullmatch(r'[A-Z2-7]{26}', sessions[0])
session = sessions[0]
first, second = 'rtc_smoke_' + nonce + 'a', 'rtc_smoke_' + nonce + 'b'
assert query("SELECT COUNT(*) FROM meeting_private_assistant_turns WHERE session_id='" + session + "' AND actor_user='" + first + "';") == '13'
assert query("SELECT COUNT(*) FROM meeting_private_assistant_turns WHERE session_id='" + session + "' AND actor_user='" + second + "';") == '2'
assert query("SELECT COUNT(*) FROM meeting_private_assistant_turns WHERE session_id='" + session + "' AND (actor_user NOT IN ('" + first + "','" + second + "') OR ts_ms<=0 OR id<=0);") == '0'
for table in ('meeting_chat_messages', 'meeting_transcripts'):
    assert query("SELECT COUNT(*) FROM " + table + " WHERE session_id='" + session + "';") == '0'
query("START TRANSACTION; DELETE FROM meeting_private_assistant_turns WHERE session_id='" + session + "'; DELETE FROM meeting_sessions WHERE id='" + session + "';"
      "DELETE FROM meeting_events WHERE room='" + room + "' AND actor_user IN ('" + first + "','" + second + "'); DELETE FROM users WHERE user IN ('" + first + "','" + second + "'); COMMIT;")
print(json.dumps(dict(real_mysql=True, stored_pairs=15, forged_identity_ignored=True, public_records_empty=True, test_room_only_cleanup=True)))
