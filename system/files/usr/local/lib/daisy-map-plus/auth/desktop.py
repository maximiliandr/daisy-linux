# SPDX-License-Identifier: GPL-2.0-or-later
"""Bind a decision to the active seat, logind owner, session and account."""
from dataclasses import dataclass
import os
from pathlib import Path
import pwd
import socket
import struct
import subprocess
import time

from gi.repository import Gio, GLib

from enrollment import Refused, Store, require
from lockscreen import screen

LOGIN = 'org.freedesktop.login1'
BASE = '/org/freedesktop/login1'
SESSION = LOGIN + '.Session'
PROPS = 'org.freedesktop.DBus.Properties'
DATA = '/var/lib/daisy-fingerprints'
ACTION = 'org.daisytools.Fingerprint.manage'


@dataclass(frozen=True)
class Local:
    owner: str
    path: str
    uid: int
    name: str
    sid: str
    stamp: int


def account(owner, path, properties):
    p = properties
    uid = int(p['User'][0])
    require(uid > 0 and p['Active'] and not p['Remote'] and p['Class'] == 'user'
            and p['Type'] == 'wayland' and p['State'] == 'active'
            and p['Seat'][0] == 'seat0' and p['Id'] and p['TimestampMonotonic'], 'locked')
    require(pwd.getpwuid(uid).pw_name == p['Name'], 'locked')
    return Local(owner, path, uid, p['Name'], p['Id'], p['TimestampMonotonic']), bool(p['LockedHint'])


def process_start(pid, uid):
    proc = Path('/proc')/str(pid)
    start = int((proc/'stat').read_text().rsplit(')', 1)[1].split()[19])
    row, = [l for l in (proc/'status').read_text().splitlines() if l.startswith('Uid:')]
    require(list(map(int, row.split()[1:])) == [uid]*4 and start > 0, 'denied')
    return start


def peer(conn):
    pid, uid, _ = struct.unpack('3i', conn.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))
    require(pid > 1 and uid > 0, 'denied')
    return pid, uid, process_start(pid, uid)


def wait_authorization(proc, guard, timeout=90):
    """Keep the request bound to the peer and session during the prompt."""
    deadline = time.monotonic() + timeout
    try:
        while True:
            guard()
            remaining = deadline - time.monotonic()
            require(remaining > 0, 'denied')
            try:
                status = proc.wait(timeout=min(.2, remaining))
            except subprocess.TimeoutExpired:
                continue
            require(status == 0 and time.monotonic() < deadline, 'denied')
            guard()
            return
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=.5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def authenticate(peer_id, guard):
    pid, uid, start = peer_id
    guard()
    require(process_start(pid, uid) == start, 'denied')
    try:
        # Bind the check to the caller's PID, start time and real UID. Never
        # put a PIN in this process, the protocol or a command argument.
        command = ['/usr/bin/pkcheck', '--action-id', ACTION, '--process',
                   f'{pid},{start},{uid}', '--allow-user-interaction']
        with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL) as proc:
            wait_authorization(proc, guard)
    except (OSError, subprocess.SubprocessError) as exc:
        raise Refused('denied') from exc
    require(process_start(pid, uid) == start, 'denied')


class Desktop:
    def __init__(self):
        self.bus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)

    def call(self, owner, path, interface, method, params=None):
        return self.bus.call_sync(owner, path, interface, method, params, None,
                                  Gio.DBusCallFlags.NO_AUTO_START, 800, None).unpack()

    def active(self):
        owner, = self.call('org.freedesktop.DBus', '/org/freedesktop/DBus',
                           'org.freedesktop.DBus', 'GetNameOwner', GLib.Variant('(s)', (LOGIN,)))
        props, = self.call(owner, BASE+'/seat/seat0', PROPS, 'GetAll',
                           GLib.Variant('(s)', (LOGIN+'.Seat',)))
        sid, path = props['ActiveSession']
        require(sid and path.startswith(BASE + '/session/'), 'locked')
        fields, = self.call(owner, path, PROPS, 'GetAll', GLib.Variant('(s)', (SESSION,)))
        require(fields['Id'] == sid, 'locked')
        return account(owner, path, fields)

    def verify(self, session, locked):
        require(self.active() == (session, locked), 'locked')

    def check_caller(self, session, peer_id):
        pid, uid, start = peer_id
        require(uid == session.uid and process_start(pid, uid) == start, 'denied')
        try:
            path, = self.call(session.owner, BASE, LOGIN+'.Manager', 'GetSessionByPID',
                              GLib.Variant('(u)', (pid,)))
        except GLib.Error as exc:
            # Applications launched by the user manager may not be members
            # of a logind session scope. Only accept that user's app slice.
            require(Gio.DBusError.get_remote_error(exc) == LOGIN+'.NoSessionForPID', 'denied')
            group = Path(f'/proc/{pid}/cgroup').read_text().splitlines()
            prefix = f'0::/user.slice/user-{uid}.slice/user@{uid}.service/app.slice/'
            require(any(line.startswith(prefix) for line in group), 'denied')
        else:
            require(path == session.path, 'denied')
        require(screen() == 'on', 'locked')
        self.verify(session, locked=False)

    def store(self, session):
        return Store(DATA, f'{session.uid}:{session.name}'.encode('utf-8'))

    def unlock(self, session):
        # Caller has just checked the lock, clock, profile and display.
        self.call(session.owner, session.path, SESSION, 'Unlock')
        for _ in range(12):
            current, locked = self.active()
            require(current == session, 'locked')
            if not locked:
                return True
            time.sleep(.10)
        return False


def notify(session, kind):
    # Best-effort, one way, fixed words only. No replies or authorization.
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM | socket.SOCK_NONBLOCK) as s:
            s.sendto(kind.encode('ascii'), f'\0org.daisytools.Fingerprint.notice.{session.uid}')
    except OSError:
        pass
