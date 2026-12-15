# SPDX-License-Identifier: GPL-2.0-or-later
"""Daisy Scope GTK3 page. The sensor is owned by a separately authorised reader."""
import gettext
_tr = gettext.translation("daisy", localedir="/usr/share/locale", fallback=True).gettext

from itertools import accumulate
import math
import socket
import struct
import subprocess
import time

import gi
gi.require_version('Gtk', '3.0')
gi.require_version('GdkPixbuf', '2.0')
from gi.repository import GdkPixbuf, GLib, Gtk, Pango

W, H = 80, 64
SAMPLES = struct.Struct('<5120H')
ERROR = {
    b'limit': _tr('Three minutes have passed. You can start again.'),
    b'device': _tr('Sensor error. Close the scanner and try again.'),
    b'busy': _tr('Camera or scanner is busy.'),
    b'timeout': _tr('Sensor did not respond.'),
    b'locked': _tr('Screen locked. Preview stopped.'),
    b'stop': _tr('Preview stopped.'),
}
LOOKS = {
    'standard': (_tr('Normal'),_tr('For the first preview')),
    'auto': (_tr('Auto'),_tr('Expands low contrast')),
    'shadow': (_tr('Shadows'),_tr('Brightens dark areas')),
    'soft': (_tr('Soft'),_tr('Compresses bright midtones')),
    'relief': (_tr('Relief'),_tr('Highlights ridges and edges')),
    'fixed': (_tr('Fixed'),_tr('Fixed brightness')),
}


# Adapted from the Daisy Scope viewer. No raw device interface or templates.
MODES = ('standard','auto','shadow','soft','relief','fixed')
TONE = {
    'shadow': bytes(round(255*math.sqrt(i/255)) for i in range(256)),
    'soft': bytes(round(255*math.log1p(6*i/255)/math.log(7)) for i in range(256)),
}


def relief(values, span, gain):
    """Signed detail relative to a clipped 9×9 window, including all four edges."""
    stride = W+1
    table = [0]*stride
    for pos in range(0,len(values),W):
        prefix = accumulate(values[pos:pos+W], initial=0)
        table.extend(a+b for a,b in zip(prefix,table[-stride:]))
    result = bytearray(W*H)
    factor = (128 << 8)*gain//max(56,span//2)
    bounds = [(max(0,x-4),min(W,x+5)) for x in range(W)]
    for y in range(H):
        top, bottom = max(0,y-4), min(H,y+5)
        sums = [table[bottom*stride+x]-table[top*stride+x] for x in range(stride)]
        for x,(l,r) in enumerate(bounds):
            area = (bottom-top)*(r-l)
            avg = (sums[r]-sums[l]+area//2)//area
            i = y*W+x
            v = 128+(((values[i]-avg)*factor) >> 8)
            result[i] = 0 if v < 0 else 255 if v > 255 else v
    return bytes(result)


class Levels:
    """One frame, empty-sensor calibration and an optional smoothed view."""
    def reset(self):
        self.dark = None
        self.cur = None
        self.samples = []
        self.span = 0
        self.mean = 0
        self.average = None

    def __init__(self):
        self.reset()

    def feed(self, pixels):
        if self.dark is None:
            self.samples.append(pixels)
            if len(self.samples) < 4:
                return False
            # Ignore the first frame after opening. Median of the next three.
            self.dark = [a+b+c-min(a,b,c)-max(a,b,c)
                         for a,b,c in zip(*self.samples[1:])]
            self.samples.clear()
        self.cur = pixels
        if self.average is None:
            self.average = pixels
        else:
            self.average = [(a+b+1)//2 for a,b in zip(self.average,pixels)]
        return True

    def render(self, raw, gain, mode='standard', smooth=False):
        if self.cur is None:
            return None
        if mode not in MODES or gain not in (1,2,4):
            raise ValueError('settings')
        current = self.average if smooth else self.cur
        values = current if raw else [a-b for a,b in zip(self.dark, current)]
        # Keep the outer pixels visible. Exclude the border from auto levels only.
        centre = []
        for i in range(W, (H-1)*W, W):
            centre.extend(values[i+1:i+W-1])
        centre.sort()
        low, high = centre[96], centre[-97]
        self.span = high-low
        self.mean = round(sum(centre) / len(centre))
        if mode == 'relief':
            return relief(values, self.span, gain)
        if mode == 'fixed':
            if raw:
                return bytes(min(255, v*gain >> 4) for v in values)
            return bytes(max(0,min(255,128+(v*gain >> 1))) for v in values)
        if mode != 'standard':
            width = max(48, self.span)
            low = (low+high-width)//2
        elif raw:
            width = max(160, self.span)
            low = (low+high-width)//2
        else:
            low = min(-30, low)
            width = max(320, high-low)
        scale = (255 << 8) * gain // width
        linear = bytes(0 if v <= low else min(255, ((v-low)*scale) >> 8)
                       for v in values)
        return linear.translate(TONE[mode]) if mode in TONE else linear


class _Request:
    """Only asks for the existing viewer. It cannot issue a scan command."""
    def __init__(self, callback):
        self.callback = callback
        self.process = None
        try:
            self.process = subprocess.Popen(
                ['/usr/bin/pkexec', '--disable-internal-agent',
                 '/usr/local/lib/daisy-scope/start-scope'],
                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                close_fds=True)
        except OSError:
            pass
        GLib.timeout_add(125, self.poll)

    def poll(self):
        rc = self.process.poll() if self.process is not None else -1
        if rc is None:
            return True
        cb, self.callback = self.callback, None
        self.process = None
        if cb:
            text = {0: _tr('Scanner ready. Press Start.'),
                    126: _tr('Start canceled.'),
                    127: _tr('System confirmation required.')}
            cb(rc == 0, text.get(rc, _tr('Could not open the scanner. Check installation and close the camera.')))
        return False

    def cancel(self):
        # Authentication might already have finished. The existing viewer is
        # idle until its own Start button is pressed. Never kill a system unit.
        self.callback = None
        if self.process and self.process.poll() is None:
            try:
                self.process.terminate()
            except OSError:
                pass

    close = cancel


def launch_existing(callback):
    """Call only from an explicit tap. callback(ok, message) runs on the GTK loop."""
    return _Request(callback)


class ScannerPage(Gtk.ScrolledWindow):
    """Owns an inherited SOCK_SEQPACKET. Call leave() on navigation, close() on exit."""
    def __init__(self, window, sock):
        super().__init__()
        self.window, self.sock = window, sock
        if (sock.family != socket.AF_UNIX or
                sock.getsockopt(socket.SOL_SOCKET, socket.SO_TYPE) != socket.SOCK_SEQPACKET):
            sock.close()
            raise ValueError('Expected a private scope socket')
        sock.set_inheritable(False)
        sock.setblocking(False)
        self.levels = Levels()
        self.mode = 'idle'
        self.pending = self.raw = self.smooth = False
        self.gain = 1
        self.index = MODES.index('auto')
        self.inhibit = 0
        self.app = window.get_application()
        self.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        body = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        body.set_border_width(10)
        self.add(body)

        def put(parent, child, expand=False):
            parent.pack_start(child, expand, expand, 0)
            return child

        def row():
            return put(body, Gtk.Box(spacing=6, homogeneous=True))

        def label(parent, text=''):
            item = Gtk.Label(label=text)
            item.set_line_wrap(True)
            item.set_line_wrap_mode(Pango.WrapMode.WORD_CHAR)
            item.set_max_width_chars(28)
            return put(parent, item)

        def button(parent, title, action):
            item = Gtk.Button(label=title)
            item.set_size_request(-1, 44)
            item.connect('clicked', lambda *_: action())
            return put(parent, item, True)

        label(body, _tr('Goodix · 80 × 64 · preview only'))
        self.image = put(body, Gtk.Image())
        self.image.set_size_request(200, 160)
        self.meter = label(body)
        self.hint = label(body)
        actions = row()
        self.start = button(actions, _tr('Start'), self.toggle)
        self.still = button(actions, _tr('Freeze frame'), self.freeze)
        modes = put(body, Gtk.Box(spacing=6))
        button(modes, '‹', lambda: self.cycle(-1))
        self.caption = label(modes)
        button(modes, '›', lambda: self.cycle(1))
        controls = row()
        self.source = button(controls, _tr('Contact'), self.flip)
        self.zoom = button(controls, '×1', self.amplify)
        options = row()
        self.zero = button(options, _tr('New background'), self.background)
        self.filter = button(options, _tr('Smooth'), self.smoothing)
        self.connect('unmap', lambda *_: self.leave())
        self.connect('destroy', lambda *_: self.close())
        self.focus_id = window.connect('notify::is-active', self.focus)
        self.watch = GLib.io_add_watch(sock.fileno(), GLib.IO_IN | GLib.IO_HUP | GLib.IO_ERR,
                                        self.receive)
        self.leave()
        self.send(b'UI')

    def active(self):
        return bool(self.sock and self.get_mapped() and self.window.is_active())

    def focus(self, *_):
        if not self.active():
            self.leave()

    def update(self):
        live, held = self.mode == 'live', self.mode == 'held'
        self.start.set_label(_tr('Stop') if live else _tr('Next') if held else _tr('Start'))
        self.start.set_sensitive(bool(self.sock and not self.pending))
        self.zero.set_sensitive(live and self.levels.cur is not None)
        self.still.set_label(_tr('Clear') if held else _tr('Freeze frame'))
        self.still.set_sensitive(held or (live and self.levels.cur is not None))
        self.caption.set_text(LOOKS[MODES[self.index]][0])

    def cycle(self, delta):
        self.index = (self.index + delta) % len(MODES)
        self.update()
        if self.levels.cur is not None:
            self.hint.set_text(LOOKS[MODES[self.index]][1])
        self.paint()

    def flip(self):
        self.raw = not self.raw
        self.source.set_label(_tr('Signal') if self.raw else _tr('Contact'))
        self.paint()

    def amplify(self):
        self.gain = {1: 2, 2: 4, 4: 1}[self.gain]
        self.zoom.set_label(f'×{self.gain}')
        self.paint()

    def smoothing(self):
        self.smooth = not self.smooth
        self.filter.set_label(_tr('Smoothed') if self.smooth else _tr('Smooth'))
        self.paint()

    def background(self):
        self.levels.reset()
        self.image.clear()
        self.meter.set_text('—')
        self.hint.set_text(_tr('Calibrating. Keep the sensor clear.'))
        self.update()

    def toggle(self):
        if self.pending or not self.active():
            return
        if self.mode == 'live':
            self.leave()
            return
        resume = self.mode == 'held'
        self.mode = 'live'
        self.frames, self.last, self.rate = 0, time.monotonic(), 0.
        if not resume:
            self.background()
        else:
            self.hint.set_text(_tr('Preview resumed.'))
        if self.app:
            self.inhibit = self.app.inhibit(self.window, Gtk.ApplicationInhibitFlags.IDLE,
                                            _tr('Goodix live preview'))
        self.update()
        self.send(b'S')

    def freeze(self):
        if self.mode == 'held':
            self.leave()
        elif self.mode == 'live' and self.levels.cur is not None and self.active():
            self.pending = True
            if self.send(b'X'):
                self.stop(True)

    def stop(self, held=False):
        if self.inhibit:
            self.app.uninhibit(self.inhibit)
            self.inhibit = 0
        self.mode = 'held' if held else 'idle'
        if not held:
            self.levels.reset()
            self.image.clear()
            self.meter.set_text('—')
            self.hint.set_text(_tr('Clear the sensor and press Start.'))
        else:
            self.hint.set_text(_tr('Frozen frame held in memory only.'))
        self.update()

    def leave(self):
        if not self.sock:
            return
        if self.mode == 'live':
            self.pending = True
            if not self.send(b'X'):
                return
        self.stop()

    def close(self):
        if not self.sock:
            return
        self.window.disconnect(self.focus_id)
        GLib.source_remove(self.watch)
        self.sock.close()
        self.sock = None
        self.pending = False
        self.stop()
        self.hint.set_text(_tr('Scanner connection closed.'))

    def send(self, data):
        try:
            if self.sock and self.sock.send(data) == len(data):
                return True
        except OSError:
            pass
        self.close()
        return False

    def receive(self, _, condition):
        if not self.sock:
            return False
        if condition & (GLib.IO_HUP | GLib.IO_ERR):
            self.close()
            return False
        try:
            msg = self.sock.recv(SAMPLES.size + 2)
        except BlockingIOError:
            return True
        except OSError:
            msg = b''
        if msg in ERROR:
            self.pending = False
            if self.mode == 'held' and msg == b'stop' and self.active():
                self.update()
            else:
                self.stop()
                self.hint.set_text(ERROR[msg])
            return True
        if len(msg) != SAMPLES.size + 1 or msg[:1] != b'F':
            self.close()
            return False
        if self.mode != 'live':
            return True
        if not self.active():
            self.leave()
            return bool(self.sock)
        frame = SAMPLES.unpack_from(msg, 1)
        if max(frame) > 4095:
            self.close()
            return False
        if not self.send(b'N'):
            return False
        first = self.levels.cur is None
        if self.levels.feed(frame):
            if first:
                self.hint.set_text(_tr('Touch with a finger or object.'))
                self.update()
            self.frames += 1
            now = time.monotonic()
            if now - self.last >= .85:
                self.rate = self.frames / (now - self.last)
                self.frames, self.last = 0, now
            self.paint()
        return True

    def paint(self):
        grey = self.levels.render(self.raw, self.gain, MODES[self.index], self.smooth)
        if grey is None:
            return
        rgb = bytearray(len(grey)*3)
        rgb[::3] = rgb[1::3] = rgb[2::3] = grey
        src = GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(bytes(rgb)), GdkPixbuf.Colorspace.RGB,
                                              False, 8, W, H, 3*W)
        width = min(max(self.get_allocated_width() - 32, W), 4*W)
        self.image.set_from_pixbuf(src.scale_simple(width, width*H//W, GdkPixbuf.InterpType.NEAREST))
        self.meter.set_text(_tr('Mean {value1:+d} · Δ {value2} · {value3:.1f} fps').format(value1=self.levels.mean, value2=self.levels.span, value3=self.rate))
