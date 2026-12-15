EXACT_PIN='9829e722515f70fee75532b1309f2ae4f690d8abd7015a6ddf9c0ffa95844c1d'
"""Finite run. Start reference preparation while waiting for an input; no file cache."""
import subprocess,time,base64,os,signal
def ticks():return time.monotonic_ns()/1e6
class Prepared:
    def __init__(self,tmp,refs,count=1):
        if not (1<=count<=64 and 1<=len(refs)<=40):raise ValueError()
        self.read=runpy.run_path(str(tmp/'fast.py'))['pixels']
        self.n=len(refs)
        self.count=count
        self.step=0
        self.cancelled=False
        self.t0=ticks()
        data=bytes((self.n,count,5,0))+b''.join(self.read(m) for m in refs)
        env=dict(PATH='/usr/bin:/bin',LD_LIBRARY_PATH='/run/daisy-fingerprint/lib',OPENCV_OPENCL_RUNTIME='disabled',OPENCV_FOR_THREADS_NUM='1')
        self.p=subprocess.Popen([str(tmp/'exact')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,env=env)
        try:
            self.p.stdin.write(data)
            self.p.stdin.flush()
        except BaseException:self.close();raise
        self.submitted=ticks()-self.t0
        self.ready=False
    def wait_ready(self):
        if not self.ready:
            if self.p.stdout.readline(12)!=b'READY\n':raise ValueError('worker not ready')
            self.ready=True
        return ticks()-self.t0
    def score(self,m):
        if self.step>=self.count or self.cancelled:raise ValueError()
        self.wait_ready()
        self.p.stdin.write(self.read(m))
        self.p.stdin.flush()
        entry=list(map(int,self.p.stdout.readline(1024).split()))
        if len(entry)!=1+self.n*5 or entry[0]!=self.step or min(entry[1:])<0 or max(entry[1:])>240:raise ValueError()
        self.step+=1
        scores=entry[1:]
        if self.step==self.count:
            self.p.stdin.close()
            if self.p.wait(timeout=3)!=0 or self.p.stdout.read(1):raise ValueError('incomplete')
        return [scores[i:i+5] for i in range(0,len(scores),5)]
    def close(self):
        self.cancelled=True
        if self.p.poll() is None:self.p.kill()
        self.p.wait(timeout=3)
        self.p.stdin.close()
        self.p.stdout.close()
    def __enter__(self):return self
    def __exit__(self,*args):self.close()

# Pipe setup and library load must not stall the capture path.
from concurrent.futures import ThreadPoolExecutor
class Overlap:
    """Bounded to the same explicit experiment as the request, never shared across banks."""
    def __init__(self,tmp,bank):
        self.pool=ThreadPoolExecutor(max_workers=1)
        self.job=self.pool.submit(Prepared,tmp,tuple(bank))
        self.done=False
    def __enter__(self):return self
    def evaluate(self,probe):
        if self.done:raise ValueError()
        self.done=True
        return self.job.result(timeout=12).score(probe)
    def __exit__(self,*args):
        self.done=True
        self.job.cancel()
        self.pool.shutdown(wait=True,cancel_futures=True)
        if not self.job.cancelled() and self.job.exception() is None:self.job.result().close()

# Daisy field-only call. Identical decision logic with optional precomputation.
# The existing outer session, ownership, file lock and write checks are preserved.
import runpy,subprocess,time,tempfile,hashlib,hmac
from pathlib import Path
ROOT=Path(__file__).resolve().parent
def capture_step(e,api,a,op,context,lab,notify,guard):
    if op not in ('check','plus'):raise ValueError()
    guard(True)
    bank=context[0]+[r['m'] for r in e['train'](a)]
    expected=tuple(v['sha256'] for v in bank)
    future=None
    def compare(probes,refs):
        # The original method retains responsibility for quality and duplicate rejection.
        if len(probes)!=1 or tuple(m['sha256'] for m in refs)!=expected:raise ValueError()
        if future is not None:
            start=time.monotonic()
            try:
                raw=future.evaluate(probes[0])
                return [raw],round((time.monotonic()-start)*1000)
            except (OSError,ValueError,RuntimeError,subprocess.TimeoutExpired):
                pass
        guard(True)
        return e['score'](probes,refs)
    try:
        try:
            if hmac.compare_digest(hashlib.sha256((ROOT/'exact').read_bytes()).hexdigest(),EXACT_PIN):
                future=Overlap(ROOT,bank)
        except (OSError,RuntimeError,ValueError):
            future=None
        try:
            with tempfile.TemporaryDirectory(dir=lab,prefix='capture-') as name:
                m=api['capture']('probe',1,Path(name)/'probe.fp',None,notify,guard,True)['_private']['sample']
        except api['Stop'] as ex:
            if str(ex) not in ('timeout','unstable','sensor'):raise
            guard(True)
            e['missed'](a,op,str(ex))
        else:
            guard(True)
            e['capture'](a,op,m,api,guard,context,compare=compare)
    finally:
        if future is not None:future.__exit__(None,None,None)
