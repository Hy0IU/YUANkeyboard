"""Optional EM60 readback. Simulates the service events without sleeping the Mac."""
from pathlib import Path
import os, subprocess, tempfile

if subprocess.run(['build/yk-core','ctl','status'], stdout=subprocess.DEVNULL).returncode != 2:
    raise SystemExit('Stop the normal YUANkeyboard service before testing.')

def read():
    data = subprocess.check_output(['build/read'], text=True, timeout=8)
    return [line.split('=>')[-1].strip() for line in data.splitlines()[:6]]

original = read()
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    with subprocess.Popen(['build/test-power','--usb'],env=dict(os.environ,YK_HOME=tmp),
                          stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True) as proc:
        results = []
        try:
            for _ in range(4):
                phase = proc.stdout.readline().strip()
                if not phase:
                    break
                results.append((phase, read()))
                proc.stdin.write('\n')
                proc.stdin.flush()
        finally:
            proc.stdin.close()
            proc.wait(timeout=10)
        assert proc.returncode==0,proc.returncode

assert read()==original
assert [phase for phase, _ in results]==['sleep','awake']*2
for phase, sample in results:
    if phase=='sleep':
        assert sample==original, sample
    else:
        assert sample[2]=='5' and sample[4]=='148 153' and int(sample[1])>=151, sample
    print(phase, 'effect', sample[2], 'brightness', sample[1], 'color', sample[4])
print('Both simulated wakes restored blue without new Codex messages. Original lights restored.')
