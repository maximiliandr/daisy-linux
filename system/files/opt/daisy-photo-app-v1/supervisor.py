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

from inventory import PREFIX, SDK, need, trusted, verified_ids
from session import Device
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
    need(re.fullmatch('/dev/v4l-subdev[0-9]+', sensor) and
         re.fullmatch('/run/daisy-photo-app/[a-f0-9]{32}/ui', str(ui)), 'client arguments')
    os.chdir(ui)
    if os.path.lexists('command'):
        return 0
    config = ui / 'xdg-config/libcamera'
    config.mkdir(parents=True, mode=0o700)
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


class Run:
    def __init__(self):
        self.ui = ROOT / uuid.uuid4().hex / 'ui'
        self.device = None
        self.cancel = False
        self.holders = []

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

    def launch(self, user, sensor):
        self.stage('connect')
        need(active_session() == self.sid, 'session changed')
        cmd = [sys.executable, '-I', '-B', str(PREFIX / 'supervisor.py'),
               '--client', sensor, str(self.ui)]
        with subprocess.Popen(cmd, stdout=NULL, **user) as p:
            self.device.client_stopped = False
            try:
                publish(self.ui, 'RUNNING')
                deadline = time.monotonic() + 43200
                dark = None
                while p.poll() is None:
                    now = time.monotonic()
                    dark = off_since(dark, now)
                    # Normal closure belongs to the UI. Allow time for finalization.
                    if (self.cancel or now >= deadline or (dark is not None and now - dark >= 10) or
                            any(h.poll() is not None for h in self.holders)):
                        p.terminate()
                        break
                    time.sleep(.2)
            finally:
                # The UI drains its encoder on SIGTERM. Reap it before any driver change.
                stop(p, 30)
                for _ in range(75):
                    if not group_alive(p.pid):
                        self.device.client_stopped = True
                        break
                    time.sleep(.2)
            need(self.cancel or p.returncode == 0, 'camera process failed')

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
            self.stage('check')
            need(active_session() == self.sid, 'session changed')
            with transition(self.device), self.device.capture(self.stage) as sensor:
                self.launch(user, sensor)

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
        except Exception:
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
