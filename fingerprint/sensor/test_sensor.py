# SPDX-License-Identifier: LGPL-2.1-or-later
"""Synthetic inputs only. Never open a sensor or call system services."""
import ctypes
from contextlib import contextmanager, ExitStack
import errno
import math
import os
from pathlib import Path
import random
import stat
import struct
import sys
import unittest
from unittest.mock import patch, call

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import capture as c


def packet(samples):
    body = bytearray()
    for column in range(80):
        values = samples[column::80] + [2187] * 24
        for i in range(0, 88, 4):
            a, b, d, e = values[i:i+4]
            body.extend([a >> 8 | (b & 15) << 4, a & 255, d & 255, b >> 4,
                         e >> 4, d >> 8 | (e & 15) << 4])
    crc = 0xffffffff
    for byte in body:
        crc ^= byte << 24
        for _ in range(8):
            crc = (crc << 1 ^ (0x04c11db7 if crc >> 31 else 0)) & 0xffffffff
    header = struct.pack('<4I2Q4I', 0x31464744, 1, 1, 0, 16, 8, 1, 0x220f01, 10564, 3)
    return header + body + struct.pack('>HH', crc & 65535, crc >> 16) + bytes(4)


EMPTY = [2048] * 5120
RNG = random.Random(37)
WAVE = [1800 + round(195 * math.sin(.83*x + math.sin(y*.39) + .25*math.sin(x*.48+y*.25)))
        + RNG.randrange(-19, 20) for y in range(64) for x in range(80)]


class SensorTests(unittest.TestCase):
    def test_packet(self):
        values = [(i*97) % 4096 for i in range(5120)]
        raw = packet(values)
        self.assertEqual(c.unpack(raw, 1), values)
        for index in (0, 4, 8, 12, 37, 40, 44, 48, 48+121, -5, -1):
            changed = bytearray(raw)
            changed[index] ^= 1
            with self.assertRaises(c.Failure):
                c.unpack(changed, 1)
        for bad in (raw[:-1], raw + b'!', b''):
            with self.assertRaises(c.Failure):
                c.unpack(bad, 1)
        with self.assertRaises(c.Failure):
            c.unpack(raw, 2)

    def test_normalization_and_quality(self):
        changed = EMPTY.copy()
        for x in range(80):
            changed[x] = changed[63*80+x] = 0
        for y in range(64):
            changed[y*80] = changed[y*80+79] = 4095
        self.assertEqual(c.normalize(EMPTY, changed), (0, None))
        ramp = [2400 - x*10 for y in range(64) for x in range(80)]
        span, image = c.normalize(EMPTY, ramp)
        self.assertEqual(span, 750)
        self.assertEqual(len(image), 4836)
        self.assertEqual(image[:4], bytes([0, 0, 3, 6]))
        self.assertEqual(image[-2:], b'\xff\xff')
        with self.assertRaisesRegex(c.Failure, 'partial'):
            c.quality(bytes(4836))
        with self.assertRaisesRegex(c.Failure, 'blur'):
            c.quality(random.Random(2).randbytes(4836))
        c.quality(c.normalize(EMPTY, WAVE)[1])

    def simulate(self, scans, step, *, lock_screen=False):
        self.events = []
        with patch.object(c, 'notify', self.events.append), patch.object(c, 'pause'), \
                patch.object(c, 'now', side_effect=(i*.081 for i in range(64))):
            return c.acquire(iter(scans), step, 20, lock_screen=lock_screen)

    def test_native_stability(self):
        step = ctypes.CDLL(str(HERE/'stability.so')).daisy_step
        step.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
        step.restype = ctypes.c_int
        self.assertEqual(step(None, 0), 0)
        self.assertEqual(step(None, 4836), -1)
        self.assertEqual(step(b'bad', 3), -1)
        image = c.normalize(EMPTY, WAVE)[1]
        self.assertEqual(step(image, len(image)), 0)
        self.assertGreaterEqual(step(image, len(image)), 8)
        self.assertEqual(step(None, 0), 0)
        scans = [WAVE] + [EMPTY]*4 + [WAVE]*3 + [EMPTY, WAVE, EMPTY, EMPTY]
        self.assertEqual(self.simulate(scans, step), image)
        self.assertEqual(self.events, ['free', 'place', 'hold', 'lift'])
        self.assertEqual(step(None, 0), 0)

    def test_contact_failures(self):
        def fake(image, size):
            return 0
        with self.assertRaisesRegex(c.Failure, 'unstable'):
            self.simulate([EMPTY] + [EMPTY, EMPTY, WAVE]*3, fake)
        self.assertEqual(self.events, ['free'])
        with self.assertRaisesRegex(c.Failure, 'unstable'):
            self.simulate([EMPTY]*4 + [WAVE, WAVE, EMPTY], fake)
        with self.assertRaisesRegex(c.Failure, 'unstable'):
            self.simulate([EMPTY]*4 + [WAVE]*40, fake)
        self.assertEqual(self.events, ['free', 'place', 'hold'])

    def test_retry_initial_background_only_when_manual(self):
        scans = [EMPTY] + [EMPTY, EMPTY, WAVE]*2 + [EMPTY]*3 + [WAVE]*3 + [EMPTY]*2
        scores = iter((0, 14, 14))
        self.assertEqual(self.simulate(scans, lambda *_: next(scores)), c.normalize(EMPTY, WAVE)[1])
        self.assertEqual(self.events, ['free', 'place', 'hold', 'lift'])
        with self.assertRaisesRegex(c.Failure, 'unstable'):
            self.simulate(scans, lambda *_: 0, lock_screen=True)
        self.assertEqual(self.events, ['free'])

    def test_reset_after_approach(self):
        scans = [EMPTY]*4 + [WAVE, EMPTY] + [WAVE]*3 + [EMPTY]*2
        seen = []
        def step(image, size):
            seen.append(size)
            return 14 if len(seen) > 3 else 0
        self.simulate(scans, step)
        self.assertEqual(seen, [4836, 0, 4836, 4836, 4836])
        self.assertEqual(self.events, ['free', 'place', 'hold', 'lift'])
        with self.assertRaisesRegex(c.Failure, 'unstable'):
            self.simulate(scans, lambda *_: 0, lock_screen=True)
        self.assertEqual(self.events, ['free', 'place', 'hold'])

    def test_sustained_release(self):
        def check(levels):
            release = c.Release()
            return [i for i, level in enumerate(levels) if release.observe(500, level)]
        self.assertEqual(check([1200, 640, 1190, 680, 650]), [4])
        self.assertEqual(check([1200, 950, 930, 910, 890, 860, 825, 790, 760, 720, 680, 650]), [])
        self.assertEqual(check([1000, 159, 161, 980]), [2])
        self.assertEqual(check([820, 801, 799, 780, 160, 160]), [5])
        self.assertEqual(check([130, 130, 130, 130, 130, 130]), [])
        self.assertEqual(check([1500, 820, 820, 1500]), [])

    def test_wait_for_two_scans_after_lift(self):
        contact = [value - 200 for value in WAVE]
        residue = [2048 - (value - 2048)//4 for value in WAVE]
        self.assertGreater(c.normalize(EMPTY, residue)[0], 75)
        scores = iter((0, 14, 14))
        scans = [EMPTY]*4 + [contact]*3 + [residue, contact, residue, residue]
        result = self.simulate(scans, lambda *_: next(scores))
        self.assertEqual(result, c.normalize(EMPTY, contact)[1])
        with self.assertRaises(StopIteration):
            self.simulate(scans[:-1], lambda *_, s=iter((0, 14, 14)): next(s))

    def test_quality_rejection_after_release(self):
        for reason in ('partial', 'blur'):
            with patch.object(c, 'quality', side_effect=c.Failure(reason)), \
                    self.assertRaisesRegex(c.Failure, reason):
                self.simulate([EMPTY]*4 + [WAVE]*3 + [EMPTY, WAVE, EMPTY, EMPTY],
                              lambda *_, s=iter((0, 14, 14)): next(s))
            self.assertEqual(self.events, ['free', 'place', 'hold', 'lift'])
        with patch.object(c, 'quality', side_effect=c.Failure('partial')), \
                self.assertRaises(StopIteration):
            self.simulate([EMPTY]*4 + [WAVE]*3 + [EMPTY],
                          lambda *_, s=iter((0, 14, 14)): next(s))

    def test_bounded_wait(self):
        with patch.object(c, 'STOP', True), self.assertRaisesRegex(c.Failure, 'sensor'):
            c.checkpoint(100)
        with self.assertRaisesRegex(c.Failure, 'timeout'):
            c.checkpoint(-1)
        with patch.object(c, 'checkpoint', side_effect=[None, c.Failure('timeout')]), \
                patch.object(c.fcntl, 'ioctl'), patch.object(c.select, 'select', return_value=([], [], [])), \
                self.assertRaisesRegex(c.Failure, 'timeout'):
            next(c.frames(8, 1))

    def test_cancel_closes_before_unlock(self):
        root = os.stat_result((stat.S_IFDIR | 0o700, 1, 1, 1, 0, 0, 0, 0, 0, 0))
        lock = os.stat_result((stat.S_IFREG | 0o600, 2, 1, 1, 0, 0, 0, 0, 0, 0))
        device = os.stat_result((stat.S_IFCHR | 0o600, 3, 1, 1, 0, 0, 0, 0, 0, 0),
                                {'st_rdev': os.makedev(10, 247)})
        with patch.object(Path, 'mkdir'), patch.object(Path, 'read_text', return_value='10:247'), \
                patch.object(Path, 'lstat', side_effect=[root,lock,lock,device]), \
                patch.object(c.os, 'open', side_effect=[20,21,22]), \
                patch.object(c.os, 'close') as close, \
                patch.object(c.os, 'fstat', side_effect=[lock,lock,lock,lock,device]), \
                patch.object(c.fcntl, 'flock'), patch.object(c.fcntl, 'ioctl') as ioctl, \
                patch.object(c, 'checkpoint'), patch.object(c, 'platform'), \
                patch.object(c, 'empty_bus', return_value=True) as idle:
            with self.assertRaisesRegex(c.Failure, 'cancelled'):
                with c.sensor(1):
                    raise c.Failure('cancelled')
            ioctl.assert_called_once_with(22, c.DG_CANCEL)
            self.assertEqual(close.call_args_list, [call(22), call(21), call(20)])
            idle.assert_called_once()

    def test_lock_contention(self):
        lock = os.stat_result((stat.S_IFREG | 0o600, 2, 1, 1, 0, 0, 0, 0, 0, 0))
        with patch.object(c.os, 'open', return_value=19), patch.object(c.os, 'close') as close, \
                patch.object(c.os, 'fstat', return_value=lock), \
                patch.object(c.fcntl, 'flock', side_effect=BlockingIOError(errno.EAGAIN, 'busy')), \
                self.assertRaises(BlockingIOError):
            with c.locked(c.CAMERA_LOCK):
                self.fail('unexpected lock')
        close.assert_called_once_with(19)

    def test_driver_guard(self):
        def verify(note, state):
            dt = b'xiaomi,daisy\0qcom,msm8953\0'
            pins = struct.pack('>4I', 0, 4, 135, 4)
            with patch.object(Path, 'read_bytes', side_effect=[dt, pins, note]), \
                    patch.object(Path, 'read_text', return_value='live'), \
                    patch.object(c, 'empty_bus', return_value=True), \
                    patch.object(c.subprocess, 'run') as command:
                command.return_value.returncode = 0
                command.return_value.stdout = state
                c.platform()
        header = struct.pack('<III4s', 4, 20, 3, b'GNU\0')
        for pin in ('e7a35ed34b58020e390dd463689473d2053fbfba',
                    '141b9dac6ff6d8e01a3dfecd75bd1ed069704128'):
            note = header + bytes.fromhex(pin)
            verify(note, b'inactive\n')
            for state in (b'activating', b'deactivating', b'active', b'failed', b''):
                with self.assertRaisesRegex(c.Failure, 'busy'):
                    verify(note, state)
            for bad in (note[:-1], header + bytes(20), b'junk' + note):
                with self.assertRaisesRegex(c.Failure, 'sensor'):
                    verify(bad, b'inactive')

    def test_one_shot_interface(self):
        # No global process limits or real descriptors change during this test.
        native = ctypes.CDLL(str(HERE/'stability.so')).daisy_step
        native.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
        native.restype = ctypes.c_int
        image = c.normalize(EMPTY, WAVE)[1]
        for mode, release, fail in (([], 2, False), (['--lock'], 0, False),
                                    (['--lock'], 0, True)):
            sent, events = bytearray(), []
            source = iter([EMPTY]*4 + [WAVE]*3 + [EMPTY]*release)

            @contextmanager
            def fixture(deadline):
                yield 25
                events.append('closed')
                if fail:
                    raise c.Failure('sensor')

            def transmit(fd, data):
                if fd == 1:
                    self.assertEqual(events[-1], 'closed')
                    sent.extend(data[:512])
                    return min(512, len(data))
                self.assertEqual(fd, 2)
                events.append(data.decode('ascii').strip())
                return len(data)

            with ExitStack() as stack:
                def stub(target, name, **options):
                    return stack.enter_context(patch.object(target, name, **options))
                stack.enter_context(patch.object(c.sys, 'argv', ['capture.py'] + mode))
                stack.enter_context(patch.dict(c.os.environ, {}))
                stub(c.os, 'getresuid', return_value=(0, 0, 0))
                stub(c.os, 'readlink', side_effect=['pipe:[301]', 'pipe:[302]'])
                stub(c.os, 'umask')
                stub(c.os, 'write', side_effect=transmit)
                stub(c.os, 'set_blocking')
                stub(c.resource, 'setrlimit')
                stub(c.signal, 'signal')
                stub(c.ctypes, 'CDLL').return_value.prctl.return_value = 0
                stub(c.select, 'select', return_value=([], [1], []))
                stub(c, 'now', side_effect=(i*.081 for i in range(64)))
                stub(c, 'pause')
                stub(c, 'checkpoint')
                stub(c, 'load_step', return_value=native)
                stub(c, 'sensor', side_effect=fixture)
                stub(c, 'frames', return_value=source)
                self.assertEqual(c.main(), int(fail))
            self.assertEqual(sent, b'' if fail else image)
            self.assertEqual(events, ['free','place','hold','lift','closed'] +
                             (['sensor'] if fail else []))
            self.assertIsNone(next(source, None))


if __name__ == '__main__':
    unittest.main()
