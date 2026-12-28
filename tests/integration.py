"""End-to-end local rollout -> service -> mock or (explicitly enabled) USB device."""
from pathlib import Path
import json, os, sqlite3, subprocess, sys, tempfile, time
from codex import append, meta, event, line

exe=Path(sys.argv[1]).resolve()
hardware='--usb' in sys.argv
def sample():
    reader=Path('build/read').resolve()
    return subprocess.check_output([reader],text=True)
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    base=Path(tmp)
    app=base/'app'
    sessions=base/'sessions'
    sessions.mkdir()
    env=dict(os.environ,YK_HOME=str(app),CODEX_HOME=tmp,YK_MOCK='0' if hardware else '1')
    env.pop('YK_NO_SOURCE',None)
    def ctl(*args):
        return subprocess.check_output([exe,'ctl',*args],env=env,text=True,timeout=7)
    def expect(name,timeout=4,sessions=None):
        deadline=time.monotonic()+timeout
        while time.monotonic()<deadline:
            state=json.loads(ctl('status'))
            if state['active']==name and (sessions is None or state['sessions']==sessions):
                print(name,flush=True)
                return
            time.sleep(.06)
        raise AssertionError(state)
    db=sqlite3.connect(base/'state_5.sqlite')
    db.execute("PRAGMA journal_mode=WAL")
    db.execute("CREATE TABLE thread_read_receipts(thread_id TEXT PRIMARY KEY,first_unread_turn TEXT,last_published_turn TEXT)")
    db.execute("INSERT INTO thread_read_receipts VALUES('primary','turnA','turnA')")
    db.commit()
    if hardware: original=sample()
    subprocess.run([exe,'start'],env=env,check=True)
    try:
        info=json.loads(ctl('status'))
        assert info['source'] and info['device']=='ready', info
        file=sessions/'rollout-session_edited.jsonl'
        append(file,meta('primary',thread_source='user',source='vscode'),event('task_started','turnA',collaboration_mode_kind='plan'))
        expect('running')
        if hardware:
            assert '148 153' in sample()
            time.sleep(1)
        append(file,line('response_item',type='function_call',name='request_user_input',call_id='ask'))
        expect('waiting')
        if hardware:
            assert '30 240' in sample()
            time.sleep(1)
        append(file,line('response_item',type='function_call_output',call_id='ask'))
        expect('running')
        append(file,event('task_complete','turnA'))
        expect('done')
        if hardware: assert '85 220' in sample()
        expect('idle',7,sessions=[{'id':'primary','state':'unread'}])
        if hardware: assert sample()==original
        db.execute("UPDATE thread_read_receipts SET first_unread_turn=NULL")
        db.commit()
        expect('idle',sessions=[])
        append(file,event('task_started','turnB'),event('task_complete','turnB',error={'type':'test'}))
        expect('error')
        if hardware:
            assert '0 240' in sample()
            time.sleep(1)
        ctl('ack','primary')
        expect('idle')
    finally:
        ctl('stop')
        time.sleep(.25)
        db.close()
        if hardware: assert sample()==original
    print("End-to-end integration passed. USB:",hardware)
