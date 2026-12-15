# SPDX-License-Identifier: GPL-2.0-or-later
"""An independent physical wake path. Never exposed through the UI socket."""
import fcntl
import os
from pathlib import Path

def unique(paths):
    item, = paths
    return item
import select
import struct
import time

from enrollment import compare, Refused, require

EVENT = struct.Struct('@llHHi')
LIMIT = 3


def clock():
    return time.clock_gettime(time.CLOCK_BOOTTIME)


def screen():
    panel = unique(Path('/sys/class/drm').glob('card*-DSI-1'))
    states = (unique(Path('/sys/class/backlight').glob('*/bl_power')), panel/'enabled', panel/'dpms')
    actual = tuple(path.read_text().strip() for path in states)
    return {('4','disabled','Off'):'off', ('0','enabled','On'):'on'}.get(actual, 'transition')


def open_button():
    # Narrowly select the PMIC button. No input grab, injection or key logging.
    names = [p for p in Path('/sys/class/input').glob('event*/device/name')
             if p.read_text().strip() == 'pm8941_pwrkey']
    require(len(names) == 1)
    item = names[0].parent.parent
    fd = os.open(Path('/dev/input')/item.name, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
    try:
        dev = os.fstat(fd).st_rdev
        require(f'{os.major(dev)}:{os.minor(dev)}' == (item/'dev').read_text().strip())
        fcntl.ioctl(fd, 0x400445a0, struct.pack('i', time.CLOCK_BOOTTIME))
        return fd
    except BaseException:
        os.close(fd)
        raise


def press(fd, cancel=False):
    found = False
    while select.select([fd], [], [], 0)[0]:
        data = os.read(fd, EVENT.size * 32)
        require(data and len(data) % EVENT.size == 0)
        for sec, us, kind, code, value in EVENT.iter_unpack(data):
            if (kind, code, value) == (0, 3, 0):  # SYN_DROPPED
                raise Refused('stale')
            if (kind, code, value) != (1, 116, 1):
                continue
            if cancel:
                return True
            require(not found and 0 <= clock() - sec - us*1e-6 <= .65, 'stale')
            found = True
    return found


class LockScreen:
    """Only for an existing, previously unlocked local session on this boot."""
    def __init__(self, desktop, capture, match, notify, now=clock):
        self.desktop = desktop
        self.capture, self.match, self.notify, self.now = capture, match, notify, now
        self.bound = None
        self.failures = 0

    def observe(self):
        session, locked = self.desktop.active()
        if not locked:
            self.bound, self.failures = session, 0
        elif self.bound != session:
            self.bound = None

    def attempt(self, display, interrupted, initial=None):
        session = self.bound
        require(session is not None and (initial or display()) == 'off', 'locked')
        self.desktop.verify(session, locked=True)
        if self.failures >= LIMIT:
            return False
        store = self.desktop.store(session)
        profile = store.read()
        if not profile.armed:
            return False
        start = self.now()
        while display() != 'on':
            require(self.now()-start < 2.5 and not interrupted(), 'stale')
            time.sleep(.045)
        offset = self.now() - time.monotonic()

        def guard():
            require(self.now()-start < 21 and not interrupted() and display() == 'on', 'stale')
            require(abs(self.now()-time.monotonic()-offset) < .1, 'stale')
            self.desktop.verify(session, locked=True)

        def progress(msg):
            if msg['event'] == 'place':
                self.notify(session, 'place')

        guard()
        try:
            sample = self.capture(progress, guard, True)
            taken = self.now()
            guard()
            # Charge a completed capture before processing. Incomplete waits
            # never reset the failure count. Only an observed open session can.
            self.failures += 1
            if compare(profile, sample, self.match) < 2:
                guard()
                self.notify(session, 'pin' if self.failures >= LIMIT else 'denied')
                return False
            require(store.read() == profile and self.now()-taken < 1.65, 'stale')
            guard()
            # Recheck timing after the last synchronous logind query.
            require(self.now()-taken < 1.65 and not interrupted() and display() == 'on'
                    and abs(self.now()-time.monotonic()-offset) < .1, 'stale')
            return self.desktop.unlock(session)
        except Refused as exc:
            if str(exc) in ('partial','blur','duplicate','unstable','weak'):
                guard()
                self.notify(session, 'pin' if self.failures >= LIMIT else 'unreadable')
            return False
        finally:
            self.notify(session, 'clear-place')
