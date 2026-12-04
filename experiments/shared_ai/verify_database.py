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
parser.add_argument('--expect-complete', action='store_true')
parser.add_argument('--expect-vad', action='store_true')
arguments = parser.parse_args()
room = arguments.room
assert re.fullmatch(r'shared_smoke_[0-9a-f]{8}', room)
nonce = room.rsplit('_', 1)[1]
session = query("SELECT id FROM meeting_sessions WHERE room='" + room + "';")
assert re.fullmatch(r'[A-Z2-7]{26}', session)
chats = int(query("SELECT COUNT(*) FROM meeting_chat_messages WHERE session_id='" + session + "';"))
speech = int(query("SELECT COUNT(*) FROM meeting_transcripts WHERE session_id='" + session + "' AND kind='speech';"))
private = int(query("SELECT COUNT(*) FROM meeting_private_assistant_turns WHERE session_id='" + session + "';"))
if arguments.expect_complete:
    assert chats == 1 and speech > 0 and private == 1
if arguments.expect_vad:
    assert chats == 1 and speech >= 2 and private == 0
    assert query("SELECT COUNT(*) FROM meeting_transcripts WHERE session_id='"+session+"' AND kind='speech' AND (duration_ms<100 OR duration_ms>8000);") == '0'
users = "'rtc_smoke_" + nonce + "a','rtc_smoke_" + nonce + "b'"
query("START TRANSACTION; DELETE FROM meeting_private_assistant_turns WHERE session_id='" + session + "'; DELETE FROM meeting_transcripts WHERE session_id='" + session + "';"
      "DELETE FROM meeting_chat_messages WHERE session_id='" + session + "'; DELETE FROM meeting_sessions WHERE id='" + session + "';"
      "DELETE FROM meeting_events WHERE room='" + room + "' AND actor_user IN (" + users + "); DELETE FROM users WHERE user IN (" + users + "); COMMIT;")
print(json.dumps(dict(chat_rows=chats, speech_rows=speech, private_pairs=private, checked=arguments.expect_complete or arguments.expect_vad, test_room_only_cleanup=True)))
