"""Read-only sampling of the already running local YUANkeyboard helper."""
from pathlib import Path
import ctypes as ct
import json, time, statistics, subprocess, sys
exe=Path(sys.argv[1]).resolve()
def status():
    return json.loads(subprocess.check_output([exe,'ctl','status']))
initial=status()
lib=ct.CDLL('/usr/lib/libproc.dylib',use_errno=True)
lib.proc_pid_rusage.argtypes=[ct.c_int, ct.c_int, ct.c_void_p]
pid=initial['pid']
def measure():
    r=(ct.c_uint64*20)()
    if lib.proc_pid_rusage(pid,2,ct.byref(r))!=0:
        raise OSError(ct.get_errno(),'proc_pid_rusage')
    return r[9]/2**20
def cpu():
    return subprocess.check_output(['ps','-p',str(pid),'-o','time='],text=True).strip()
start=cpu()
samples=[]
print('second,footprint_mib')
for n in range(1,31):
    time.sleep(1)
    samples.append(measure())
    print('%d,%.5f'%(n,samples[-1]))
end=cpu()
final=status()
assert initial['pid']==final['pid']
print('device',final['device'],'source',final['source'],'paused',final['paused'],'states',initial['active'],final['active'],'cpu time',start,end,'median',statistics.median(samples),'range',min(samples),max(samples),file=sys.stderr)
