#!/usr/bin/python3 -I
"""Single Daisy window for enrollment, fingerprint settings and the sensor viewer."""
import gettext
_tr = gettext.translation("daisy", localedir="/usr/share/locale", fallback=True).gettext

import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import threading
import time

import gi
gi.require_version('Gtk','3.0')
gi.require_version('Gdk','3.0')
from gi.repository import Gdk, Gio, GLib, Gtk

HERE = Path(__file__).resolve().parent
sys.path.insert(0,str(HERE))
from profile import FINGERS, POSES, label
from scanner import ScannerPage

CHANNEL = '/run/daisy-map-plus.sock'
HINT = {'center':_tr('Place the center of your fingertip flat on the sensor.'), 'left':_tr('Roll your fingertip slightly left.'),
        'right':_tr('Roll your fingertip slightly right.'), 'tip':_tr('Touch a little closer to the fingertip.'),
        'base':_tr('Touch a little closer to the base.')}
POSITION = dict(center=_tr('Center'), left=_tr('Left edge'), right=_tr('Right edge'), tip=_tr('Closer to fingertip'), base=_tr('Closer to base'))
ERROR = dict(busy=_tr('Sensor busy. Close the camera or scanner.'), denied=_tr('System confirmation canceled.'),
             locked=_tr('Unlock the phone and open the app.'), partial=_tr('Your finger did not cover the sensor. Try again.'),
             blur=_tr('Ridges are unclear. Hold your finger still.'), duplicate=_tr('This sample is already saved. Lift your finger and try again.'),
             unstable=_tr('Contact was interrupted. Try again in the same position.'), timeout=_tr('The touch timed out. Try again.'),
             sensor=_tr('Could not read fingerprint.'), active=_tr('Switch profiles or turn off unlock first.'),
             incomplete=_tr('Unlock requires 30 samples.'), stale=_tr('The record changed. Reopen it.'),
             unavailable=_tr('Service unavailable. Reopen the app.'), service=_tr('The unlock service did not confirm the change.'))
ERROR.update(desktop=_tr('Could not verify the desktop session. Close and reopen Fingerprint.'),
             activation=_tr('Finger matched. All 30 scans are saved. Unlock could not be enabled. Tap Check again.'))
ERROR.update(name=_tr('Enter a name of up to 40 characters.'),full=_tr('All ten slots are in use.'),
             miss=_tr('Fingerprint not recognized. Try again in your usual position.'),
             quality=_tr('The scan was unclear. Try again.'))
CUE = dict(auth=_tr('Confirm in the system dialog.'), place=_tr('Touch the sensor'), hold=_tr('Hold your finger still'),
           lift=_tr('Lift your finger'), saving=_tr('Saving…'), wait=_tr('Leave the sensor clear'))


def styled(widget, name):
    widget.get_style_context().add_class(name)
    return widget


class Panel(Gtk.Application):
    def __init__(self):
        super().__init__(application_id='org.daisytools.Fingerprint', flags=Gio.ApplicationFlags.FLAGS_NONE)
        self.window = self.conn = self.viewer = None
        self.profiles = {}
        self.names = {}
        self.enabled = set()
        self.pending = set()
        self.back_to = None
        self.slot = 2
        self.count = 0
        self.generation = 0
        self.sound = True
        self.busy = False
        self.enrolling = False
        self.show_saved = '--manage' in sys.argv
        self.show_checks = '--checks' in sys.argv
        self.probe_finger = 0

    def do_activate(self):
        if self.window:
            self.window.present()
            return
        css = Gtk.CssProvider()
        css.load_from_path(str(HERE/'style.css'))
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(),css,Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
        Gtk.Settings.get_default().set_property('gtk-application-prefer-dark-theme', True)
        self.window = styled(Gtk.ApplicationWindow(application=self,title=_tr('Fingerprint')), 'daisy')
        self.view = Gio.SimpleAction.new_stateful('view',None,GLib.Variant('s',''))
        self.view.set_enabled(False)
        self.add_action(self.view)
        self.window.set_decorated(False)
        self.window.set_default_size(360,650)
        self.window.connect('destroy',lambda *_: self.disconnect_sensor())
        self.window.connect('key-press-event',self.key)
        self.window.connect('notify::is-active',self.focus_changed)
        self.drag = Gtk.GestureDrag.new(self.window)
        self.drag.set_propagation_phase(Gtk.PropagationPhase.CAPTURE)
        self.drag.connect('drag-begin',self.drag_begin)
        self.drag.connect('drag-update',self.drag_update)
        self.drag.connect('drag-end',self.drag_end)
        self.window.show()
        self.refresh()

    def key(self, widget, event):
        if self.back_to and event.keyval in (Gdk.KEY_Escape, getattr(Gdk,'KEY_Back',-1)):
            self.go_back()
            return True
        return False

    def go_back(self):
        destination = self.back_to
        if destination:
            self.disconnect_sensor()
            destination()

    def drag_begin(self, gesture, x, y):
        self.edge = self.back_to if 0 <= x <= 32 else None
        self.claimed = False

    def drag_update(self, gesture, dx, dy):
        if not self.edge or self.claimed: return
        if dx < -12 or abs(dy) > max(12,abs(dx)):
            self.edge = None
            gesture.set_state(Gtk.EventSequenceState.DENIED)
        elif dx >= 12 and dx > 1.4*abs(dy):
            self.claimed = gesture.set_state(Gtk.EventSequenceState.CLAIMED)

    def drag_end(self, gesture, dx, dy):
        if self.edge and self.edge is self.back_to and self.claimed and dx >= 48 and dx > 1.4*abs(dy):
            self.go_back()
        self.edge = None

    def disconnect_sensor(self):
        self.generation += 1
        self.enrolling = False
        self.busy = False
        if self.conn is not None:
            try: self.conn.shutdown(socket.SHUT_RDWR)
            except OSError: pass
            self.conn.close()
            self.conn = None
        if self.viewer:
            self.viewer.close()
            self.viewer = None

    def focus_changed(self, window, *_):
        if self.enrolling and not window.is_active():
            self.pause_enrollment(_tr('Enrollment paused.'))

    def page(self, title, back=None):
        self.back_to = back
        self.view.set_state(GLib.Variant('s',title))
        old = self.window.get_child()
        if old: old.destroy()
        shell = styled(Gtk.Box(orientation=Gtk.Orientation.VERTICAL,spacing=6),'daisy')
        self.window.add(shell)
        bar = Gtk.Box(spacing=8)
        bar.set_margin_start(10 if back else 18)
        bar.set_margin_end(18)
        bar.set_margin_top(42)
        shell.pack_start(bar,False,False,0)
        if back:
            previous = self.button(bar,_tr('‹ Back'),self.go_back,'row')
            previous.get_accessible().set_name(_tr('Back'))
        bar.pack_start(styled(Gtk.Label(label=title,xalign=0),'heading'),True,True,0)
        scroller = Gtk.ScrolledWindow()
        scroller.set_policy(Gtk.PolicyType.NEVER,Gtk.PolicyType.AUTOMATIC)
        shell.pack_start(scroller,True,True,0)
        self.body = Gtk.Box(orientation=Gtk.Orientation.VERTICAL,spacing=10)
        self.body.set_margin_start(18)
        self.body.set_margin_end(18)
        self.body.set_margin_top(14)
        self.body.set_margin_bottom(12)
        scroller.add(self.body)
        self.footer = styled(Gtk.Box(orientation=Gtk.Orientation.VERTICAL,spacing=6),'footer')
        shell.pack_end(self.footer,False,False,0)
        self.note = self.text(self.footer,'','warning')
        self.note.set_no_show_all(True)

    def text(self, box, message, style='body'):
        line = styled(Gtk.Label(label=message,xalign=0),'body')
        line.set_line_wrap(True)
        line.set_max_width_chars(32)
        styled(line,style)
        box.pack_start(line,False,False,0)
        return line

    def button(self, box, title, action, style='row'):
        button = styled(Gtk.Button(label=title),style)
        if style=='primary':
            caption=button.get_child()
            caption.set_line_wrap(True)
            caption.set_max_width_chars(26)
            caption.set_justify(Gtk.Justification.CENTER)
        button.connect('clicked',lambda *_: action())
        box.pack_start(button,False,False,0)
        return button

    def message(self, message):
        self.note.set_text(message)
        self.note.set_visible(bool(message))

    def call(self, cmd, slot, done, keep=False, channel=None, finger=None, name=None):
        if self.busy:
            return
        self.busy = True
        gen = self.generation
        sock = channel or socket.socket(socket.AF_UNIX,socket.SOCK_SEQPACKET)
        self.conn = sock
        def finish(reply):
            if gen != self.generation:
                return False
            self.busy = False
            if not keep or 'error' in reply:
                sock.close()
                self.conn = None
            done(reply)
            return False
        def progress(key):
            if gen == self.generation:
                self.message(CUE.get(key,''))
                if self.sound and key in ('place','lift'):
                    name = 'begin' if key == 'place' else 'done'
                    subprocess.Popen(['/usr/bin/paplay',f'/usr/local/lib/daisy-fingerprint/{name}.wav'],
                                     stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            return False
        def work():
            try:
                if channel is None:
                    sock.settimeout(120)
                    sock.connect(CHANNEL)
                message = f'{cmd} {slot}' if finger is None else f'{cmd} {slot} {finger}'
                if name is not None:
                    message += ' '+json.dumps(name,ensure_ascii=False)
                sock.sendall(message.encode())
                while True:
                    reply = json.loads(sock.recv(16384))
                    if 'event' not in reply:
                        break
                    GLib.idle_add(progress,reply['event'])
            except (OSError,ValueError):
                reply = {'error':'unavailable'}
            GLib.idle_add(finish,reply)
        threading.Thread(target=work,daemon=True).start()

    def refresh(self):
        self.disconnect_sensor()
        self.page(_tr('Fingerprint'))
        self.window.show_all()
        self.call('status',0,self.home)

    def read_status(self, data):
        self.profiles = {int(k):v for k,v in data['profiles'].items()}
        self.names = {int(k):v for k,v in data['names'].items()}
        self.enabled = set(data['enabled'])
        self.pending = set(data['pending']) - self.enabled

    def home(self, data):
        self.page(_tr('Fingerprint'))
        if 'error' in data:
            self.button(self.footer,_tr('Refresh'),self.refresh)
            self.window.show_all()
            self.message(ERROR.get(data['error'],ERROR['unavailable']))
            return
        self.read_status(data)
        if not data['calibrated']:
            self.text(self.body,_tr('Keep your finger off the sensor until setup finishes.'),'muted')
            self.button(self.footer,_tr('Prepare scanner'),lambda:self.call('calibrate',0,self.home),'primary')
            self.window.show_all()
            return
        for slot in self.profiles:
            count = self.profiles.get(slot,30)
            row = Gtk.Box(spacing=10)
            self.body.pack_start(row,False,False,0)
            content = Gtk.Box(orientation=Gtk.Orientation.VERTICAL,spacing=2)
            open_record = styled(Gtk.Button(),'row')
            open_record.add(content)
            row.pack_start(open_record,True,True,0)
            self.text(content,self.names[slot],'row-title')
            if count < 30:
                subtitle = _tr('Continue · {count} of 30').format(count=count)
            elif slot in self.pending:
                subtitle = _tr('Finish enrollment')
            else:
                subtitle = _tr('For unlock')
            self.text(content,subtitle,'muted')
            open_record.get_accessible().set_name(self.names[slot]+' · '+subtitle)
            open_record.connect('clicked',lambda _,s=slot:self.detail(s))
            if count == 30 and slot not in self.pending:
                switch = Gtk.Switch()
                switch.set_valign(Gtk.Align.CENTER)
                switch.set_active(slot in self.enabled)
                switch.get_accessible().set_name(_tr('For unlock · ')+self.names[slot])
                switch.connect('state-set',lambda _,on,s=slot:self.toggle_login(s,on))
                row.pack_end(switch,False,False,2)
        self.button(self.body,_tr('Diagnostics'),self.diagnostics,'bare')
        add = self.button(self.footer,_tr('Add a finger for unlock'),lambda:self.begin(),'primary')
        add.set_sensitive(len(self.profiles) < 10)
        self.window.show_all()
        if self.show_checks:
            self.show_checks = False
            self.diagnostics()
        elif self.show_saved:
            self.show_saved = False
            if len(self.profiles)==1:
                self.detail(next(iter(self.profiles)))

    def toggle_login(self, slot, on):
        if self.busy or on == (slot in self.enabled): return True
        self.message(_tr('Confirm in the system dialog.'))
        def done(reply):
            if 'error' in reply:
                self.failure(reply)
                return
            self.home(reply)
            if on and not reply.get('matched'):
                self.message(ERROR['miss'])
        self.call('enable' if on else 'off',slot,done)
        return True

    def begin(self, slot=None, return_to=None):
        if self.busy: return
        self.enrollment_back = return_to or self.refresh
        self.message(CUE['auth'])
        def ready(reply):
            if 'error' in reply: return self.failure(reply)
            self.slot = reply['slot']
            self.names[self.slot] = reply['name']
            self.count = reply['count']
            self.profiles[self.slot] = self.count
            self.pending.add(self.slot)
            self.enrolling = True
            self.enroll(True)
        self.call('create' if slot is None else 'enroll',slot or 0,ready,keep=True)

    def pause_enrollment(self, message=''):
        self.disconnect_sensor()
        self.enroll(False,message)

    def enroll(self, running, warning=''):
        n = self.count
        final_touch = n == 30
        self.page(_tr('Enrollment'),self.enrollment_back)
        self.text(self.body,self.names[self.slot],'muted')
        self.text(self.body,_tr('{n} of 30').format(n=n),'hero')
        bar = Gtk.ProgressBar()
        bar.set_fraction(n/30)
        self.body.pack_start(bar,False,False,2)
        hint = _tr('Hold the phone normally and touch the same finger again.') if final_touch else HINT[POSES[n]]
        self.text(self.body,hint,'heading')
        self.text(self.body,_tr('Two beeps: touch the sensor. One long beep: lift your finger.'),'detail')
        generation = self.generation
        def take():
            if generation != self.generation or not self.enrolling or self.busy: return False
            if not self.window.is_active():
                self.pause_enrollment(_tr('Enrollment paused.'))
                return False
            self.message(CUE['wait'])
            def result(reply):
                # Only the finish request can turn service into a retry here.
                if final_touch and reply.get('error') == 'service':
                    return self.pause_enrollment(ERROR['activation'])
                if 'error' in reply: return self.failure(reply)
                if final_touch:
                    if reply['matched']:
                        self.disconnect_sensor()
                        self.home(reply)
                        self.message(_tr('Done. Fingerprint unlock is enabled.'))
                    else:
                        self.pause_enrollment(ERROR.get(reply.get('retry'),ERROR['miss']))
                    return
                self.count = reply['count']
                self.profiles[self.slot] = self.count
                retry = reply.get('retry')
                if retry in ('timeout','sensor','busy'):
                    self.pause_enrollment(ERROR[retry])
                else:
                    self.enroll(True,ERROR.get(retry,''))
            self.call('finish' if final_touch else 'take',n,result,keep=True,channel=self.conn)
            return False
        if running:
            GLib.timeout_add(1600 if warning or final_touch else 800,take)
        else:
            title = _tr('Check again') if final_touch else _tr('Continue enrollment')
            self.button(self.footer,title,lambda:self.begin(self.slot,self.enrollment_back),'primary')
        self.window.show_all()
        self.message(warning)

    def failure(self, reply):
        msg = ERROR.get(reply.get('error'),ERROR['unavailable'])
        self.disconnect_sensor()
        self.page(_tr('Fingerprint'),self.refresh)
        self.text(self.body,msg)
        self.window.show_all()

    def detail(self, slot):
        if self.busy: return
        self.page(_tr('Fingerprint'),self.refresh)
        self.text(self.body,self.names[slot],'hero')
        count = self.profiles.get(slot,30)
        if count < 30 or slot in self.pending:
            title = _tr('Continue · {count} of 30').format(count=count) if count < 30 else _tr('Finish enrollment')
            self.button(self.body,title,lambda:self.begin(slot,lambda:self.detail(slot)),'primary')
        else:
            self.text(self.body,_tr('Unlock enabled') if slot in self.enabled else _tr('Unlock disabled'),'mint')
        self.button(self.body,_tr('Rename'),lambda:self.rename(slot))
        if slot and slot not in self.enabled:
            def confirm():
                self.page(_tr('Delete fingerprint'),lambda:self.detail(slot))
                self.text(self.body,_tr('Delete “')+self.names[slot]+_tr('” and its samples?'))
                def remove():
                    self.call('delete',slot,lambda r:self.failure(r) if 'error' in r else self.home(r))
                self.button(self.footer,_tr('Delete'),remove,'danger')
                self.window.show_all()
            self.button(self.body,_tr('Delete fingerprint'),confirm,'danger')
        self.window.show_all()

    def rename(self, slot):
        self.page(_tr('Name'),lambda:self.detail(slot))
        entry = Gtk.Entry()
        entry.set_max_length(40)
        entry.set_text(self.names[slot])
        self.body.pack_start(entry,False,False,0)
        def save_name():
            def done(reply):
                if 'error' in reply: return self.message(ERROR.get(reply['error'],ERROR['unavailable']))
                self.read_status(reply)
                self.detail(slot)
            self.call('rename',slot,done,name=entry.get_text().strip())
        save_button = self.button(self.footer,_tr('Save'),save_name,'primary')
        entry.connect('changed',lambda w:save_button.set_sensitive(bool(w.get_text().strip())))
        entry.connect('activate',lambda w:save_name() if w.get_text().strip() else None)
        self.window.show_all()

    def diagnostics(self):
        self.page(_tr('Diagnostics'),self.refresh)
        self.text(self.body,_tr('Checks and history'),'heading')
        for slot in self.profiles:
            if self.profiles.get(slot,30):
                self.button(self.body,self.names[slot],lambda s=slot:self.checks(s))
        self.button(self.body,_tr('Scanner'),self.scan)
        sound = Gtk.CheckButton(label=_tr('Sound cues'))
        sound.set_active(self.sound)
        sound.connect('toggled',lambda w:setattr(self,'sound',w.get_active()))
        self.body.pack_start(sound,False,False,0)
        self.window.show_all()

    def checks(self, slot, rows=None):
        if rows is None:
            self.call('history',slot,lambda r: self.failure(r) if 'error' in r else self.checks(slot,r['rows']))
            return
        self.page(_tr('Check fingerprint'),self.diagnostics)
        self.text(self.body,_tr('Compare fingerprint'),'muted')
        self.text(self.body,self.names[slot],'hero')
        self.text(self.body,_tr('Which finger are you using?'),'body')
        choices = Gtk.ComboBoxText()
        choices.append_text(_tr('Unlabeled'))
        for finger in range(1,11):
            choices.append_text(label(finger))
        choices.set_active(self.probe_finger)
        choices.connect('changed',lambda w:setattr(self,'probe_finger',w.get_active()))
        self.body.pack_start(choices,False,False,0)
        if rows:
            self.text(self.body,_tr('Recent checks'),'heading')
            for entry in rows:
                when = time.strftime('%d.%m %H:%M:%S',time.localtime(entry['at']))
                who = label(entry['finger']) if entry['finger'] else _tr('Unlabeled')
                result = {'match':_tr('Recognized'), 'miss':_tr('No match'), 'quality':_tr('Unclear scan'),
                          'duplicate':_tr('Repeated frame'), 'timeout':_tr('Timed out'), 'busy':_tr('Sensor busy'),
                          'unstable':_tr('Touch interrupted'), 'sensor':_tr('Read error')}[entry['outcome']]
                score = _tr('No score') if entry['score'] is None else _tr('Score {value1} · threshold {value2}').format(value1=entry['score'], value2=entry['threshold'])
                self.text(self.body,f'{when} · {who}','muted')
                self.text(self.body,f'{result} · {score}')
        def take():
            if self.busy: return
            choices.set_sensitive(False)
            action.set_sensitive(False)
            self.message(CUE['wait'])
            self.call('check',slot,lambda r: self.failure(r) if 'error' in r else self.checks(slot,r['rows']),
                      finger=self.probe_finger)
        action = self.button(self.footer,_tr('Test touch'),take,'primary')
        self.window.show_all()

    def scan(self):
        if self.busy: return
        self.message(CUE['auth'])
        def ready(reply):
            if 'error' in reply: return self.failure(reply)
            self.page(_tr('Scanner'),self.diagnostics)
            self.viewer = ScannerPage(self.window,self.conn)
            self.conn = None
            self.body.pack_start(self.viewer,True,True,0)
            self.window.show_all()
        self.call('scan',0,ready,keep=True)


if __name__ == '__main__':
    GLib.set_prgname('org.daisytools.Fingerprint')
    sys.exit(Panel().run(sys.argv[:1]))
