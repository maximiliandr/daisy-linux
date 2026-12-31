# SPDX-License-Identifier: GPL-2.0-or-later
"""Daisy camera service. Start only via its system unit, with no arguments."""
from contextlib import contextmanager, ExitStack
import fcntl
import json
import os
from pathlib import Path
import pwd
import re
import resource
import select
import signal
import stat
import subprocess
import sys
import tempfile
import time
import uuid

if __name__ == '__main__':
    if not sys.flags.isolated or Path(__file__) != Path('/opt/daisy-photo-app-v1/supervisor.py'):
        raise SystemExit('Use the packaged service')
    sys.path.insert(0, '/opt/daisy-photo-app-v1')

from inventory import PREFIX, SDK, VIDEO, need, trusted, verified_ids
from session import Device, sensor_node
from resources import ResourceError

UID = 10000
HOME = Path('/home/user')
RUNTIME = Path('/run/user/10000')
PANEL, = Path('/sys/class/drm').glob('card*-DSI-1/dpms')
ROOT = Path('/run/daisy-photo-app')
STATUS = Path('/run/daisy-photo-app-status.json')
MARKER = Path('/run/daisy-photo-app-transition')
LOCK = Path('/run/daisy-rear-id-ram-boot.lock')
SYSTEM = dict(PATH='/usr/sbin:/usr/bin:/sbin:/bin', LANG='C.UTF-8')
NULL = subprocess.DEVNULL
CONFIG = """version: 1
configuration:
  pipelines_match_list: [simple]
  software_isp:
    mode: cpu
    threads: 4
    copy_input_buffer: true
"""


class Cancelled(Exception):
    pass


def publish(ui, status, stage='', error=''):
    # No paths from the client, command lines or exception details in public status.
    message = dict(status=status, stage=stage, error=error, run=str(ui.parent), ui=str(ui))
    with tempfile.NamedTemporaryFile(dir=STATUS.parent, delete=False) as tmp:
        tmp.write((json.dumps(message) + '\n').encode())
        tmp.flush()
        os.fchmod(tmp.fileno(), 0o644)
    os.replace(tmp.name, STATUS)


def login(*args):
    return subprocess.check_output(['/usr/bin/loginctl', '--no-pager', *args], env=SYSTEM,
                                   stdin=NULL, timeout=4, text=True).strip()


def active_session():
    sid = login('show-seat', 'seat0', '-p', 'ActiveSession', '--value')
    need(re.fullmatch('[a-zA-Z0-9_]+', sid), 'no local session')
    props = login('show-session', sid, '-p', 'User', '-p', 'Active', '-p', 'Remote',
                  '-p', 'LockedHint', '-p', 'Type')
    need(dict(line.split('=', 1) for line in props.splitlines()) ==
         dict(User=str(UID), Active='yes', Remote='no', LockedHint='no', Type='wayland'),
         'no unlocked local Wayland session')
    need(PANEL.read_text().strip() == 'On', 'display is off')
    return sid


def user_context():
    account = pwd.getpwnam('user')
    need(account.pw_uid == UID and account.pw_dir == str(HOME) and account.pw_gid != 0,
         'unexpected user layout')
    groups = os.getgrouplist(account.pw_name, account.pw_gid)
    need(0 not in groups, 'unexpected group')
    info = RUNTIME.lstat()
    need(stat.S_ISDIR(info.st_mode) and info.st_uid == UID and not info.st_mode & 0o077,
         'runtime directory')

    def socket(p):
        s = p.lstat()
        return s.st_uid == UID and stat.S_ISSOCK(s.st_mode)

    displays = [p.name for p in RUNTIME.glob('wayland-*')
                if re.fullmatch('wayland-[0-9]+', p.name) and socket(p)]
    need(len(displays) == 1 and socket(RUNTIME / 'bus'), 'session sockets')
    env = dict(SYSTEM, HOME=str(HOME), USER='user', LOGNAME='user',
               XDG_RUNTIME_DIR=str(RUNTIME), WAYLAND_DISPLAY=displays[0],
               DBUS_SESSION_BUS_ADDRESS='unix:path=' + str(RUNTIME / 'bus'))
    return dict(user=UID, group=account.pw_gid, extra_groups=groups, env=env,
                stdin=NULL, stderr=NULL, start_new_session=True)


def camera_environment(ui):
    return dict(SDL_VIDEODRIVER='wayland', SDL_AUDIODRIVER='dummy',
                DAISY_RESOLUTION_MODE='rear12', XDG_CONFIG_HOME=str(ui / 'xdg-config'),
                LD_LIBRARY_PATH=':'.join(str(p) for p in
                    (PREFIX / 'raw8', SDK / 'lib', SDK / 'lib/runtime', PREFIX / 'lib')),
                LIBCAMERA_IPA_MODULE_PATH=str(SDK / 'lib/libcamera/ipa'),
                LIBCAMERA_IPA_PROXY_PATH=str(SDK / 'libexec/libcamera'),
                LIBCAMERA_IPA_CONFIG_PATH=str(PREFIX) + ':' + str(SDK / 'share/libcamera/ipa'),
                LIBCAMERA_PIPELINES_MATCH_LIST='simple', LIBCAMERA_SOFTISP_MODE='cpu',
                LIBCAMERA_LOG_LEVELS='*:WARN')


def client(sensor, ui):
    # This interpreter was started with the user's credentials already in effect.
    need(os.getuid() == os.geteuid() == UID, 'client identity')
    need((sensor == 'isp' or re.fullmatch('/dev/v4l-subdev[0-9]+', sensor)) and
         re.fullmatch('/run/daisy-photo-app/[a-f0-9]{32}/ui', str(ui)), 'client arguments')
    os.chdir(ui)
    if os.path.lexists('command'):
        return 0
    config = ui / 'xdg-config/libcamera'
    config.mkdir(parents=True, mode=0o700, exist_ok=True)
    (config / 'configuration.yaml').write_text(CONFIG)
    album = HOME / 'DCIM/Daisy'
    album.mkdir(parents=True, exist_ok=True)
    (HOME / '.config/daisy-camera').mkdir(parents=True, exist_ok=True)
    resource.setrlimit(resource.RLIMIT_FSIZE, (96 * 1024**2,) * 2)
    app = str(PREFIX / 'daisy-camera')
    env = dict(os.environ, **camera_environment(ui))
    try:
        fd = os.open(RUNTIME / 'daisy-camera-launch.lock', os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        with os.fdopen(fd, 'rb') as choice:
            if stat.S_ISREG(os.fstat(fd).st_mode) and choice.read(3) == b'ru':
                env.update(LANG='ru_RU.UTF-8', LANGUAGE='ru')
    except OSError:
        pass
    os.execve(app, [app, sensor, str(album), str(ui)], env)


def stop(process, grace=5):
    try:
        process.wait(timeout=grace)
    except subprocess.TimeoutExpired:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


@contextmanager
def prevent_sleep():
    ready = 'import sys\nprint("READY",flush=True)\nsys.stdin.buffer.read()'
    command = ['/usr/bin/systemd-inhibit', '--what=sleep', '--mode=block',
               '--who=Daisy camera', '--why=Camera session in progress',
               sys.executable, '-I', '-B', '-c', ready]
    with subprocess.Popen(command, env=SYSTEM, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
        try:
            need(select.select([p.stdout], [], [], 5)[0] and p.stdout.readline() == b'READY\n',
                 'suspend inhibitor unavailable')
            yield p
        finally:
            p.stdin.close()
            stop(p)


@contextmanager
def prevent_idle(user):
    command = ['/usr/bin/gnome-session-inhibit', '--app-id=org.daisy.Camera',
               '--reason=Camera preview', '--inhibit=idle', '--inhibit-only']
    check = ['/usr/bin/gdbus', 'call', '--session', '--dest', 'org.gnome.SessionManager',
             '--object-path', '/org/gnome/SessionManager',
             '--method', 'org.gnome.SessionManager.IsInhibited', '8']
    with subprocess.Popen(command, stdout=NULL, **user) as p:
        try:
            for _ in range(20):
                need(p.poll() is None, 'inhibitor exited')
                query = subprocess.run(check, stdout=subprocess.PIPE, timeout=2, **user)
                if query.returncode == 0 and query.stdout.strip() == b'(true,)':
                    break
                time.sleep(.1)
            else:
                raise RuntimeError('idle inhibition not confirmed')
            yield p
        finally:
            stop(p, 0)


@contextmanager
def exclusive():
    fd = os.open(LOCK, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600)
    try:
        st = os.fstat(fd)
        need(stat.S_ISREG(st.st_mode) and st.st_uid == 0 and not st.st_mode & 0o077,
             'camera lock type')
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield
    finally:
        os.close(fd)


@contextmanager
def transition(device):
    # This file outlives RuntimeDirectory, including forced service stops.
    with MARKER.open('x') as pending:
        pending.write('pending\n')
    try:
        yield
    finally:
        if device.clean:
            MARKER.unlink()


def group_alive(group):
    # Only query the child's process group. Never signal unrelated applications.
    try:
        os.killpg(group, 0)
    except ProcessLookupError:
        return False
    for p in Path('/proc').iterdir():
        if p.name.isdigit():
            try:
                raw = (p / 'stat').read_bytes()
                parts = raw[raw.rindex(b')') + 2:].split()
                if int(parts[2]) == group and parts[0] != b'Z':
                    return True
            except (FileNotFoundError, ProcessLookupError):
                continue
    return False


def off_since(first, now):
    try:
        if PANEL.read_text().strip() == 'On':
            return None
    except OSError:
        pass
    return now if first is None else first



# R8 and ISP share the same seat, lock, inhibitor and restoration rules.
# Exit values request one of the fixed modes only. Bit 6 retains Video UI.
PROFILES = {40: (0, False, False), 41: (0, True, False),
            42: (1280, False, False), 43: (1280, True, False),
            44: (1920, False, False), 45: (1280, False, True),
            47: (1280, False, False)}
AVAILABLE = (40, 41, 42, 43, 44, 45, 47)
SUPPORT = Path('/usr/local/lib/daisy-optics/f71172916fc85719acae61df2a0aabdcea9e7fbb64f406e2d1fcf2a05a885965')
PINNED = {'daisy_camera_vfe.ko': '3fb5853f0e10774dc2f469f12ffe22fd219af3cfb1743dc0b819a3c32e80bf66', 'daisy_depth.ko': 'd83a1016e653bdfbe28816f8e2de9d63d17d64dab8b1af2844321fd7a02fd308', 'isp_backend.py': '5ed0d46003adc204b59daec688a8a8e8c386c2960c723c753bf1cd6598672783', 'isp_bridge.py': '79d9f16a42ca393adc12eb4fb971b4136006429a41d27abf9790a6732a4b2b0c'}


def support():
    trusted(SUPPORT.parent, directory=True)
    trusted(SUPPORT, directory=True)
    import hashlib
    import importlib.util
    for name, digest in PINNED.items():
        f = SUPPORT / name
        trusted(f)
        need(hashlib.sha256(f.read_bytes()).hexdigest() == digest, 'ISP support mismatch')
    def load(name):
        spec = importlib.util.spec_from_file_location(name, SUPPORT / (name + '.py'))
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
        return m
    return load('isp_backend'), load('isp_bridge')


def valid_choice(value):
    return value in AVAILABLE or value - 64 in AVAILABLE


class Run:
    def __init__(self):
        self.ui = ROOT / uuid.uuid4().hex / 'ui'
        self.device = None
        self.cancel = False
        self.holders = []
        self.rear = None
        self.target = None
        self.client = None

    def release_rear(self):
        stack,self.rear=self.rear,None
        self.target=None
        if stack is not None:
            stack.close()
            need(self.device.clean and not os.path.lexists(MARKER),'rear release incomplete')

    def handoff_id(self):
        # Only the normal exit of the old viewfinder can authorize a transfer.
        # Never let focus loss, the photo viewer or a crash pin a rear profile.
        p=self.client
        if p is None or self.cancel or not self.device.client_stopped:
            return None
        try:
            rc=p.wait(timeout=.19)
        except subprocess.TimeoutExpired:
            return None
        if not valid_choice(rc) or (rc&63) not in (42,44,45) or group_alive(p.pid):
            return None
        return rc

    def check_link(self):
        need(not self.device.clean and self.device.client_stopped and
             MARKER.is_file() and not MARKER.is_symlink() and
             MARKER.stat().st_ino==self.mark_id and MARKER.read_bytes()==b'pending\n',
             'unowned rear transition')
        need(self.device.ids==verified_ids() and self.sid==active_session(),'camera owner changed')
        self.device.verify_profile(True)
        self.device.idle(VIDEO,after=True)
        need(sensor_node()==self.node,'rear sensor changed')

    @contextmanager
    def rear_profile(self,stage):
        """One exclusive link configuration, with a separate stream per mode.

        Never carry a live stream, fd or camera client across the change.
        The original restoration callback and marker stay armed across the
        entire ownership interval, including failure to start the next UI.
        """
        keep=False
        try:
            if self.rear is None:
                need(self.device.clean and not os.path.lexists(MARKER),'busy rear profile')
                self.rear=ExitStack()
                self.rear.enter_context(transition(self.device))
                self.mark_id=MARKER.stat().st_ino
                self.node=self.rear.enter_context(self.device.capture(stage))
            else:
                need(self.target==self.mode and self.client is not None,'unexpected transfer')
                self.target=None
                self.check_link()
                stage('sensor')
                print('Rear profile reused', self.mode&63,flush=True)
            yield self.node
            dest=self.handoff_id()
            if dest is not None:
                # Only the departing rear software client owns the raw path.
                self.check_link()
                backend,_=support()
                if backend.reusable(self.node, software=(self.mode & 63) == 40):
                    self.target=dest
                    self.until=time.monotonic()+9
                    keep=True
        finally:
            if not keep:
                self.release_rear()

    def request_stop(self, *_):
        self.cancel = True

    def stage(self, name):
        if name == 'closing':
            publish(self.ui, 'CLOSING')
            return
        if self.cancel or os.path.lexists(self.ui / 'command'):
            raise Cancelled()
        need(all(p.poll() is None for p in self.holders), 'inhibitor lost')
        publish(self.ui, 'STARTING', stage=name)

    def launch(self, user, sensor, bridge=None):
        self.stage('connect')
        need(active_session() == self.sid, 'session changed')
        cmd = [sys.executable, '-I', '-B', str(PREFIX / 'supervisor.py'),
               '--client', sensor, str(self.ui)]
        with subprocess.Popen(cmd, stdout=NULL, **user) as p:
            self.client=p
            if bridge:
                bridge.child_started()
            else:
                self.device.client_stopped = False
            try:
                publish(self.ui, 'RUNNING')
                deadline = time.monotonic() + 43200
                dark = None
                next_light_check = 0
                while p.poll() is None:
                    now = time.monotonic()
                    if self.target is not None and now>self.until:
                        self.release_rear()
                    if now >= next_light_check:
                        dark = off_since(dark, now)
                        next_light_check = now + .2
                    # Normal closure belongs to the UI. Allow time for finalization.
                    if (self.cancel or now >= deadline or (dark is not None and now - dark >= 10) or
                            any(h.poll() is not None for h in self.holders)):
                        p.terminate()
                        break
                    if bridge:
                        bridge.tick()
                    else:
                        time.sleep(.2)
            finally:
                # The UI drains its encoder on SIGTERM. Reap it before any driver change.
                stop(p, 30)
                for _ in range(75):
                    if not group_alive(p.pid):
                        self.device.client_stopped = True
                        break
                    time.sleep(.2)
            need(self.cancel or p.returncode == 0 or valid_choice(p.returncode), 'camera process failed')
            need(self.device.client_stopped and not group_alive(p.pid), 'camera group not gone')
            return 0 if self.cancel else p.returncode

    def start(self):
        trusted(ROOT, directory=True)
        self.ui.parent.mkdir(mode=0o700)
        self.ui.parent.chmod(0o711)
        self.ui.mkdir(mode=0o700)
        self.stage('session')
        self.sid = active_session()
        user = user_context()
        os.chown(self.ui, UID, user['group'])
        self.stage('check')
        self.device = Device(verified_ids())
        trusted(SDK, directory=True)
        with ExitStack() as stack:
            self.holders.append(stack.enter_context(prevent_sleep()))
            self.holders.append(stack.enter_context(prevent_idle(user)))
            stack.callback(self.release_rear)
            mode = 40
            fallback = False
            while mode and not self.cancel:
                self.mode=mode
                need(self.target in (None,mode),'unexpected mode sequence')
                if self.target is not None and time.monotonic()>self.until:
                    self.release_rear()
                self.stage('check')
                need(active_session() == self.sid, 'session changed')
                profile = mode & 63
                width, front, fast = PROFILES[profile]
                user['env'].update(DAISY_CAPTURE_ID=str(mode),
                                   DAISY_CAPTURE_LIST=','.join(map(str, AVAILABLE)),
                                   DAISY_ISP_FAILED='1' if fallback else '0')
                fallback = False
                if not width:
                    need(self.rear is None,'standard mode needs a fresh profile')
                    self.device = Device(verified_ids())
                    with self.rear_profile(self.stage) as sensor:
                        mode = self.launch(user, sensor)
                else:
                    current = {}
                    try:
                        b, ipc = support()
                        def stage(tag):
                            if tag != 'closing':
                                need(active_session() == self.sid, 'inactive seat')
                                self.stage(tag)
                        @contextmanager
                        def acquire():
                            # The UI never receives a descriptor for the sensor.
                            # Only this block owns the privileged camera reader.
                            if self.rear is None:
                                self.device = Device(verified_ids())
                            else:
                                need(self.target==self.mode and profile in (42,44,45),
                                     'unexpected camera reuse')
                            current.clear()
                            secondary = ((SUPPORT/'daisy_depth.ko', PINNED['daisy_depth.ko'])
                                         if profile == 47 else None)
                            with b.session(sys.modules[__name__], self.device, stage,
                                           SUPPORT/'daisy_camera_vfe.ko',
                                           PINNED['daisy_camera_vfe.ko'], current,
                                           width, front, fast, secondary=secondary,
                                           rear_lease=self.rear_profile if profile in (42,44,45) else None) as stream:
                                self.isp_metrics = current
                                publish(self.ui, 'RUNNING')
                                yield stream
                            print('VFE close', current.get('driver',''), flush=True)
                        length = width*(width*3//4)*3//2 + (32 if front or profile == 47 else 64)
                        with ipc.Bridge(length, acquire) as bridge:
                            mode = self.launch(bridge.arguments(user), 'isp', bridge)
                            print('VFE delivered', bridge.sent, 'skipped', bridge.skipped, flush=True)
                    except Cancelled:
                        raise
                    except Exception as exc:
                        self.release_rear()
                        print('VFE failed', type(exc).__name__, str(exc)[:200],
                              current.get('driver',''), flush=True)
                        # Only fall back following a clean restore and a known idle bus.
                        if (self.cancel or not self.device.clean or os.path.lexists(MARKER) or
                                not current.get('restored', False) or
                                (current.get('frames') and not current.get('verified'))):
                            raise
                        fallback, mode = True, (41 if front else 40) + (mode & 64)
                if self.target is not None and (self.target!=mode or self.cancel):
                    self.release_rear()
                if self.rear is None:
                    need(self.device.clean and not os.path.lexists(MARKER),'unclean mode switch')
                else:
                    need(self.target==mode and (mode&63) in (42,44,45)
                         and not self.device.clean and MARKER.is_file(),
                         'inconsistent rear transfer')

    def execute(self):
        if os.path.lexists(MARKER):
            publish(self.ui, 'ERROR', error='restore')
            return 1
        error = ''
        try:
            self.start()
        except Cancelled:
            pass
        except ResourceError as exc:
            error = 'busy' if 'descriptor exclusion' in str(exc) else 'resources'
            reason = str(exc).split(':', 1)[0].split('/', 1)[0]
            if not re.fullmatch(r'[a-zA-Z0-9 ._-]{1,76}', reason):
                reason = 'observation'
            print('Camera refusal', reason, type(exc.__cause__).__name__, flush=True)
        except Exception as exc:
            print('Camera session exception', type(exc).__name__, flush=True)
            error = 'session'
        clean = (self.device is None or self.device.clean) and not os.path.lexists(MARKER)
        if not clean:
            error = 'restore'
        publish(self.ui, 'ERROR' if error else 'CLOSED', error=error)
        # A refusal before takeover or a clean rollback must leave the unit inactive.
        # An unconfirmed restore is a service failure, even if the UI exited normally.
        return 0 if clean else 1


def main():
    os.umask(0o077)
    if len(sys.argv) == 4 and sys.argv[1] == '--client':
        return client(sys.argv[2], Path(sys.argv[3]))
    need(len(sys.argv) == 1 and os.getuid() == os.geteuid() == 0, 'invalid service invocation')
    run = Run()
    for sig in (signal.SIGTERM, signal.SIGINT):
        signal.signal(sig, run.request_stop)
    with ExitStack() as stack:
        try:
            stack.enter_context(exclusive())
        except BlockingIOError:
            pending = os.path.lexists(MARKER)
            publish(run.ui, 'ERROR', error='restore' if pending else 'busy')
            return 1 if pending else 0
        return run.execute()


if __name__ == '__main__':
    sys.exit(main())
