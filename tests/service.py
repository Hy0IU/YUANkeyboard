"""Isolated service/IPC tests. No physical keyboard or actual Codex data."""
import json, os, sqlite3, subprocess, sys, tempfile, time
from pathlib import Path

exe = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    root = Path(tmp)
    home = root/'app'
    env = dict(os.environ, YK_HOME=str(home), CODEX_HOME=tmp, YK_MOCK='1', YK_NO_SOURCE='1')
    def call(*args, ok=True):
        r = subprocess.run([exe, *args], env=env, capture_output=True, text=True, timeout=8)
        assert (r.returncode == 0)==ok, (args, r)
        return r.stdout
    def send(s,ok=True): return call('ctl', s,ok=ok)
    def status(): return json.loads(send('status'))
    def start():
        call('start')
        return status()['pid']
    def stop():
        send('stop')
        for _ in range(100):
            if not (home/'yk.sock').exists(): return
            time.sleep(.02)
        raise RuntimeError('daemon failed to stop')
    db=sqlite3.connect(root/'state_5.sqlite')
    db.execute('PRAGMA journal_mode=WAL')
    db.execute('CREATE TABLE thread_read_receipts(thread_id TEXT PRIMARY KEY,first_unread_turn TEXT,last_published_turn TEXT)')
    db.execute("INSERT INTO thread_read_receipts VALUES('s','turn','turn')")
    db.commit()
    try:
        pid=start()
        assert start()==pid
        assert json.loads(send('status-sidebar'))['sidebar']=='off'
        send('request-sidebar-access',False)
        assert status()['active']=='idle'
        send('event s running')
        send('event t waiting')
        send('ack all')
        assert status()['active']=='waiting'
        send('event t cancel')
        assert status()['active']=='running'
        send('pause')
        assert status()['paused']
        send('preview done 85 255 180 55 1 20')
        assert status()['preview']
        send('updatepreview done 85 255 180 55 1 50')
        send('updatepreview running 85 255 153 55 1 20')
        assert status()['lights']['running']['hue']==148
        send('cancelpreview')
        send('updatepreview running 85 255 153 55 1 20',False)
        assert not status()['preview']
        send('resume')
        config=status()['lights']
        assert config['done']['seconds']==5
        config['done']['seconds']=1
        assert config['done']['idleSeconds']==30
        # Old settings contain only four groups of six numbers.
        legacy=' '.join(str(i) for l in config.values() for k,i in l.items() if k!='idleSeconds')
        send('save '+legacy)
        stop()
        start()
        assert status()['lights']==config
        for invalid in ['301', '-1', '45 9', '10s']:
            send('save '+legacy+' '+invalid,False)
        config['done']['idleSeconds']=7
        send('save '+legacy+' 7')
        send('event s done turn')
        assert status()['active']=='done'
        time.sleep(1.15)
        after=status()
        assert after['active']=='extended' and after['sessions']==[{'id':'s','state':'extended'}]
        db.execute("UPDATE thread_read_receipts SET first_unread_turn=NULL,last_published_turn='wrong'")
        db.commit()
        time.sleep(.5)
        after=status()
        assert after['active']=='extended' and after['sessions']==[{'id':'s','state':'extended'}]
        db.execute("UPDATE thread_read_receipts SET last_published_turn='turn'")
        db.commit()
        for _ in range(30):
            if not status()['sessions']: break
            time.sleep(.05)
        assert not status()['sessions']
        # A receipt already present at the base deadline prevents extension.
        send('event s done turn')
        assert status()['active']=='done'
        time.sleep(1.15)
        assert status()['active']=='idle' and not status()['sessions']
        for s in ['bogus','ack','resume x','save bad','event x garbage','preview running 1 2 300 4 5 6','event s running\nstop']:
            send(s,False)
        stop()
        assert start()!=pid and status()['lights']==config
        db.execute("CREATE TABLE threads(id TEXT PRIMARY KEY, name TEXT, title TEXT, archived INTEGER)")
        db.executemany("INSERT INTO threads VALUES(?,?,?,?)", [
            ("s","重要会话","initial question",0), ("t",None,"另一个会话",0),
            ("u","重名","title",0), ("v","重名","title",0), ("old","重要会话","title",1)])
        db.commit()
        send("event s running")
        send("arm s")
        send("disarm s")
        send("arm s")
        send("event t waiting")
        send("event u waiting")
        send("arm u")
        send("event x error")
        send("event y done")
        send("event s done turn")
        assert status()["active"]=="pinned"
        send("disarm s",False)
        send("mock-click 另一个会话",False)
        send("mock-click initial question",False)
        send("clicked s",False)
        # An already matching read receipt must not release a held completion.
        time.sleep(1.3)
        assert status()["active"]=="pinned"
        send("ack all")
        assert status()["active"]=="pinned"
        send("mock-click 重要会话")
        assert status()["active"]=="waiting"
        send("event u done")
        send("mock-click 重名",False)
        send("arm t")
        send("event t done")
        send("ack u")
        send("event t running")
        send("event t cancel")
        assert status()["active"]=="pinned"
        assert sorted((home/"priority.conf").read_text().splitlines())==["H t","H u"]
        stop()
        start()
        assert status()["active"]=="pinned"
        send("mock-click 另一个会话")
        assert status()["active"]=="pinned"
        db.execute("UPDATE threads SET name='已改名' WHERE id='u'")
        db.commit()
        send("mock-click 重名",False)
        send("mock-click 已改名")
        assert status()["active"]=="idle" and not status()["sessions"]
        # Explicit desktop selection uses IDs, even with duplicate titles or no AX.
        for sid in ["u","v"]:
            send(f"event {sid} running")
            send(f"arm {sid}")
            send(f"confirm-desktop {sid}",False)
            send(f"event {sid} done")
        send("event u running next")
        send("confirm-desktop all",False)
        send("confirm-desktop s",False)
        send("confirm-desktop u")
        send("confirm-desktop u",False)
        assert status()["active"]=="pinned"
        assert (home/"priority.conf").read_text()=="H v\n"
        send("confirm-desktop v")
        assert status()["sessions"]==[{"id":"u","state":"running"}]
        assert not (home/"priority.conf").read_text()
        send("event u cancel")
        stop()
        start()
        assert status()["active"]=="idle"
        print("Priority clicks, duplicate names, restart, read receipts and concurrent sessions passed")
        print("service, settings, read-receipt matching, pause, preview and restart passed")
    finally:
        if (home/'yk.sock').exists(): stop()
        db.close()
