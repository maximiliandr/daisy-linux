# SPDX-License-Identifier: GPL-2.0-only
"""Hold portrait only while this app is running. Do not change system sleep timeouts."""
import dbus
import json
import os
from pathlib import Path
from gi.repository import Gio

class Display:
    def __init__(self):
        self.bus=dbus.SessionBus()
        self.session=None
        self.cookie=None
        self.fd=None
        self.saved=Path(os.environ['XDG_RUNTIME_DIR'])/'daisy-compass-orientation.json'
        svc='org.gnome.Mutter.DisplayConfig'
        self.m=dbus.Interface(self.bus.get_object(svc,'/org/gnome/Mutter/DisplayConfig'),svc)
        self.lock=Gio.Settings.new("org.gnome.settings-daemon.peripherals.touchscreen")
        if self.saved.exists():
            self.original=json.loads(self.saved.read_text())
        else:
            self.original=[self.lock.get_boolean('orientation-lock'),self.config()[4]]
            with self.saved.open('x') as store:
                json.dump(self.original,store)
        self.lock.set_boolean('orientation-lock',True)
        Gio.Settings.sync()
        self.portrait()
    def config(self):
        serial,monitors,layout,properties=self.m.GetCurrentState(timeout=2)
        if len(layout)!=1 or len(monitors)!=1 or str(monitors[0][0][0])!='DSI-1':
            raise RuntimeError('internal display only')
        mode=next(str(item[0]) for item in monitors[0][1] if item[-1].get('is-current'))
        pos=layout[0]
        return int(serial),int(pos[0]),int(pos[1]),float(pos[2]),int(pos[3]),mode
    def set_transform(self,rotation):
        serial,x,y,scale,current,mode=self.config()
        if current==rotation:return
        monitors=[('DSI-1',mode,dbus.Dictionary({},signature='sv'))]
        layout=dbus.Array([(x,y,scale,int(rotation),True,monitors)],signature='(iiduba(ssa{sv}))')
        self.m.ApplyMonitorsConfig(dbus.UInt32(serial),dbus.UInt32(2),layout,
                                   dbus.Dictionary({},signature='sv'),timeout=3)
    def portrait(self):
        try:
            self.set_transform(0)
        except Exception as e:
            print("portrait",str(e)[:175],flush=True)
    def hold(self):
        # Phosh owns suspend and idle during the unlocked user session.
        if self.cookie is None:
            try:
                o=self.bus.get_object('org.gnome.SessionManager','/org/gnome/SessionManager')
                self.session=dbus.Interface(o,'org.gnome.SessionManager')
                self.cookie=self.session.Inhibit('daisy-compass',dbus.UInt32(0),'Daisy Compass',dbus.UInt32(12),timeout=2)
            except Exception as e:print('session inhibit',str(e)[:105],flush=True)
    def release(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd=None
        if self.cookie is not None:
            try:self.session.Uninhibit(self.cookie,timeout=2)
            except Exception:pass
            self.cookie=None
    def restore(self):
        self.release()
        try:
            if self.lock.get_boolean('orientation-lock'):
                self.set_transform(self.original[1])
        except Exception as e:print('restore',str(e)[:80],flush=True)
        finally:
            self.lock.set_boolean('orientation-lock',bool(self.original[0]))
            Gio.Settings.sync()
            self.saved.unlink(missing_ok=True)
