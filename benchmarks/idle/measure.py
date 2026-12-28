"""macOS arm64. Rebuild all harnesses with build.sh before running."""
import ctypes as ct
import os, select, statistics, struct, subprocess, sys, time
from pathlib import Path
from contextlib import ExitStack, contextmanager

root = Path(sys.argv[1]).resolve()
lib = ct.CDLL('/usr/lib/libproc.dylib', use_errno=True)
lib.proc_pid_rusage.argtypes = [ct.c_int, ct.c_int, ct.c_void_p]
def footprint(p):
    # rusage_info_v2, <sys/resource.h>: uuid[16], then 18 uint64_t fields.
    r = (ct.c_uint64*20)()
    if lib.proc_pid_rusage(p.pid, 2, ct.byref(r)) != 0:
        raise OSError(ct.get_errno(), 'proc_pid_rusage')
    return r[9]/2**20

def cpu(p):
    p.stdin.write(b'0')
    p.stdin.flush()
    if not select.select([p.stdout], [], [], 6)[0]:
        raise TimeoutError(p.args)
    return struct.unpack('=q', p.stdout.read(8))[0]

@contextmanager
def launch(name):
    with subprocess.Popen([root/name], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
        try:
            cpu(p)
            yield p
        finally:
            p.stdin.close()
            try:
                p.wait(timeout=1)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()

menus = ['menu-objc','menu-swift','menu-swiftui']
results = {k:[] for k in ['bg-c','bg-swift']+menus}
print('round,variant,footprint_mib,cpu_us,seconds,cpu_pct',flush=True)
for i in range(3):
    with ExitStack() as stack:
        names = ['bg-c','bg-swift'] + menus[i:] + menus[:i]
        runs = {n:stack.enter_context(launch(n)) for n in names}
        time.sleep(2)
        before = {n:cpu(p) for n,p in runs.items()}
        t = time.monotonic()
        samples = {n:[] for n in names}
        for j in range(12):
            time.sleep(1)
            for n,p in runs.items():
                samples[n].append(footprint(p))
        elapsed = time.monotonic()-t
        for n,p in runs.items():
            us = cpu(p)-before[n]
            mib = statistics.median(samples[n])
            pct = us / elapsed / 10000
            results[n].append((mib,pct))
            print(f'{i+1},{n},{mib:.4f},{us},{elapsed:.3f},{pct:.5f}', flush=True)
for n, data in results.items():
    print(n, *[round(statistics.median(col),5) for col in zip(*data)],file=sys.stderr)
