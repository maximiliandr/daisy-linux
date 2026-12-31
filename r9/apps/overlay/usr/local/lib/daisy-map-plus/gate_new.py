#!/usr/bin/python3 -I
"""Daisy-only, fixed RAM enrollment. No inbound IPC or caller-supplied result.
The contact detector also covers an already illuminated lock screen. It
never supplies a match. Only a fresh successful live sensor transaction
can request an unlock of the pinned local Phosh session.
"""
import base64,subprocess,socket,ctypes,fcntl,hashlib,json,os,runpy,select,stat,struct,tempfile,time
from pathlib import Path

def unique(paths):
    item, = paths
    return item
import dbus

ROOT=Path('/run/daisy-fingerprint')
DATA=ROOT/'store'
GATE=ROOT/'gate'
TMP=Path('/run/daisy-session-finger')
NAME,=[p for p in Path('/sys/class/input').glob('event*/device/name') if p.read_text().strip()=='pm8941_pwrkey']
KEY=Path('/dev/input')/NAME.parent.parent.name
LCD=unique(Path('/sys/class/drm').glob('card*-DSI-1'))
BL=unique(Path('/sys/class/backlight').glob('*/bl_power'))
LOGIN='org.freedesktop.login1'
MAN='/org/freedesktop/login1'
SESSION=LOGIN+'.Session'
PROPS='org.freedesktop.DBus.Properties'
EVENT=struct.Struct('@llHHi')
class Cancel(Exception):pass
def need(test):
    if not test:raise Cancel()
def now():return time.clock_gettime(time.CLOCK_BOOTTIME)
def value(p):return p.read_text().strip()
def sha(p):
    st=p.lstat()
    need(stat.S_ISREG(st.st_mode) and not st.st_uid and not st.st_mode&0o022)
    return hashlib.sha256(p.read_bytes()).hexdigest()
def screen():
    v=(value(BL),value(LCD/'enabled'),value(LCD/'dpms'))
    if v==('4','disabled','Off'):return 'off'
    if v==('0','enabled','On'):return 'on'
    return 'changing'
def local(properties,config):
    p=properties
    return (p['Id']==config['session'] and p['TimestampMonotonic']==config['stamp']
        and p['User'][0]==10000 and p['Active'] and p['LockedHint'] and not p['Remote']
        and p['State']=='active' and p['Type']=='wayland' and p['Class']=='user' and p['Seat'][0]=='seat0')

class Seat:
    def __init__(self,cfg):
        self.cfg=cfg
        self.bus=dbus.SystemBus()
        self.owner=str(self.bus.get_name_owner(LOGIN))
        self.manager=self.bus.get_object(LOGIN,MAN,introspect=False)
        path=self.manager.GetSession(cfg['session'],dbus_interface=LOGIN+'.Manager',timeout=1)
        self.obj=self.bus.get_object(LOGIN,path,introspect=False)
    def props(self):
        return self.obj.GetAll(SESSION,dbus_interface=PROPS,timeout=.6)
    def ready(self):
        c=self.cfg
        proc=Path('/proc')/str(c['pid'])
        return (not self.manager.Get(LOGIN+'.Manager','PreparingForSleep',dbus_interface=PROPS,timeout=.6)
            and not self.manager.Get(LOGIN+'.Manager','PreparingForShutdown',dbus_interface=PROPS,timeout=.6)
            and self.bus.get_name_owner(LOGIN)==self.owner
            and local(self.props(),c) and proc.stat().st_uid==10000
            and value(proc/'comm')=='phosh' and int(value(proc/'stat').split()[21])==c['start'])
def checked():
    p=ROOT/'phosh-pin.json'
    sha(p)
    cfg=json.loads(p.read_bytes())
    need(cfg['boot']==value(Path('/proc/sys/kernel/random/boot_id'))==value(ROOT/'boot'))
    need(value(NAME)=='pm8941_pwrkey' and KEY.is_char_device())
    need(all(sha(ROOT/k)==v for k,v in cfg['files'].items()))
    need(sha(DATA/'background.bin')==cfg['background'])
    need(sha(ROOT/'references.json')==cfg['refs'])
    return cfg
def power_fd():
    need(value(NAME)=='pm8941_pwrkey')
    fd=os.open(KEY,os.O_RDONLY|os.O_NOFOLLOW|os.O_CLOEXEC|os.O_NONBLOCK)
    try:
        # EVIOCSCLOCKID on this fd only. No grab, no event injection.
        fcntl.ioctl(fd,0x400445a0,struct.pack('i',time.CLOCK_BOOTTIME))
        return fd
    except BaseException:os.close(fd);raise
def changed():
    libc=ctypes.CDLL(None,use_errno=True)
    fd=libc.inotify_init1(os.O_CLOEXEC|os.O_NONBLOCK)
    need(fd>=0 and libc.inotify_add_watch(fd,os.fsencode(GATE),0x80|0x100|0x200|0x400)>=0)
    return fd
def pressed(fd):
    b=os.read(fd,EVENT.size*32)
    need(b and len(b)%EVENT.size==0)
    for sec,usec,kind,code,val in EVENT.iter_unpack(b):
        if kind==1 and code==116 and val==1 and 0<=now()-sec-usec*1e-6<.65:
            return True
    return False

def signal_ui(name):
    # One-way fixed feedback codes. No control decisions or incoming messages.
    try:
        with socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM|socket.SOCK_NONBLOCK) as p:
            p.sendto(name.encode('ascii'),'\0org.daisytools.Fingerprint.osd')
    except OSError:pass

def observe(api,detail,**stats):
    path=GATE/'state'
    keys=('denied','unreadable','session_opened','no_contact','interrupted','unconfirmed')
    try:old=json.loads(path.read_bytes()).get('counts',{})
    except (ValueError,OSError):old={}
    counts={k:int(old.get(k,0))+(k==detail) for k in keys}
    # Keep only numeric timings and fixed event types, never scores or samples.
    try:recent=json.loads(path.read_bytes()).get('recent',[])
    except (ValueError,OSError):recent=[]
    if detail in ('session_opened','denied','unreadable','interrupted'):
        recent.append(dict(event=detail,**{k:int(stats[k]) for k in ('touch_ms','match_ms','gap_ms','release_ms','queue_ms','short','unstable','weak') if k in stats}))
    api['write_record'](path,dict(event=detail,counts=counts,recent=recent[-12:],**stats))
def remove():
    (GATE/'armed').unlink(missing_ok=True)
def debit(api,ticket):
    t=dict(ticket,fails=ticket['fails']+1)
    if not api['personal_mode']() and t['fails']>=3:remove()
    else:api['write_record'](GATE/'armed',t)
    return t['fails']


def signals(pipe,guard):
    # Fixed binary records inside an anonymous pipe. Only F carries an image.
    buf=bytearray()
    last=now()
    full=0
    while True:
        t=now()
        need(t-last<3.6)
        guard(t>=full)
        if t>=full:full=t+.36
        if not select.select([pipe],[],[],.055)[0]:continue
        chunk=os.read(pipe.fileno(),8192)
        need(chunk)
        buf.extend(chunk)
        while len(buf)>=9:
            kind=buf[0:1].decode('ascii')
            size=9+(4836 if kind=='F' else 0)
            if len(buf)<size:break
            stamp=struct.unpack_from('<Q',buf,1)[0]*1e-9
            need(kind in 'RDPFUSBQ' and -.001<=now()-stamp<1.25)
            pixels=bytes(buf[9:size])
            del buf[:size]
            last=now()
            if kind!='P':yield kind,stamp,pixels

def process_live(api,a,ticket,guard,events,live):
    started=at=last_up=last_result=None
    timing={}
    done=False
    for kind,t,payload in events:
        guard(True)
        if kind=='R':
            need(started is None)
            started=t
            continue
        need(started is not None)
        if kind=='D':
            need(at is None)
            timing={}
            if last_up is not None:
                timing['gap_ms']=max(0,round((t-last_up)*1000))
                if last_result is not None:timing['release_ms']=round((last_up-last_result)*1000)
            at=t
            done=False
            continue
        need(at is not None and t>=at)
        if kind=='U':
            need(done)
            last_up=t
            at=None
            continue
        need(not done and kind in ('F','S','B','Q') and api['permit'](a)==ticket)
        good=False
        result='unreadable'
        before=now()
        if kind=='F':
            need(.139<=t-at<=2.5 and len(payload)==4836)
            raw=b'P5\n78 62\n255\n'+payload
            sample=dict(pgm=base64.b64encode(raw).decode('ascii'),sha256=hashlib.sha256(raw).hexdigest())
            if api['clear_frame'](api['clarity'](sample)):
                good=live(sample)
                result='denied'
            del sample,raw,payload
        guard(True)
        need(api['permit'](a)==ticket and now()-t<1.35)
        stats=dict(**timing,short=int(kind=='S'),unstable=int(kind=='B'),weak=int(kind=='Q' or (kind=='F' and not good and result=='unreadable')),
                   queue_ms=max(0,round((before-t)*1000)),touch_ms=round((t-at)*1000),match_ms=round((now()-before)*1000))
        if good:return ticket,t,stats
        last_result=now()
        signal_ui('short' if kind=='S' else result)
        observe(api,result,fails=debit(api,ticket),**stats)
        ticket=api['permit'](a)
        need(ticket is not None)
        if kind=='S':at=None;last_up=t
        else:done=True
    raise Cancel()

def quick(api,a,ticket,guard):
    cfg=checked()
    import sys
    sys.path.insert(0,str(Path(__file__).resolve().parent))
    from profile import SELECTION, enabled_entries, private_read, selected_samples
    selection=private_read(SELECTION)
    banks=[selected_samples(item) for item in enabled_entries(selection)]
    refs=banks[0]
    need(len(refs)==30 and len(set(t['sha256'] for t in refs))==30)
    need(api['pinned'](a))
    valid_ref={t['sha256'] for bank in [*banks,a['bank']] for t in bank}
    prepared=runpy.run_path(str(ROOT/'matcher/step.py'))['Prepared']
    with prepared(ROOT/'matcher',refs,count=64) as worker:
        def live(sample):
            if sample['sha256'] in valid_ref:return False
            if worker.step>=worker.count:return False
            guard(True)
            need(sha(ROOT/'references.json')==cfg['refs'])
            need(private_read(SELECTION)==selection)
            votes=worker.score(sample)
            need(len(votes)==30)
            if any(max(v)>=12 for v in votes):
                return True
            for other in banks[1:]:
                guard(True)
                need(private_read(SELECTION)==selection)
                with prepared(ROOT/'matcher',other) as more:
                    votes=more.score(sample)
                need(len(votes)==30)
                if any(max(v)>=12 for v in votes):
                    return True
            return False
        return stream_attempt(api,a,ticket,guard,live)

def stream_attempt(api,a,ticket,guard,live):
    need(api['sensor_idle']())
    guard(True)
    need(camera_free())
    guard(True)
    env=dict(PATH='/usr/bin:/bin',LD_LIBRARY_PATH=str(ROOT/'lib'),OPENCV_FOR_THREADS_NUM='1',OPENCV_OPENCL_RUNTIME='disabled')
    with subprocess.Popen([str(ROOT/'lib/stream')],env=env,stdin=subprocess.PIPE,stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,bufsize=0) as proc:
        try:
            report(api,'reader_started')
            result=process_live(api,a,ticket,guard,signals(proc.stdout,guard),live)
        finally:
            proc.stdin.close()
            try:rc=proc.wait(timeout=1.5)
            except subprocess.TimeoutExpired:
                proc.terminate()
                try:proc.wait(timeout=2)
                except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=2)
                raise Cancel()
    need(rc==0 and api['sensor_idle']())
    guard(True)
    return result

def finish(api,a,seat,ticket,start,guard,stats):
    need(api['permit'](a)==ticket and api['sensor_idle']())
    guard(True)
    seat.obj.Unlock(dbus_interface=SESSION,timeout=1)
    for _ in range(12):
        if not seat.props()['LockedHint']:
            api['write_record'](GATE/'armed',dict(ticket,fails=0))
            observe(api,'session_opened',idle=True,elapsed_ms=round((now()-start)*1000),**stats)
            return
        time.sleep(.10)
    remove()
    observe(api,'unconfirmed',idle=True)
    return

"""Inserted alongside existing session checks. The line can only select a live scan."""
DETECT=Path('/dev/daisy-contact')
PARAM=Path('/sys/module/daisy_goodix_contact/parameters')
EVENTS=TMP/'contact-status'
def report(api,detail,**info):
    try:old=json.loads(EVENTS.read_bytes()).get('records',[])
    except (ValueError,OSError):old=[]
    old.append(dict(event=detail,at=round(now(),3),**info))
    api['write_record'](EVENTS,dict(records=old[-14:]))
def request_display():
    with socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM|socket.SOCK_NONBLOCK) as p:
        p.sendto(b'display','\0org.daisytools.Contact.display')
def param(k):return value(PARAM/k)
def usable():
    if not DETECT.exists():return False
    s=DETECT.lstat()
    return (stat.S_ISCHR(s.st_mode) and s.st_uid==0 and stat.S_IMODE(s.st_mode)==0o600 and
        (PARAM.parent/'notes/.note.gnu.build-id').read_bytes()[-20:].hex()=='102a3cd7baf246a736e0865479f1c2b149deb577' and param('fault')=='N')
"""Only used in the armed personal gate, outside both the reader and its lock."""
# A camera status update is just a scheduler hint. It cannot grant access,
# wake a display or supply a frame. Watch the atomically replaced file only.
STATUS=Path('/run/daisy-photo-app-status.json')
def watch_camera(fd):
    try:
        # Atomic replace generates IN_DELETE_SELF, which removes this watch.
        # Re-adding the same inode does not create duplicate watches.
        ctypes.CDLL(None).inotify_add_watch(fd,os.fsencode(STATUS),0x400|0x800|0x02000000)
        st=STATUS.lstat()
        if st.st_uid or st.st_mode&0o022 or not stat.S_ISREG(st.st_mode) or st.st_size>8192:
            return None
        return st.st_ino,st.st_mtime_ns
    except OSError:return None

class Closure:
    def __init__(self,watch):
        self.last=watch_camera(watch)
        self.until=0
    def update(self,watch):
        token=watch_camera(watch)
        if token!=self.last:
            self.last=token
            self.until=0
            try:
                if token and json.loads(STATUS.read_bytes()).get('status') in ('CLOSING','CLOSED'):
                    self.until=now()+4
            except (OSError,ValueError,TypeError,AttributeError):pass
        return self.until>now()
    def consume(self,watch):
        self.last=watch_camera(watch)
        self.until=0

def camera_state():
    # is-active's exit status 3 can also mean "deactivating".
    p=subprocess.run(['/usr/bin/systemctl','show','daisy-photo-app.service',
                      '-p','ActiveState','--value'],stdout=subprocess.PIPE,
                     stderr=subprocess.DEVNULL,timeout=3,text=True)
    return p.stdout.strip() if p.returncode==0 else 'unknown'

def camera_free():
    return camera_state()=='inactive'

def wait_for_camera(api,cfg,seat,key,watch,ticket):
    # This never wakes a screen, issues a grant, or submits a match. Only hold
    # a request observed on the existing locked seat while the camera is busy.
    if not seat.ready():
        return False
    state=camera_state()
    if state=='inactive':
        return False
    begin=now()
    report(api,'camera_wait',panel=screen(),status=state)
    while True:
        age=now()-begin
        interval=.35 if age<15 else (2 if age<45 else 15)
        if state in ('failed','unknown'):interval=15
        ready=select.select([watch,key],[],[],interval)[0]
        if key in ready:pressed(key)  # consume without grabbing it from Phosh
        if watch in ready:os.read(watch,65536)
        if not seat.ready() or not api['personal_mode']() or api['permit'](api['read_guide'](1))!=ticket:
            report(api,'camera_cancel')
            return True
        panel=screen()
        state=camera_state()
        if panel=='changing' or state!='inactive':
            continue
        if not api['sensor_idle']():
            continue
        # The usual monitor will open /dev/daisy-contact if the panel stayed off.
        # If already on, wait for a real capture in the same path as a key wake.
        if screen()!=panel:
            continue
        report(api,'camera_released',panel=panel,wait_ms=round((now()-begin)*1000))
        if panel=='on':
            attempt(api,cfg,seat,key,from_detector=True)
        return True

def on_lock(api,cfg,seat,key,watch,ticket,closure):
    # This operation owns the same lock as both apps and unlock. SPI is
    # relinquished before select. The timeout uses monotonic time, no alarms.
    with (DATA/'lock').open('rb') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        panel=screen()
        need(panel in ('on','off') and seat.ready() and api['sensor_idle']() and checked()==cfg)
        need(api['permit'](api['read_guide'](1))==ticket)
        need(camera_free())
        start=now()
        fd=os.open(DETECT,os.O_RDONLY|os.O_NOFOLLOW|os.O_CLOEXEC)
        trigger=None
        try:
            need(api['sensor_idle']() and param('wake_rc')=='0')
            report(api,'waiting',panel=panel,setup_ms=round(1000*(now()-start)))
            next_seat_check=now()+25
            while True:
                # A USB or notification wake need not deliver a power-key
                # event. Keep the detector across DPMS changes. Never use a
                # display event itself to start matching or wake the display.
                delay=.28 if closure.until>now() else (.45 if panel=='on' else 1)
                ready=select.select([watch,key,fd],[],[],delay)[0]
                if key in ready and pressed(key):
                    if panel=='off':trigger='button'
                    break
                if fd in ready:
                    trigger='contact'
                    break
                if watch in ready:
                    os.read(watch,65536)
                    if api['permit'](api['read_guide'](1))!=ticket:break
                    if not camera_free():break
                current=screen()
                if current=='off' and panel=='off' and not ready and now()<next_seat_check:
                    continue
                if not seat.ready():break
                next_seat_check=now()+25
                if current in ('on','off') and current!=panel:
                    panel=current
                    report(api,'waiting',panel=panel,transition=True)
        finally:
            t=now()
            os.close(fd)
        need(param('completed')=='1' and param('stop_ok')=='1' and param('disarm_rc')=='0' and
            param('fault')=='N' and api['sensor_idle']())
        hit=param('irq_after')=='2'
        report(api,trigger or 'released',hit=hit,release_ms=round((now()-t)*1000))
        if not trigger or trigger=='contact' and not hit:return
        # Wait only for logind to finish resuming the very same locked seat.
        while not seat.ready() and now()-t<.95:time.sleep(.04)
        need(seat.ready() and api['permit'](api['read_guide'](1))==ticket)
        if trigger=='contact' and screen()!='on':
            request_display()
    # Drop the detector and lock before starting the normal authentication path.
    attempt(api,cfg,seat,key,from_detector=True)
def monitor(api,cfg,seat,key,watch,ticket,closure):
    try:
        if usable() and seat.ready():
            on_lock(api,cfg,seat,key,watch,ticket,closure)
            return True
    except (OSError,ValueError,Cancel,subprocess.SubprocessError,dbus.DBusException) as exc:
        report(api,'unavailable',kind=type(exc).__name__,code=getattr(exc,'errno',None))
    return False

def attempt(api,cfg,seat,key,from_detector=False):
    # Enter on a real key-down while panel off. A second press cancels.
    if (not from_detector and screen()!='off') or not seat.ready():return
    start=now()
    while screen()!='on':
        if now()-start>2.0:return
        if select.select([key],[],[],.055)[0] and pressed(key):return
    if not seat.ready():return
    with (DATA/'lock').open('rb') as lock:
        try:fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        except BlockingIOError:return
        a=api['read_guide'](1)
        ticket=api['permit'](a)
        if ticket is None or start<ticket['created'] or checked()!=cfg:return
        personal=api['personal_mode']()
        need(personal)
        offset=now()-time.monotonic()
        def guard(full):
            need(abs(now()-time.monotonic()-offset)<.08)
            if not personal:need(now()<min(start+8.0,ticket['until']))
            need(screen()=='on' and not (select.select([key],[],[],0)[0] and pressed(key)))
            if full:need(seat.ready())
        if personal:
            try:
                ticket,frame_at,stats=quick(api,a,ticket,guard)
                guard(True)
                need(now()-frame_at<1.65 and api['permit'](a)==ticket)
                return finish(api,a,seat,ticket,start,guard,stats)
            except (Cancel,api['Stop'],OSError,ValueError,subprocess.SubprocessError):
                observe(api,'interrupted',idle=api['sensor_idle']())
                return
            finally:signal_ui('clear')
        first=True
        while True:
            down=lifted=False
            def notify(e):
                nonlocal down,lifted
                if e['event']=='place' and first:signal_ui('place')
                if e['event']=='hold':down=True
                if e['event']=='lift':
                    lifted=True
                    signal_ui('lift')
            try:
                guard(True)
                if api['permit'](a)!=ticket:return
                with tempfile.TemporaryDirectory(dir=TMP,prefix='live-') as name:
                    live=api['capture']('probe',1,Path(name)/'probe.fp',None,notify,guard,True)
                    sample=live['_private']['sample']
                guard(True)
                need(down and lifted and api['sensor_idle']())
                good=api['live_check'](a,sample)
                del live,sample
                guard(True)
            except Cancel:
                observe(api,'interrupted' if down else 'no_contact',idle=api['sensor_idle']())
                return
            except api['Stop'] as e:
                try:guard(True)
                except Cancel:return
                if down and str(e)=='unstable' and api['sensor_idle']():
                    signal_ui('unreadable')
                    observe(api,'unreadable',fails=debit(api,ticket),idle=True)
                else:
                    observe(api,'interrupted' if down else 'no_contact',
                        fails=debit(api,ticket) if down else ticket['fails'],idle=api['sensor_idle']())
                return
            if not good:
                signal_ui('denied')
                observe(api,'denied',fails=debit(api,ticket),idle=True)
                return
            return finish(api,a,seat,ticket,start,guard,{})


def main():
    os.umask(0o077)
    import sys
    sys.path.insert(0,str(Path(__file__).resolve().parent))
    import release_runtime
    cfg=checked()
    api=runpy.run_path(str(ROOT/'service.py'))
    seat=Seat(cfg)
    release_runtime.arm(api,cfg,seat)
    watch=changed()
    closure=Closure(watch)
    os.close(power_fd())
    seat.props()
    observe(api,'ready',idle=api['sensor_idle']())
    api['write_record'](GATE/'ready',dict(pid=os.getpid()))
    key=None
    refresh=0
    try:
        while True:
            proc=Path('/proc')/str(cfg['pid'])
            need(proc.stat().st_uid==10000 and int(value(proc/'stat').split()[21])==cfg['start'])
            if (GATE/'armed').is_file():
                ticket=api['permit'](api['read_guide'](1))
                if not ticket:remove();continue
                if key is None:key=power_fd()
                wait=None if api['personal_mode']() else max(0,ticket['until']-now())
            else:
                if key is not None:os.close(key);key=None
                wait=None
                closure.consume(watch)
            if key is not None and api['personal_mode']():
                wait=8
                recent_close=closure.update(watch)
                if recent_close:
                    refresh=3
                if screen()=='off' or refresh:
                    try:
                        if wait_for_camera(api,cfg,seat,key,watch,ticket):
                            if screen()=='on':
                                closure.consume(watch)
                            refresh=3
                            continue
                        if recent_close and screen()=='on' and seat.ready() and camera_free() and api['sensor_idle']():
                            closure.consume(watch)
                            report(api,'closed_on')
                            attempt(api,cfg,seat,key,from_detector=True)
                            continue
                    except (Cancel,OSError,ValueError,subprocess.SubprocessError,dbus.DBusException,api['Stop']) as exc:
                        report(api,'camera_unavailable',kind=type(exc).__name__)
                # Also recover when DPMS was already on as the seat locked,
                # or when the active reader exited while the seat stayed locked.
                if screen() in ('off','on'):
                    if monitor(api,cfg,seat,key,watch,ticket,closure):
                        refresh=3
                        continue
                    wait=2 if screen()=='off' else 1
                if refresh:
                    refresh-=1
                    wait=.22
            ready=select.select([watch]+([key] if key is not None else []),[],[],wait)[0]
            if watch in ready:
                os.read(watch,65536)
                continue
            if key is not None and key in ready and pressed(key):
                refresh=5
                try:
                    if api['personal_mode']() and screen()=='off' and not camera_free():
                        continue
                    attempt(api,cfg,seat,key)
                except (Cancel,OSError,subprocess.SubprocessError,dbus.DBusException):observe(api,'cancelled',idle=api['sensor_idle']())
    finally:
        remove()
        (GATE/'ready').unlink(missing_ok=True)
        if key is not None:os.close(key)
        os.close(watch)
if __name__=='__main__':main()
