import base64, fcntl, hashlib, json, os, select, socket, struct, subprocess, sys, tempfile, time

from pathlib import Path

ROOT=Path('/run/daisy-fingerprint')

DATA=ROOT/'store'

THRESHOLD=6

class Stop(Exception): pass

def sensor_idle():
    return (not Path('/sys/bus/platform/devices/spi_qup').exists()
            and not list(Path('/sys/bus/spi/devices').iterdir()))

def group(pairs,n):
    # Same direct-support rule as select.c. Keep all seven for a separate diagnostic score.
    if n<3:return []
    links={i:{} for i in range(1,n+1)}
    for (a,b),score in pairs.items():
        if score>=THRESHOLD:
            links[a][b]=links[b][a]=score
    anchor=max(links,key=lambda k:(len(links[k]),sum(links[k].values())))
    return sorted([anchor,*links[anchor]]) if len(links[anchor])>=2 else []

class Trial:
    def __init__(self,mode,ref=None):
        self.mode=mode
        self.ref=ref
        self.pairs={}
        self.scores={}
        self.samples=[]
        self.accepted=self.captured=self.retries=0
        self.result=self.final=None
        self.saved=False
        self.down=False
        self.stable=False
    def accept(self,e):
        event=e['event']
        if event=='sample':
            if not self.down or e['stage']!=len(self.samples)+1:raise Stop('invalid')
            self.samples.append({k:e[k] for k in ('stage','sequence','features','stability','contrast')})
            return
        if event=='ready':
            return dict(event='place',stage=0,repeat=False,consistent=False)
        if event=='finger' and e['present']:
            self.down=True
            self.stable=False
            return dict(event='hold')
        if event=='captured':
            if not self.down or self.stable:raise Stop('invalid')
            self.stable=True
            self.captured+=1
            return dict(event='lift')
        if event=='pair':
            a,b=e['a'],e['b']
            if not 1<=a<b<=7 or (a,b) in self.pairs:raise Stop('invalid')
            self.pairs[a,b]=e['value']
        if event=='progress' and self.mode=='probe':
            if e['retry']:raise Stop('unstable')
            if e['stage']!=1 or self.accepted or not self.stable:raise Stop('invalid')
            self.accepted=1
            return dict(event='saving',stage=1)
        if event=='progress':
            n=e['stage']
            if e['retry']:
                self.retries+=1
                if self.retries>5:raise Stop('unstable')
            elif n!=self.accepted+1 or not self.stable:raise Stop('invalid')
            else:self.accepted=n
            self.down=self.stable=False
            if n==7:return dict(event='saving',stage=7)
            links=sum(s>=THRESHOLD and self.accepted in pair for pair,s in self.pairs.items())
            return dict(event='place',stage=self.accepted,repeat=e['retry'],consistent=bool(group(self.pairs,self.accepted)),links=links)
        if event=='saved':self.saved=e['roundtrip']
        if event=='score':self.scores[e['slot']]=e['value']
        if event=='retry':raise Stop('unstable')
        if event=='verify':self.result=e
        if event=='finished':self.final=e
    def finish(self):
        if not self.final or not self.final['pass'] or not self.final['resources_free']:raise Stop('sensor')
        if self.mode=='probe':
            if self.accepted!=1 or self.captured!=1 or len(self.samples)!=1 or self.final.get('stages')!=1 or self.final.get('present_count')!=1:
                raise Stop('invalid')
            return {}
        if self.mode=='enroll':
            if self.accepted!=7 or self.captured!=7 or not self.saved or len(self.pairs)!=21:raise Stop('invalid')
            return {'selected':group(self.pairs,7),'retries':self.retries}
        if self.captured!=1 or set(self.scores)!=set(range(1,8)) or not self.result or not self.result['ok']:raise Stop('invalid')
        best=max(self.scores.values())
        if self.result['match']!=(best>=THRESHOLD):raise Stop('invalid')
        subset=max((self.scores[i] for i in self.ref['selected']),default=None)
        return dict(score=best,matched=best>=THRESHOLD,subset=subset)

def image_at(folder,i,meta):
    frame=folder/f'frame-{i}.pgm'
    raw=frame.read_bytes()
    header=b'P5\n78 62\n255\n'
    if not raw.startswith(header) or len(raw)!=len(header)+78*62 or frame.stat().st_mode&0o077:raise Stop('invalid')
    return dict(meta,sha256=hashlib.sha256(raw).hexdigest(),pgm=base64.b64encode(raw).decode('ascii'))

def evidence(trial,folder):
    # This object is root-only. Never pass it to the UI or system journal.
    count=7 if trial.mode=='enroll' else 1
    if len(trial.samples)!=count:raise Stop('invalid')
    images=[image_at(folder,i,meta) for i,meta in enumerate(trial.samples,1)]
    if count==7:
        return dict(training=images,pairs=[[i,j,v] for (i,j),v in trial.pairs.items()],at=int(time.time()),probes=[])
    if trial.mode=='probe':return dict(sample=images[0])
    return dict(sample=images[0],scores=[trial.scores[i] for i in range(1,8)])

def write_record(path,record):
    # One atomic replace includes template and statistics. A cancelled replacement keeps the old print.
    # Keep temporary files on the destination mount, including the dedicated
    # writable gate directory in the isolated local-session service.
    with tempfile.NamedTemporaryFile(dir=path.parent,prefix='.pending-',delete=False) as f:
        temp=Path(f.name)
        try:
            f.write(json.dumps(record,separators=(',',':')).encode())
            f.flush()
            os.fsync(f.fileno())
            f.close()
            os.replace(temp,path)
        finally:temp.unlink(missing_ok=True)

def capture(mode,slot,path,ref,send,guard,diagnostic=False):
    if not sensor_idle() or subprocess.run(['/usr/bin/systemctl','is-active','--quiet','daisy-photo-app.service'],timeout=3).returncode==0:raise Stop('busy')
    env=dict(PATH='/usr/bin:/bin',LD_LIBRARY_PATH=str(ROOT/'lib'),FP_DAISY_GOODIX_LIVE=str(DATA/'background.bin'),
             OPENCV_FOR_THREADS_NUM='1',OPENCV_OPENCL_RUNTIME='disabled')
    trial=Trial(mode,ref)
    if diagnostic:env['DAISY_SELECTED_DIR']=str(path.parent)
    start=time.monotonic()
    limit=start+18
    check=start
    buffer=b''
    guard(True)
    with subprocess.Popen([str(ROOT/'lib/fp-client'),mode,str(path),str(slot)],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,stdin=subprocess.DEVNULL,bufsize=0,env=env) as proc:
        try:
            while True:
                now=time.monotonic()
                if now>min(limit,start+87):raise Stop('timeout')
                guard(now>=check)
                if now>=check:check=now+0.9
                if not select.select([proc.stdout],[],[],0.12)[0]:continue
                chunk=os.read(proc.stdout.fileno(),8192)
                if not chunk:break
                buffer+=chunk
                while b'\n' in buffer:
                    line,buffer=buffer.split(b'\n',1)
                    if not line:continue
                    event=trial.accept(json.loads(line))
                    if event:
                        limit=time.monotonic()+(18 if event['event']=='place' else 9)
                        send(event)
            if proc.wait(timeout=3)!=0 or not sensor_idle():raise Stop('sensor')
            result=trial.finish()
            if diagnostic:result['_private']=evidence(trial,path.parent)
            return result
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:proc.wait(timeout=2)
                except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=2)

def clarity(sample):
    import math
    raw=base64.b64decode(sample['pgm'],validate=True)
    tag=b'P5\n78 62\n255\n'
    if not raw.startswith(tag) or len(raw)!=len(tag)+4836 or hashlib.sha256(raw).hexdigest()!=sample['sha256']:
        raise Stop('invalid')
    a=raw[len(tag):]
    active=0
    coherence=[]
    for y in range(1,61,10):
        for x in range(4,74,10):
            sm=sq=xx=yy=xy=0
            for v in range(y,y+10):
                for i in range(v*78+x,v*78+x+10):
                    n=a[i];sm+=n;sq+=n*n
                    dx=a[i+1]-a[i-1];dy=a[i+78]-a[i-78]
                    xx+=dx*dx;yy+=dy*dy;xy+=dx*dy
            active+=sq*100-sm*sm>6250000
            coherence.append(math.hypot(xx-yy,2*xy)/max(1,xx+yy))
    coherence.sort()
    direction=round(50*(coherence[20]+coherence[21]))
    return dict(active=active,direction=direction)

def bootsec():return time.clock_gettime(time.CLOCK_BOOTTIME)

def clear_frame(q):return q['active']>=36 and q['direction']>=76
