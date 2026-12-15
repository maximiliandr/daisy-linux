"""The local user can only request display power, never unlock or access a print."""
import os,socket,struct
from pathlib import Path
from gi.repository import Gio,GLib
assert os.geteuid()==10000
desktop=Gio.bus_get_sync(Gio.BusType.SESSION,None)
system=Gio.bus_get_sync(Gio.BusType.SYSTEM,None)
def call(bus,name,path,iface,method,args=None):
    return bus.call_sync(name,path,iface,method,args,None,Gio.DBusCallFlags.NONE,850,None).unpack()
name='org.gnome.Mutter.DisplayConfig'
login='org.freedesktop.login1'
props='org.freedesktop.DBus.Properties'
def wake():
    path=call(system,login,'/org/freedesktop/login1',login+'.Manager','GetSeat',GLib.Variant('(s)',('seat0',)))[0]
    active=call(system,login,path,props,'Get',GLib.Variant('(ss)',(login+'.Seat','ActiveSession')))[0]
    p=call(system,login,active[1],props,'GetAll',GLib.Variant('(s)',(login+'.Session',)))[0]
    if not (p['LockedHint'] and p['Active'] and not p['Remote'] and p['User'][0]==10000 and p['Type']=='wayland' and p['Seat'][0]=='seat0'):return
    call(desktop,name,'/org/gnome/Mutter/DisplayConfig',props,'Set',GLib.Variant('(ssv)',(name,'PowerSaveMode',GLib.Variant('i',0))))
with socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM) as srv:
    srv.setsockopt(socket.SOL_SOCKET,socket.SO_PASSCRED,1)
    srv.bind('\0org.daisytools.Contact.display')
    while True:
        msg,control,flags,_=srv.recvmsg(16,socket.CMSG_SPACE(12))
        if flags or msg!=b'display' or not any(level==socket.SOL_SOCKET and typ==socket.SCM_CREDENTIALS and len(c)==12
                and struct.unpack('3i',c)[1]==0 for level,typ,c in control):continue
        try:wake()
        except (GLib.Error,ValueError,TypeError,KeyError,IndexError) as e:print(type(e).__name__,flush=True)
