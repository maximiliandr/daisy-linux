#!/usr/bin/python3 -I
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Single-contact Daisy DN2 acquisition for a trusted service. No storage."""
from contextlib import contextmanager
import ctypes
import errno
import fcntl
import math
import os
from pathlib import Path
import resource
import select
import signal
import stat
import struct
import subprocess
import sys
import time
import zlib

RUNTIME = Path('/run/daisy-fingerprints')
CAMERA_LOCK = Path('/run/daisy-rear-id-ram-boot.lock')
DRIVER = Path('/sys/module/daisy_goodix_live')
BUILD_IDS = (bytes.fromhex('e7a35ed34b58020e390dd463689473d2053fbfba'),
             bytes.fromhex('141b9dac6ff6d8e01a3dfecd75bd1ed069704128'))
DEVICE = Path('/dev/daisy-goodix')
DT = Path('/sys/firmware/devicetree/base')
PACKET = struct.Struct('<IIIiQQIIII')
REVERSE = bytes(int(f'{n:08b}'[::-1], 2) for n in range(256))
DG_CAPTURE, DG_CANCEL = 0x4701, 0x4702
OPEN = os.O_CLOEXEC | os.O_NONBLOCK | os.O_NOFOLLOW
STOP = False


class Failure(Exception):
    pass


def need(condition, reason='sensor'):
    if not condition:
        raise Failure(reason)


def unpack(data, expected):
    """Validate ABI v1, then recover four 12-bit samples per six bytes."""
    need(len(data) == 10616)
    magic, version, seq, status, _, _, _, chip, length, flags = PACKET.unpack_from(data)
    need((magic, version, seq, status, chip >> 8, length, flags) ==
         (0x31464744, 1, expected, 0, 0x220f, 10564, 3) and data[-4:] == bytes(4))
    payload = data[PACKET.size:-8]
    # CRC-32/MPEG-2 over all 88 rows, including the 24 unused rows.
    reflected = zlib.crc32(payload.translate(REVERSE)) ^ 0xffffffff
    crc = reflected.to_bytes(4, 'little').translate(REVERSE)
    need(data[-8:-4] == crc[2:] + crc[:2])
    image = [0] * 5120
    for column in range(80):
        start = 132 * column
        for row in range(0, 64, 4):
            p = start + 3 * row // 2
            a, b, c, d, e, f = payload[p:p+6]
            first = (d << 16) | (a << 8) | b
            second = (e << 16) | (f << 8) | c
            i = row * 80 + column
            image[i:i+320:80] = first & 4095, first >> 12, second & 4095, second >> 12
    return image


def normalize(background, current, *, release=None):
    # Discard one pixel on each edge. Interpolate the 2nd and 98th percentiles.
    diff = [background[i] - current[i] for y in range(1, 63)
            for i in range(y * 80 + 1, y * 80 + 79)]
    ordered = sorted(diff)
    lo = .3 * ordered[96] + .7 * ordered[97]
    hi = .7 * ordered[4738] + .3 * ordered[4739]
    span = hi - lo
    if release is not None:
        level = (sum(map(abs, diff)) + len(diff)//2) // len(diff)
        release.observe(span, level)
    if span < 150:
        return span, None
    return span, bytes(0 if d <= lo else 255 if d >= hi else int((d-lo)*255/span)
                       for d in diff)


def quality(image):
    """Check coverage and ridge coherence on a 7 by 6 grid."""
    active, coherence = 0, []
    for y in range(1, 61, 10):
        for x in range(4, 74, 10):
            total = squares = xx = yy = xy = 0
            for row in range(y, y+10):
                for i in range(row*78+x, row*78+x+10):
                    total += image[i]
                    squares += image[i] ** 2
                    dx = image[i+1] - image[i-1]
                    dy = image[i+78] - image[i-78]
                    xx += dx*dx
                    yy += dy*dy
                    xy += dx*dy
            active += 100 * squares - total * total > 6250000
            coherence.append(math.hypot(xx-yy, 2*xy) / max(1, xx+yy))
    coherence.sort()
    need(active >= 36, 'partial')
    need(round(50 * (coherence[20] + coherence[21])) >= 76, 'blur')


def now():
    return time.clock_gettime(time.CLOCK_BOOTTIME)


def notify(event):
    line = (event + '\n').encode('ascii')
    need(os.write(2, line) == len(line))


def cancel(*_):
    global STOP
    STOP = True


def checkpoint(deadline):
    need(not STOP)
    need(now() < deadline, 'timeout')
    watch = select.poll()
    for fd in (1, 2):
        watch.register(fd, 0)  # Only hangup, invalid or broken pipe.
    need(not watch.poll(0))


def pause(seconds, deadline):
    end = now() + seconds
    while True:
        checkpoint(deadline)
        remaining = end - now()
        if remaining <= 0:
            return
        time.sleep(min(.05, remaining))


def empty_bus():
    return (not os.path.lexists('/sys/bus/platform/devices/spi_qup') and
            not any(Path('/sys/bus/spi/devices').iterdir()))


def platform():
    need(b'xiaomi,daisy' in (DT/'compatible').read_bytes().split(b'\0'))
    need((DT/'soc@0/pinctrl@1000000/gpio-reserved-ranges').read_bytes() ==
         struct.pack('>4I', 0, 4, 135, 4))
    need((DRIVER/'initstate').read_text().strip() == 'live')
    note = (DRIVER/'notes/.note.gnu.build-id').read_bytes()
    need(any(note == struct.pack('<III4s', 4, len(pin), 3, b'GNU\0') + pin
             for pin in BUILD_IDS))
    need(empty_bus(), 'busy')
    state = subprocess.run(['/usr/bin/systemctl', 'show', 'daisy-photo-app.service',
                            '-p', 'ActiveState', '--value'], timeout=2,
                           env={'PATH': '/usr/bin:/bin', 'LANG': 'C'},
                           stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL)
    need(state.returncode == 0 and state.stdout.strip() == b'inactive', 'busy')


def private(st, kind):
    need(kind(st.st_mode) and st.st_uid == 0 and st.st_nlink == 1 and
         stat.S_IMODE(st.st_mode) == 0o600)


@contextmanager
def locked(path):
    fd = os.open(path, OPEN | os.O_CREAT | os.O_RDWR, 0o600)
    try:
        private(os.fstat(fd), stat.S_ISREG)
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        need(os.path.samestat(path.lstat(), os.fstat(fd)))
        yield
    finally:
        os.close(fd)


@contextmanager
def sensor(deadline):
    RUNTIME.mkdir(mode=0o700, exist_ok=True)
    st = RUNTIME.lstat()
    need(stat.S_ISDIR(st.st_mode) and st.st_uid == 0 and not st.st_mode & 0o022)
    with locked(RUNTIME/'sensor.lock'), locked(CAMERA_LOCK):
        platform()
        checkpoint(deadline)
        before = DEVICE.lstat()
        private(before, stat.S_ISCHR)
        number = Path('/sys/class/misc/daisy-goodix/dev').read_text().strip()
        need(number == f'{os.major(before.st_rdev)}:{os.minor(before.st_rdev)}')
        fd = os.open(DEVICE, OPEN | os.O_RDONLY)
        try:
            need(os.path.samestat(before, os.fstat(fd)))
            yield fd
        finally:
            try:
                fcntl.ioctl(fd, DG_CANCEL)
            finally:
                os.close(fd)
                need(empty_bus())


def frames(fd, deadline):
    seq = 0
    while True:
        checkpoint(deadline)
        fcntl.ioctl(fd, DG_CAPTURE)
        limit = min(deadline, now() + 3.2)
        while not select.select([fd], [], [], .05)[0]:
            checkpoint(limit)
        checkpoint(limit)
        seq += 1
        yield unpack(os.read(fd, 10616), seq)


class Release:
    """Track only recent readings. Elapsed time alone is never a lift."""
    def __init__(self):
        self.recent = []
        self.low = 0

    def observe(self, span, level):
        # A visible outline can linger after the finger has gone. A large
        # drop over a few scans differs from slowly changing pressure.
        peak = max(self.recent, default=0)
        falling = level <= 800 and peak - level >= 360 and level * 5 <= peak * 3
        near_air = peak >= 320 and level <= 160
        self.low = self.low + 1 if span < 75 or near_air or falling else 0
        self.recent = self.recent[-3:] + [level]
        return self.low >= 2


def acquire(source, step, deadline, *, lock_screen=False):
    notify('free')
    pause(.7, deadline)
    next(source)  # Discard the warm-up scan.
    # Keep the clear-reader prompt during a transient. Discard the whole
    # noisy batch, never mix baselines and never extend the overall budget.
    batches = 1 if lock_screen else 3
    for batch in range(batches):
        if batch:
            pause(.18, deadline)
        empty = [next(source) for _ in range(3)]
        baseline = [sorted(triple)[1] for triple in zip(*empty)]
        if all(normalize(baseline, frame)[0] < 75 for frame in empty):
            break
    else:
        raise Failure('unstable')
    del empty
    notify('place')
    release = None if lock_screen else Release()
    candidate = None
    start = None
    pairs = 0
    while True:
        span, image = normalize(baseline, next(source), release=release)
        if start is not None:
            need(span >= 75 and now() - start <= 1.9, 'unstable')
        if image is None:
            need(step(None, 0) == 0)
            if candidate is not None and start is None:
                release = Release()
            candidate = None
            pairs = 0
            pause(.085 if start is None else .035, deadline)
            continue
        if start is None:
            if not lock_screen and candidate is None:
                # Ignore an isolated approach spike. Keep the first scan
                # for stability and start timing from that scan.
                candidate = now()
                need(step(image, len(image)) == 0)
                pause(.035, deadline)
                continue
            start = now() if lock_screen else candidate
            need(lock_screen or now() - start <= 1.9, 'unstable')
            notify('hold')
        score = step(image, len(image))
        need(0 <= score <= 240)
        pairs = pairs + 1 if score >= 8 else 0
        if pairs >= 2:
            elapsed = now() - start
            need(elapsed <= 1.9, 'unstable')
            if elapsed >= .140:
                break
        pause(.035, deadline)
    if lock_screen:
        quality(image)
        notify('lift')
        return image
    # Signal release even for a rejected stable contact. Only report a
    # recoverable quality failure after observing two clear frames.
    notify('lift')
    release.low = 0
    while release.low < 2:
        pause(.035, deadline)
        normalize(baseline, next(source), release=release)
    quality(image)
    return image


def load_step():
    path = Path(__file__).resolve().with_name('stability.so')
    info = path.lstat()
    need(stat.S_ISREG(info.st_mode) and info.st_uid == 0 and not info.st_mode & 0o022)
    step = ctypes.CDLL(str(path)).daisy_step
    step.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
    step.restype = ctypes.c_int
    return step


def run():
    deadline = now() + 15
    need(sys.argv[1:] in ([], ['--lock']) and os.getresuid() == (0, 0, 0))
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    need(ctypes.CDLL(None).prctl(4, 0, 0, 0, 0) == 0)  # PR_SET_DUMPABLE
    os.umask(0o077)
    for sig in (signal.SIGTERM, signal.SIGHUP, signal.SIGINT):
        signal.signal(sig, cancel)
    pipes = [os.readlink(f'/proc/self/fd/{fd}') for fd in (1, 2)]
    need(pipes[0] != pipes[1] and all(s.startswith('pipe:[') for s in pipes))
    for fd in (1, 2):
        os.set_blocking(fd, False)
    os.environ.update(OPENCV_OPENCL_RUNTIME='disabled', OPENCV_LOG_LEVEL='SILENT')
    step = load_step()
    try:
        with sensor(deadline) as fd:
            image = acquire(frames(fd, deadline), step, deadline,
                            lock_screen=sys.argv[1:] == ['--lock'])
    finally:
        need(step(None, 0) == 0)
    checkpoint(deadline)
    need(len(image) == 4836)
    sent = 0
    while sent < len(image):
        checkpoint(deadline)
        if select.select([], [1], [], .05)[1]:
            sent += os.write(1, image[sent:])


def main():
    try:
        run()
        return 0
    except Failure as exc:
        reason = str(exc)
    except OSError as exc:
        reason = 'busy' if exc.errno in (errno.EAGAIN, errno.EBUSY) else 'sensor'
    except Exception:
        reason = 'sensor'
    try:
        notify(reason)
    except (OSError, Failure):
        pass
    return 1


if __name__ == '__main__':
    sys.exit(main())
