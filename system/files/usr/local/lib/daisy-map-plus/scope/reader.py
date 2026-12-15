"""Temporary viewer. No public socket. The GUI cannot select a path or an ioctl."""
import contextlib, fcntl, json, os, resource, runpy, select, socket, stat, subprocess, sys, time
from pathlib import Path

def unique(paths):
    item, = paths
    return item
import dbus

HERE = Path(__file__).resolve().parent
PIX = runpy.run_path(str(HERE/'pixels.py'))
LOGIN = 'org.freedesktop.login1'
PROPS = 'org.freedesktop.DBus.Properties'
DATA = Path('/run/daisy-fingerprint')
DEVICE = Path('/dev/daisy-goodix')
DRM = unique(Path('/sys/class/drm').glob('card*-DSI-1'))
BUILD = '2d1c13f709ff66c7dd6c4b3cadc70fe50422e887'
CAMERA = 'daisy-photo-app.service'
CLOCK = lambda: time.clock_gettime(time.CLOCK_BOOTTIME)


class End(Exception):
    pass


def need(test, reason='locked'):
    if not test:
        raise End(reason)


def value(p):
    return p.read_text().strip()


def free():
    return (not Path('/sys/bus/platform/devices/spi_qup').exists() and
            not list(Path('/sys/bus/spi/devices').iterdir()))


def panel():
    return (value(DRM/'dpms') == 'On' and value(DRM/'enabled') == 'enabled' and
            value(unique(Path('/sys/class/backlight').glob('*/bl_power'))) == '0')


class Session:
    def __init__(self):
        self.bus = dbus.SystemBus()
        self.owner = self.bus.get_name_owner(LOGIN)
        self.manager = self.bus.get_object(LOGIN, '/org/freedesktop/login1', introspect=False)
        path = self.manager.GetSession(sys.argv[1], dbus_interface=LOGIN+'.Manager', timeout=1)
        self.session = self.bus.get_object(LOGIN, path, introspect=False)
        self.stamp = int(sys.argv[2])
        self.phosh = Path('/proc')/str(int(sys.argv[3]))
        self.start = sys.argv[4]

    def check(self):
        need(panel() and self.bus.get_name_owner(LOGIN) == self.owner)
        need(self.phosh.stat().st_uid == 10000 and value(self.phosh/'comm') == 'phosh' and
             value(self.phosh/'stat').split()[21] == self.start)
        for key in ('PreparingForSleep', 'PreparingForShutdown'):
            need(not self.manager.Get(LOGIN+'.Manager', key, dbus_interface=PROPS, timeout=.45))
        p = self.session.GetAll(LOGIN+'.Session', dbus_interface=PROPS, timeout=.45)
        need(p['Id'] == sys.argv[1] and p['TimestampMonotonic'] == self.stamp and
             p['User'][0] == 10000 and not p['Remote'] and not p['LockedHint'] and
             p['State'] == 'active' and p['Type'] == 'wayland' and p['Class'] == 'user'
             and p['Active'] and p['Seat'][0] == 'seat0')


def pinned(p, kind):
    s = p.lstat()
    need(kind(s.st_mode) and not s.st_uid and stat.S_IMODE(s.st_mode) == 0o600 and
         s.st_nlink == 1, 'device')
    return s


@contextlib.contextmanager
def lock(path):
    before = pinned(path, stat.S_ISREG)
    fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
    try:
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise End('busy')
        need(os.path.samestat(before, os.fstat(fd)) and
             os.path.samestat(before, path.lstat()), 'device')
        yield
    finally:
        os.close(fd)


@contextlib.contextmanager
def sensor(session):
    session.check()
    need(value(DATA/'boot') == value(Path('/proc/sys/kernel/random/boot_id')) == sys.argv[5])
    need(Path('/sys/module/daisy_goodix_live/notes/.note.gnu.build-id').read_bytes()[-20:].hex() == BUILD, 'device')
    with lock(DATA/'store/lock'), lock(Path('/run/daisy-rear-id-ram-boot.lock')):
        need(free() and subprocess.run(['/usr/bin/systemctl','is-active','--quiet',CAMERA],
             timeout=2).returncode == 3, 'busy')
        session.check()
        before = pinned(DEVICE, stat.S_ISCHR)
        fd = os.open(DEVICE, os.O_NONBLOCK | os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
        try:
            need(os.path.samestat(before, os.fstat(fd)), 'device')
            yield fd
        finally:
            try:
                fcntl.ioctl(fd, 0x4702)
            finally:
                os.close(fd)
            need(free(), 'device')


def sample(fd, seq, session, sock):
    session.check()
    fcntl.ioctl(fd, 0x4701)
    deadline = CLOCK()+5.2
    while True:
        ready = select.select([fd, sock], [], [], .08)[0]
        if sock in ready:
            raise End('stop')
        need(CLOCK() < deadline, 'timeout')
        if fd in ready:
            break
        session.check()
    raw = PIX['raw_packet'](os.read(fd, 10616), seq)
    return PIX['SAMPLES'].pack(*PIX['decode'](raw))


def mark(state, count=0, duration=0):
    # Numeric telemetry only. No raw bytes or labels, even on failure.
    note = HERE/'state.new'
    note.write_text(json.dumps(dict(state=state,frames=count,
        rate=round(count/duration,1) if duration>0 else 0)))
    note.replace(HERE/'state.json')


def preview(sock, session):
    count = 0
    start = CLOCK()
    state = 'stop'
    try:
        with sensor(session) as fd:
            start = CLOCK()
            mark('live')
            while True:
                need(CLOCK()-start < 180, 'limit')
                data = sample(fd, count+1, session, sock)
                if select.select([sock], [], [], 0)[0]:
                    break
                session.check()
                sock.sendall(b'F'+data)
                del data
                count += 1
                if count % 60 == 0:
                    mark('live', count, CLOCK()-start)
                # A frame is requested only after the viewer has consumed the last.
                # Any departure, stall or loss of the GUI releases the sensor.
                if not select.select([sock], [], [], 1.2)[0] or sock.recv(3) != b'N':
                    break
    except End as exc:
        state = str(exc)
    except dbus.DBusException:
        state = 'locked'
    except (ValueError, OSError, subprocess.SubprocessError):
        state = 'device'
    mark(state, count, CLOCK()-start)
    sock.sendall(state.encode('ascii'))


def run():
    resource.setrlimit(resource.RLIMIT_CORE, (0,0))
    os.umask(0o077)
    need(os.geteuid() == 0 and len(sys.argv)==6)
    session = Session()
    runtime = '/run/user/10000'
    env = dict(PATH='/usr/bin:/bin', LANG='C.UTF-8', HOME='/home/user', USER='user',
               XDG_RUNTIME_DIR=runtime, WAYLAND_DISPLAY='wayland-0', GDK_BACKEND='wayland',
               DBUS_SESSION_BUS_ADDRESS='unix:path='+runtime+'/bus',
               GSETTINGS_BACKEND='memory', GIO_USE_VFS='local', XDG_CACHE_HOME=runtime+'/daisy-scope-cache')
    parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    with parent, child:
        app = subprocess.Popen(['/usr/bin/python3','-I','-B',str(HERE/'viewer.py'),str(child.fileno())],
            cwd='/',env=env,user=10000,group=10000,extra_groups=(),pass_fds=(child.fileno(),),
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        child.close()
        parent.settimeout(1.5)
        mark('opening')
        try:
            while True:
                if not select.select([parent], [], [], 1800)[0]:
                    break
                op = parent.recv(4)
                if not op:
                    break
                if op == b'UI':
                    mark('ready')
                elif op == b'S':
                    preview(parent, session)
                elif op not in (b'X',b'N'):
                    break
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            pass
        finally:
            parent.close()
            try:
                app.wait(2)
            except subprocess.TimeoutExpired:
                app.terminate()
                app.wait(3)
            mark('closed' if app.returncode == 0 else 'ui-exit')


if __name__ == '__main__':
    run()
