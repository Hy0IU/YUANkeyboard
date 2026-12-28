"""Run the packaged login command in isolation, without changing macOS login items."""
import json, os, plistlib, subprocess, tempfile, time
from pathlib import Path

contents = Path('build/YUANkeyboard.app/Contents').resolve()
agent = contents/'Library/LaunchAgents/app.yuankeyboard.background.plist'
config = plistlib.loads(agent.read_bytes())
assert config['Label'] == agent.stem
assert config['RunAtLoad'] and not config.get('KeepAlive')
core = contents.parent/config['BundleProgram']
assert core == contents/'MacOS/yk-core'
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    env = dict(HOME=tmp, YK_HOME=tmp+'/service', CODEX_HOME=tmp, YK_MOCK='1')
    (Path(tmp)/'sessions').mkdir()
    def ctl(command):
        return subprocess.check_output([core, 'ctl', command], env=env, timeout=4)
    with subprocess.Popen(config['ProgramArguments'], executable=core, env=env, cwd='/') as job:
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
print('Packaged login command, source, single instance and stop passed.')
