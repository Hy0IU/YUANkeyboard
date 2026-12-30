"""Exercise the service lifecycle with real Codex file watches and a mock keyboard."""
from pathlib import Path
import json, os, sqlite3, subprocess, sys, tempfile, time
from codex import append, meta, event, ask_async, reply

exe=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    root=Path(tmp)
    sessions=root/'sessions'
    sessions.mkdir()
    env=dict(os.environ, YK_HOME=tmp+'/service', CODEX_HOME=tmp, YK_MOCK='1')
    env.pop('YK_NO_SOURCE',None)
    def ctl(*args):
        return subprocess.check_output([exe,'ctl',*args],env=env,text=True,timeout=5)
    def status():
        return json.loads(ctl('status'))
    def expect(active, sleeping=False):
        s=status()
        assert s['pid']==pid and s['sleeping']==sleeping, s
        assert s['source']!=sleeping and s['active']==active, s
        return {r['id']:r for r in s['sessions']}

    db=sqlite3.connect(root/'state_5.sqlite')
    db.execute('CREATE TABLE threads(id TEXT, title TEXT)')
    db.execute("INSERT INTO threads VALUES('a','Alpha')")
    db.execute('CREATE TABLE thread_read_receipts(thread_id TEXT, last_published_turn TEXT, first_unread_turn TEXT)')
    db.commit()
    a=sessions/'rollout-a.jsonl'
    b=sessions/'rollout-b.jsonl'
    append(a,meta('a'),event('task_started','a1'))
    subprocess.run([exe,'start'],env=env,check=True)
    try:
        pid=status()['pid']
        expect('running')
        cfg=status()['lights']
        cfg['done']['seconds']=cfg['error']['seconds']=1
        ctl('save',' '.join(str(v) for l in cfg.values() for k,v in l.items() if k!='idleSeconds')+' 2')
        ctl('preview running 55 66 77 88 1 99')
        ctl('mock-sleep')
        ctl('mock-sleep')
        assert not status()['preview']
        ctl('mock-wake')
        ctl('mock-wake')
        expect('running')  # unchanged blue must return without a new Codex event
        ctl('mock-sleep')
        append(a,ask_async('q'))
        append(b,meta('b'),event('task_started','b1'))
        time.sleep(.35)
        assert set(expect('running', True))=={'a'}
        ctl('mock-wake')
        assert expect('waiting')['b']['state']=='running'
        ctl('mock-sleep')
        append(a,reply('q'))
        append(b,event('task_complete','b1'))
        time.sleep(1.2)
        ctl('mock-wake')
        assert expect('running')['b']['state']=='unread' # no replay of an expired flash
        ctl('mock-sleep')
        db.execute("INSERT INTO thread_read_receipts VALUES('b','b1',NULL)")
        db.commit()
        append(b,event('task_started','b2'),event('task_complete','b2',error={'message':'failed'}))
        ctl('mock-wake')
        expect('error')
        ctl('mock-sleep')
        time.sleep(1.1)
        ctl('mock-wake')
        expect('errorUnread')
        ctl('mock-sleep')
        db.execute("UPDATE thread_read_receipts SET last_published_turn='b2'")
        db.commit()
        ctl('mock-wake')
        assert set(expect('running'))=={'a'}
        ctl('arm a')
        ctl('mock-sleep')
        append(a,event('task_complete','a1'))
        append(b,event('task_started','b3'),ask_async('new'))
        time.sleep(1.1)
        ctl('mock-wake')
        assert expect('pinned')['a']['priority']=='held'
        ctl('pause')
        ctl('mock-sleep')
        ctl('mock-wake')
        assert status()['paused']
        ctl('resume')
        expect('pinned')
        ctl('mock-click Alpha')
        expect('waiting')
        ctl('mock-sleep')
        append(b,event('turn_aborted','b3'))
        ctl('mock-wake')
        expect('idle')
        # The post-wake file subscription is still live.
        append(a,event('task_started','a2'))
        for _ in range(50):
            if status()['active']=='running': break
            time.sleep(.04)
        expect('running')
        ctl('mock-sleep')
        sessions.rename(root/'unavailable')
        ctl('mock-wake')
        assert not status()['source']
        (root/'unavailable').rename(sessions)
        append(a,event('task_complete','a2'))
        for _ in range(60):
            if status()['source']: break
            time.sleep(.05)
        assert status()['active'] in ['done','extended'] and status()['source']
        ctl('mock-sleep')
        time.sleep(2.2)
        ctl('mock-wake')
        expect('idle')
        ctl('mock-sleep')
    finally:
        ctl('stop')
        db.close()
print('Sleep/wake reconciliation, reminders, manual pause and delayed source passed.')
