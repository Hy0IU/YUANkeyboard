"""Generate and run the user login command in isolation, without changing macOS login items."""
import json, os, plistlib, subprocess, tempfile, time
from pathlib import Path

contents = Path('build/YUANkeyboard.app/Contents').resolve()
agent = contents/'Library/LaunchAgents/app.yuankeyboard.background.plist'
previous = plistlib.loads(agent.read_bytes())
assert previous['Label'] == agent.stem
core = contents.parent/previous['BundleProgram']
assert core == contents/'MacOS/yk-core'
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    # Generate the actual login plist without registering anything with launchd.
    script = Path(tmp)/'main.swift'
    script.write_text("""import Foundation
let bundle = URL(fileURLWithPath: CommandLine.arguments[1])
FileHandle.standardOutput.write(try LoginItem.configuration(bundle: bundle))
""")
    generator = Path(tmp)/'generate'
    subprocess.run(['swiftc','ui/Login.swift',script,'-o',generator],check=True)
    config = plistlib.loads(subprocess.check_output([generator,contents.parent]))
    assert config['Label']=='app.yuankeyboard.login'
    assert config['RunAtLoad'] and not config['KeepAlive']
    assert config['ProgramArguments']==[str(core),'serve']
    assert config['AssociatedBundleIdentifiers']==['app.yuankeyboard.settings']
    env = dict(HOME=tmp, YK_HOME=tmp+'/service', CODEX_HOME=tmp, YK_MOCK='1')
    (Path(tmp)/'sessions').mkdir()
    def ctl(command):
        return subprocess.check_output([core, 'ctl', command], env=env, timeout=4)
    with subprocess.Popen(config['ProgramArguments'], env=env, cwd='/') as job:
        try:
            for _ in range(100):
                if (Path(tmp)/'service/yk.sock').exists(): break
                time.sleep(.03)
            status = json.loads(ctl('status'))
            assert status['pid']==job.pid and status['source'] and not status['paused']
            subprocess.run([core,'start'],env=env,check=True)
            assert json.loads(ctl('status'))['pid']==job.pid
            ctl('stop')
            assert job.wait(timeout=4)==0
        finally:
            if job.poll() is None: job.terminate()
    # Login before the first Codex session exists. No second start or manual
    # refresh should be necessary, even with the settings app closed.
    sessions = Path(tmp)/'sessions'
    sessions.rmdir()
    with subprocess.Popen(config['ProgramArguments'], env=env, cwd='/') as job:
        try:
            for _ in range(100):
                if (Path(tmp)/'service/yk.sock').exists(): break
                time.sleep(.03)
            assert not json.loads(ctl('status'))['source']
            sessions.mkdir()
            from codex import append, meta, event, ask_async
            append(sessions/'rollout-login.jsonl', meta('login'), event('task_started','one'), ask_async('q'))
            for _ in range(80):
                status = json.loads(ctl('status'))
                if status['active']=='waiting': break
                time.sleep(.05)
            assert status['pid']==job.pid and status['source'] and status['active']=='waiting'
            ctl('stop')
            assert job.wait(timeout=4)==0
        finally:
            if job.poll() is None: job.terminate()
print('Packaged login, delayed source recovery, single instance and stop passed.')
