import argparse
import json
import re
import subprocess


def require(condition):
    if not condition:
        raise SystemExit('Synthetic test scope or archived state does not match; no cleanup approved')


def query(statement):
    return subprocess.run(['mysql','--no-defaults','--protocol=socket','--user=root','--batch','--skip-column-names','smartmeet'],input=statement,text=True,capture_output=True,check=True).stdout.strip()


parser=argparse.ArgumentParser()
parser.add_argument('--room',action='append',required=True)
parser.add_argument('--cleanup',action='store_true')
arguments=parser.parse_args()
rooms=sorted(set(arguments.room))
for room in rooms:
    require(re.fullmatch(r'rtc_smoke_[0-9a-f]{8}',room) is not None)
scopes=[]
for room in rooms:
    rows=query("SELECT s.id,a.state FROM meeting_sessions s JOIN meeting_archives a ON a.session_id=s.id WHERE s.room='"+room+"';").splitlines()
    require(len(rows)==1)
    fields=rows[0].split('\t')
    require(len(fields)==2 and re.fullmatch(r'[A-Z2-7]{26}',fields[0]) is not None and fields[1]=='ended')
    session=fields[0]
    users=','.join("'"+room+suffix+"'" for suffix in ('a','b'))
    require(query("SELECT COUNT(*) FROM meeting_participants WHERE session_id='"+session+"' AND actor_user NOT IN ("+users+");")=='0')
    require(query("SELECT COUNT(*) FROM meeting_participants WHERE session_id='"+session+"';")=='2')
    scopes.append((room,session,users))
if arguments.cleanup:
    statements=['START TRANSACTION;']
    for room,session,users in scopes:
        statements.extend("DELETE FROM "+table+" WHERE session_id='"+session+"';" for table in ('meeting_minutes','meeting_summaries','meeting_private_assistant_turns','meeting_transcripts','meeting_chat_messages'))
        statements.append("DELETE FROM meeting_sessions WHERE id='"+session+"';")
        statements.append("DELETE FROM meeting_events WHERE room='"+room+"' AND actor_user IN ("+users+");")
        statements.append('DELETE FROM user_profiles WHERE actor_user IN ('+users+');')
        statements.append('DELETE FROM users WHERE user IN ('+users+');')
    query(''.join(statements)+'COMMIT;')
print(json.dumps(dict(ok=True,archived_synthetic_rooms=len(scopes),participants=2*len(scopes),cleanup=arguments.cleanup)))
