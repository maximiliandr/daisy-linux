# SPDX-License-Identifier: GPL-2.0-or-later
"""Bounded one-way pixel transport between the r8 supervisor and the UI.

Root owns the device & writable mapping. A child inherits only an anonymous,
sealed read-only map and a connected local socket. Messages are fixed tokens;
no file name, register, DMA address, program or dimension comes from a client.
"""
from contextlib import ExitStack
import fcntl
import mmap
import os
import select
import socket
import struct
import time

SLOTS = 4
META = struct.Struct('<IIQ')
# client -> parent one byte: R resume, P pause, 0-3 consumed frame.
# parent -> client 16 bytes: slot, sequence, monotonic ns. PAUSED is a fence.
PAUSED = 0xffffffff


class Bridge:
    def __init__(self, length, session_factory):
        self.length, self.factory = length, session_factory
        self.channel = self.reader = self.ro = self.mem = None
        self.slots = []
        self.stream = self.stack = None
        self.outstanding = set()
        self.sent = self.skipped = 0
        self.eof = False
        self.scratch = bytearray(length)

    def __enter__(self):
        try:
            self.channel, self.reader = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
            self.channel.setblocking(False)
            fd = os.memfd_create('camera-vfe', os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
            try:
                length = self.length*SLOTS
                os.ftruncate(fd, length)
                self.mem = mmap.mmap(fd, length, access=mmap.ACCESS_WRITE)
                seals = (fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SEAL |
                         getattr(fcntl, 'F_SEAL_FUTURE_WRITE', 0x10))
                fcntl.fcntl(fd, fcntl.F_ADD_SEALS, seals)
                self.ro = os.open('/proc/self/fd/%d' % fd, os.O_RDONLY | os.O_CLOEXEC)
            finally:
                os.close(fd)
            self.slots = [memoryview(self.mem)[k*self.length:(k+1)*self.length]
                          for k in range(SLOTS)]
            return self
        except BaseException:
            self.__exit__(None, None, None)
            raise

    def arguments(self, user):
        pair = self.reader.fileno(), self.ro
        env = dict(user['env'], DAISY_ISP_SOCKET=str(pair[0]), DAISY_ISP_MEMORY=str(pair[1]))
        return dict(user, pass_fds=pair, env=env)

    def child_started(self):
        self.reader.close()
        self.reader = None
        os.close(self.ro)
        self.ro = None

    def pause(self):
        stack, self.stack, self.stream = self.stack, None, None
        if stack is not None:
            stack.close()
        self.outstanding.clear()

    def notify(self, slot, n=0, stamp=0):
        try:
            if self.channel.send(META.pack(slot, n, stamp)) != META.size:
                raise RuntimeError('incomplete ISP token')
        except (BrokenPipeError, ConnectionResetError):
            self.eof = True
            self.pause()

    def command(self, msg):
        if not msg:
            self.eof = True
            self.pause()
        elif msg == b'R' and self.stream is None:
            self.stack = ExitStack()
            self.stream = self.stack.enter_context(self.factory())
        elif msg == b'P' and self.stream is not None:
            self.pause()
            self.notify(PAUSED)
        elif len(msg) == 1 and msg[0] in self.outstanding:
            self.outstanding.remove(msg[0])
        else:
            raise RuntimeError('invalid ISP control')

    def tick(self):
        if self.eof:
            time.sleep(.035)
            return
        if self.stream is None and not select.select([self.channel], [], [], .08)[0]:
            return
        for _ in range(SLOTS+1):
            try:
                msg = self.channel.recv(2)
            except BlockingIOError:
                break
            except ConnectionResetError:
                msg = b''
            self.command(msg)
            if self.eof:
                return
        if self.stream is None:
            return
        k = next((i for i in range(SLOTS) if i not in self.outstanding), None)
        buf = self.scratch if k is None else self.slots[k]
        n = self.stream.readinto(buf)
        stamp = time.monotonic_ns()
        if k is None:
            self.skipped += 1
        else:
            self.outstanding.add(k)
            self.notify(k, n, stamp)
            self.sent += 1

    def __exit__(self, kind, value, tb):
        try:
            self.pause()
        finally:
            for slot in self.slots:
                slot.release()
            if self.mem is not None:
                self.mem.close()
            for s in (self.channel, self.reader):
                if s is not None:
                    s.close()
            if self.ro is not None:
                os.close(self.ro)
