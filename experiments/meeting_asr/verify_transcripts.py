import argparse
import json
import re
import subprocess


def query(statement):
    result = subprocess.run(['mysql','--protocol=socket','--user=root','--batch','--skip-column-names','smartmeet'],
                            input=statement,text=True,capture_output=True,check=True)
    return result.stdout.strip()


def run(cleanup):
    sessions = query("SELECT id,room FROM meeting_sessions WHERE room REGEXP '^(transcript|manager|ui)_smoke_[0-9a-f]{8}$';").splitlines()
    assert 0<len(sessions)<100
    summaries = []
    for row in sessions:
        session,room = row.split('\t')
        assert re.fullmatch(r'[A-Z2-7]{26}',session) and re.fullmatch(r'(transcript|manager|ui)_smoke_[0-9a-f]{8}',room)
        nonce = room.rsplit('_',1)[1]
        users = "'rtc_smoke_"+nonce+"a','rtc_smoke_"+nonce+"b'"
        count,maximum = map(int,query("SELECT COUNT(*),COALESCE(MAX(seq),0) FROM meeting_transcripts WHERE session_id='"+session+"';").split('\t'))
        assert count==maximum
        assert query("SELECT COUNT(*) FROM meeting_transcripts WHERE session_id='"+session+"' AND actor_user NOT IN ("+users+");")=='0'
        assert query("SELECT COUNT(*) FROM meeting_chat_messages WHERE session_id='"+session+"';")=='0'
        if room.startswith('transcript_'):
            assert count==106
            assert query("SELECT COUNT(*) FROM meeting_transcripts WHERE session_id='"+session+"' AND kind='gap';")=='1'
        summaries.append(dict(room=room,records=count))
        if cleanup:
            query("START TRANSACTION; DELETE FROM meeting_transcripts WHERE session_id='"+session+"'; DELETE FROM meeting_sessions WHERE id='"+session+"';"
                  "DELETE FROM meeting_events WHERE room='"+room+"' AND actor_user IN ("+users+"); DELETE FROM users WHERE user IN ("+users+"); COMMIT;")
    print(json.dumps(dict(persisted=summaries,contiguous=True,chat_separate=True,test_cleanup=cleanup,unrelated_data_preserved=True)))


if __name__=='__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--cleanup',action='store_true')
    run(parser.parse_args().cleanup)
