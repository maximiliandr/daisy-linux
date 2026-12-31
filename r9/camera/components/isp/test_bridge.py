# SPDX-License-Identifier: GPL-2.0-or-later
"""Host test. No camera or special privileges required."""
import contextlib
import importlib.util
from pathlib import Path
import mmap
import os
import socket
import unittest
spec = importlib.util.spec_from_file_location("bridge", Path(__file__).with_name("isp_bridge.py"))
b = importlib.util.module_from_spec(spec)
spec.loader.exec_module(b)


class Fake:
    def __init__(self):
        self.open = self.count = self.closed = 0

    @contextlib.contextmanager
    def session(self):
        self.open += 1
        self.count = 0
        try:
            yield self
        finally:
            self.closed += 1

    def readinto(self, buf):
        self.count += 1
        buf[:8] = self.count.to_bytes(8, 'little')
        return self.count


class Transport(unittest.TestCase):
    def setUp(self):
        self.fake = Fake()
        self.stack = contextlib.ExitStack()
        self.addCleanup(self.stack.close)
        self.length = 1280*960*3//2+64
        self.t = self.stack.enter_context(b.Bridge(self.length, self.fake.session))
        opts = self.t.arguments({'env': {}})
        fd, ro = opts['pass_fds']
        self.r = self.stack.enter_context(socket.socket(fileno=os.dup(fd)))
        self.r.settimeout(.2)
        self.size = self.length*b.SLOTS
        self.mem = self.stack.enter_context(mmap.mmap(ro, self.size, access=mmap.ACCESS_READ))
        self.ro = os.dup(ro)
        self.stack.callback(os.close, self.ro)
        self.t.child_started()

    def receive(self):
        k,n,clock = b.META.unpack(self.r.recv(17))
        if k != b.PAUSED:
            self.assertTrue(k < b.SLOTS and n > 0 and clock > 0)
            self.assertEqual(n, self.value(k))
        return k,n

    def value(self,k):
        return int.from_bytes(self.mem[k*self.length:k*self.length+8],'little')

    def test_backpressure(self):
        self.r.send(b'R')
        for _ in range(15):
            self.t.tick()
        self.assertEqual(self.t.skipped,11)
        seen = [self.receive() for _ in range(4)]
        self.assertEqual(seen,[(i,i+1) for i in range(4)])
        for idx in range(2048):
            k,n = seen[idx%4]
            self.r.send(bytes([k]))
            self.t.tick()
            new = self.receive()
            self.assertEqual(new,(k,idx+16))
            seen[idx%4]=new
            for slot,n in seen:
                self.assertEqual(self.value(slot),n)

    def test_seals(self):
        with self.assertRaises(OSError):
            os.write(self.ro,b'!')
        rw = os.open('/proc/self/fd/%d'%self.ro, os.O_RDWR)
        try:
            for operation in (lambda: os.write(rw,b'!'),
                              lambda: os.ftruncate(rw, 0), lambda: os.ftruncate(rw,self.size+1),
                              lambda: mmap.mmap(rw,self.size,access=mmap.ACCESS_WRITE)):
                with self.assertRaises(OSError):
                    operation()
        finally:
            os.close(rw)

    def test_pause_resume(self):
        for i in range(10):
            self.r.send(b'R')
            for _ in range(3):
                self.t.tick()
                self.receive()
            self.r.send(b'P')
            self.t.tick()
            self.assertEqual(self.receive(),(b.PAUSED,0))
            self.assertEqual(self.fake.open,self.fake.closed)
        self.assertEqual(self.fake.open,10)

    def test_eof(self):
        self.r.send(b'R')
        self.t.tick()
        self.r.close()
        self.t.tick()
        self.assertTrue(self.t.eof)
        self.assertEqual(self.fake.closed,1)

    def test_invalid_messages(self):
        for msg in (b'R'*2,b'/',b'\0',b'P',b'\xff',b'foobar'):
            self.r.send(msg)
            with self.assertRaises(RuntimeError):
                self.t.tick()

if __name__ == '__main__':
    unittest.main()
