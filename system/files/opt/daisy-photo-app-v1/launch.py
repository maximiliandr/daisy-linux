# SPDX-License-Identifier: GPL-2.0-or-later
# Daisy, 2026-12-13. Service frontend with the Phoc panel fix.
"""Real, dismissible user window for the fixed Daisy camera service."""
import gettext
catalog = gettext.translation("daisy", localedir="/usr/share/locale", fallback=True)
_tr = catalog.gettext

import time
started = time.monotonic()
import fcntl, json, os, re, signal, subprocess, sys, tempfile
from pathlib import Path

UNIT = 'daisy-photo-app.service'
STATUS = Path('/run/daisy-photo-app-status.json')
RUNTIME = Path('/run/user/10000')
TITLE = _tr('Daisy Camera')
BUSY = _tr('The camera is already open. Return to its window.')
FINISHING = _tr('The camera is closing. Try again in a few seconds.')
STAGES = {'session':_tr('Preparing the display'), 'check':_tr('Checking camera'),
          'sensor':_tr('Setting up the sensor'), 'connect':_tr('Connecting to camera')}
QUIET = dict(stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def read_json(path):
    try:
        with path.open('rb') as f:
            data = json.loads(f.read(16384))
            return data if isinstance(data, dict) else {}
    except (ValueError, OSError):
        return {}

def current():
    p = read_json(STATUS)
    if not re.fullmatch('/run/daisy-photo-app/[a-f0-9]{32}/ui', str(p.get('ui',''))):
        return {}
    return p

def send_cancel(ui):
    # Publish a complete command atomically; never overwrite another request.
    try:
        with tempfile.NamedTemporaryFile(dir=ui, delete=False) as tmp:
            tmp.write(b'quit\n')
        try:
            os.link(tmp.name, ui/'command')
        finally:
            os.unlink(tmp.name)
        return True
    except OSError:
        return False

class Session:
    def __init__(self, previous, process):
        self.previous = previous
        self.process = process
        self.target = None
        self.cancel = False

        self.label = None
        self.pending = None
        self.last_check = 0
        self.requested = started

    def await_previous(self):
        # A tap just after closing the camera should not get lost while the
        # previous service is still putting its drivers back.
        if self.cancel:
            return 'finished'
        if time.monotonic() - started > 20:
            return 'error'
        self.label = _tr('Closing the previous session')
        p = current()
        if p.get('ui') != self.previous:
            return 'finished'
        if p.get('status') == 'ERROR':
            return 'error'
        if p.get('status') != 'CLOSED':
            return 'wait'
        if self.pending is None:
            if time.monotonic() - self.last_check > .2:
                self.last_check = time.monotonic()
                self.pending = subprocess.Popen(
                    ['systemctl', 'show', '-p', 'ActiveState', '--value', UNIT],
                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        elif self.pending.poll() is not None:
            if self.pending.returncode == 0 and self.pending.stdout.read().strip() == b'inactive':
                self.requested = time.monotonic()
                self.process = subprocess.Popen(['systemctl','start',UNIT], **QUIET)
                self.label = _tr('Preparing to capture')
            self.pending = None
        return 'wait'

    def poll(self):
        if self.process is None:
            return self.await_previous()
        elapsed = time.monotonic() - self.requested
        code = self.process.poll()
        if code not in (None,0):
            return 'error'
        p = current()
        ui_path = p.get('ui')
        if not ui_path or ui_path == self.previous:
            return 'error' if elapsed > 20 else 'wait'
        if self.target and ui_path != self.target:
            return 'finished'
        self.target = ui_path
        phase = p.get('status')
        if phase in ('ERROR','CLOSED','CLOSING','WAITING_FOR_CHILD'):
            return 'finished' if self.cancel or phase=='CLOSED' else 'error'
        ui = Path(ui_path)
        if self.cancel:
            if send_cancel(ui):
                return 'finished'
            return 'error' if elapsed > 45 else 'wait'
        if phase=='RUNNING':
            state = read_json(ui/'state.json')
            if state.get('running'):
                return 'finished'
            if state.get('error'):
                return 'error'
            self.label = _tr('Preparing the preview')
        else:
            self.label = STAGES.get(p.get('stage'),_tr('Preparing to capture'))
        return 'error' if elapsed > 45 else 'wait'

def notify(message):
    try:
        subprocess.Popen(['notify-send','-i','daisy-camera',TITLE,message], **QUIET)
    except OSError:
        pass

def present(session):
    import gi
    gi.require_version('Gtk','3.0')
    gi.require_version('Gdk','3.0')
    from gi.repository import GLib, Gtk, Gdk
    GLib.set_prgname('org.daisy.Camera')
    GLib.set_application_name(TITLE)
    win = Gtk.Window(title=TITLE)
    win.set_icon_name('daisy-camera')
    win.set_decorated(False)
    win.set_default_size(300,320)
    win.maximize()
    style = Gtk.CssProvider()
    style.load_from_data(b'''
    window { background: #0c2028; color: #edf7f4; }
    #title { font-size: 23px; font-weight: bold; color: #edf7f4; }
    #stage { font-size: 15px; color: #b2d8d1; }
    spinner { color: #72dfc1; }
    button { background: #70d7ba; color: #0c242a; border: 0;
             border-radius: 26px; font-weight: bold; font-size: 16px;
             min-height: 50px; padding: 1px 28px; box-shadow: none; }
    button:active { background: #4ab899; }
    button label { color: #0c242a; text-shadow: none; }''')
    Gtk.StyleContext.add_provider_for_screen(win.get_screen(),style,600)
    vertical = Gtk.Orientation.VERTICAL
    box = Gtk.Box(orientation=vertical, spacing=0)
    box.set_margin_top(50)
    box.set_margin_bottom(26)
    box.set_margin_start(44)
    box.set_margin_end(44)
    win.add(box)
    center = Gtk.Box(orientation=vertical, spacing=9, valign=Gtk.Align.CENTER)
    box.pack_start(center,True,True,0)
    icon = Gtk.Image.new_from_icon_name('daisy-camera',Gtk.IconSize.DIALOG)
    icon.set_pixel_size(92)
    icon.set_margin_bottom(9)
    center.add(icon)
    title = Gtk.Label(label=_tr('Starting camera'))
    title.set_name('title')
    center.add(title)
    line = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL,spacing=9,halign=Gtk.Align.CENTER)
    spin = Gtk.Spinner()
    spin.set_size_request(18,18)
    line.add(spin)
    stage = Gtk.Label(label=_tr('Preparing to capture'))
    stage.set_name('stage')
    line.add(stage)
    center.add(line)
    button = Gtk.Button(label=_tr('Cancel'))
    button.set_halign(Gtk.Align.CENTER)
    button.set_size_request(190,-1)
    box.pack_end(button,False,False,0)
    def hide():
        win.hide()

    def cancel(*args):
        session.cancel = True
        hide()
        return True
    def tick():
        status = session.poll()
        if status != 'wait':
            hide()
            if status=='error' and not session.cancel:
                if current().get('error') == 'restore':
                    notify(_tr('The camera failed to close. Check the drivers.'))
                elif current().get('error') == 'busy':
                    notify(_tr('The camera is busy. Close the app using it.'))
                else:
                    notify(_tr('Could not start the camera. Try again.'))
            Gtk.main_quit()
            return False
        if session.label and session.label != stage.get_text():
            stage.set_text(session.label)
        return True
    button.connect('clicked',cancel)
    win.connect('delete-event',cancel)
    win.connect('key-press-event',lambda w,e:cancel() if e.keyval==Gdk.KEY_Escape else False)
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT,signal.SIGTERM,cancel)
    GLib.timeout_add(75,tick)
    win.show_all()
    spin.start()
    Gtk.main()
    win.destroy()

def main():
    if os.getuid()!=10000 or os.geteuid()!=10000:
        return 1
    os.umask(0o077)
    with (RUNTIME/'daisy-camera-launch.lock').open('a') as lock:
        try:
            fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        except BlockingIOError:
            return 0
        check = subprocess.run(['systemctl','is-active',UNIT],capture_output=True,timeout=4)
        prior = current()
        state = check.stdout.strip()
        winding_down = state in (b'active',b'deactivating') and prior.get('status') in ('CLOSING','CLOSED')
        if not winding_down and state not in (b'inactive',b'failed'):
            notify(FINISHING if state==b'deactivating' else BUSY)
            return 0
        # The unprivileged camera child reads this under the same seat account.
        lock.seek(0)
        lock.truncate()
        lock.write('ru' if catalog.info().get('language') == 'ru' else 'en')
        lock.flush()
        # The same narrow local-session action as before. GUI loads in parallel.
        process = None if winding_down else subprocess.Popen(['systemctl','start',UNIT], **QUIET)
        session = Session(prior.get('ui'),process)
        try:
            present(session)
        except Exception:
            notify(_tr('The camera is starting. The startup window is unavailable.'))
            raise
    return 0

if __name__=='__main__':
    sys.exit(main())
