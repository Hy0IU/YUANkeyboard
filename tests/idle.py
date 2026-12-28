"""Measure a private foreground instance with the real EM60 and Codex event source.
Default is paused. Pass --active for normal operation. Stop other instances before use.
"""
import ctypes as ct
import json, os, subprocess, sys, tempfile, time, statistics
from pathlib import Path

lib=ct.CDLL('/usr/lib/libproc.dylib',use_errno=True)
lib.proc_pid_rusage.argtypes=[ct.c_int, ct.c_int, ct.c_void_p]
def usage(pid):
    r=(ct.c_uint64*20)()
    if lib.proc_pid_rusage(pid,2,ct.byref(r))!=0:
        raise OSError(ct.get_errno(),'proc_pid_rusage')
    return r[9]/2**20, r[2]+r[3]
exe=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(dir='/tmp') as tmp:
    env={**os.environ,'YK_HOME':tmp}
    def ctl(*args): return subprocess.check_output([exe,'ctl',*args],env=env, text=True)
    with subprocess.Popen([exe,'serve'],env=env) as p:
        try:
            for i in range(100):
                if (Path(tmp)/'yk.sock').exists(): break
                time.sleep(.03)
            if '--active' not in sys.argv: ctl('pause')
            state=json.loads(ctl('status'))
            print('device',state['device'],'source',state['source'],'pid',state['pid'],flush=True)
            assert state['pid']==p.pid and state['paused']==('--active' not in sys.argv)
            time.sleep(2)
            samples=[]
            cpu_before = subprocess.check_output(['ps','-p',str(p.pid),'-o','time='],text=True).strip()
            start=time.monotonic()
            mem,cpu=usage(p.pid)
            for i in range(15):
                time.sleep(1)
                mem2,cpu2=usage(p.pid)
                samples.append(mem2)
            cpu_after = subprocess.check_output(['ps','-p',str(p.pid),'-o','time='],text=True).strip()
            print('cpu time before/after:',cpu_before,cpu_after,'state',json.loads(ctl('status'))['active'])
            print('seconds',round(time.monotonic()-start,2),'physical footprint MiB median',statistics.median(samples),'range',min(samples),max(samples),'delta_cpu_counter',cpu2-cpu)
        finally:
            if p.poll() is None:
                p.terminate()
                p.wait(timeout=8)
