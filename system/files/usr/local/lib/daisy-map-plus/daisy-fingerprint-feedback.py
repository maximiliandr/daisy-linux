#!/usr/bin/python3 -I
"""User-only Phosh prompts. No interaction with the sensor or authentication API."""
import os,socket,struct
from gi.repository import Gio,GLib
from pathlib import Path
MESSAGES={'denied':'Отпечаток не совпал','unreadable':'Не удалось считать палец','short':'Слишком короткое касание'}
russian = GLib.get_language_names()[0].lower().startswith('ru')
if not russian:
    MESSAGES = {'denied':'Fingerprint not recognized', 'unreadable':'Could not read fingerprint',
                'short':'Touch was too short'}
APP='org.daisytools.Fingerprint'
N='org.freedesktop.Notifications'
F='org.sigxcpu.Feedback'
note=0
def call(bus,name,path,iface,method,args=None):
    return bus.call_sync(name,path,iface,method,args,None,Gio.DBusCallFlags.NONE,450,None).unpack()
def hide(bus):
    global note
    if note:
        try:call(bus,N,'/org/freedesktop/Notifications',N,'CloseNotification',GLib.Variant('(u)',(note,)))
        except GLib.Error:pass
        note=0
def vibrate(bus):
    try:
        if call(bus,F,'/org/sigxcpu/Feedback',F+'.Haptic','Vibrate',
                GLib.Variant('(sa(du))',(APP,[(0.65,110)])))[0]:
            print('vibration-ok',flush=True)
            return
    except GLib.Error:pass
    try:
        hints={'profile':GLib.Variant('s','quiet')}
        call(bus,F,'/org/sigxcpu/Feedback',F,'TriggerFeedback',GLib.Variant('(ssa{sv}i)',(APP,'bell-terminal',hints,-1)))
        print('vibration-fallback',flush=True)
    except GLib.Error:print('haptic-unavailable',flush=True)
def locked():
    bus=Gio.bus_get_sync(Gio.BusType.SYSTEM,None)
    login='org.freedesktop.login1'
    seat=call(bus,login,'/org/freedesktop/login1',login+'.Manager','GetSeat',GLib.Variant('(s)',('seat0',)))[0]
    active=call(bus,login,seat,'org.freedesktop.DBus.Properties','Get',GLib.Variant('(ss)',(login+'.Seat','ActiveSession')))[0]
    if not active[0]:
        return False
    path=active[1]
    props=call(bus,login,path,'org.freedesktop.DBus.Properties','GetAll',GLib.Variant('(s)',(login+'.Session',)))[0]
    return (props['LockedHint'] and props['Active'] and not props['Remote']
        and props['User'][0]==os.getuid()==10000 and props['Seat'][0]=='seat0' and props['Type']=='wayland')
def feedback(bus,key):
    global note
    if key=='clear':hide(bus);return
    if key not in MESSAGES:return
    try:
        panels=list(Path('/sys/class/drm').glob('card*-DSI-1/dpms'))
        if len(panels)!=1 or panels[0].read_text().strip()!='On':return
    except OSError:return
    vibrate(bus)
    try:
        if not locked():
            print('not-locked',flush=True)
            return
        hints={'transient':GLib.Variant('b',True),'suppress-sound':GLib.Variant('b',True),
            'x-phosh-feedback-profile':GLib.Variant('s','silent'),'urgency':GLib.Variant('y',1)}
        body='Приложи чуть дольше' if key=='short' else 'Попробуй ещё раз'
        if not russian: body = 'Hold your finger a little longer' if key == 'short' else 'Try again'
        args=GLib.Variant('(susssasa{sv}i)',('Daisy',note,'',MESSAGES[key],body,[],hints,2200))
        note=call(bus,N,'/org/freedesktop/Notifications',N,'Notify',args)[0]
        print('message-accepted' if note else 'message-error',flush=True)
    except GLib.Error:print('message-error',flush=True)
def main():
    if os.getuid()!=10000:raise SystemExit(2)
    bus=Gio.bus_get_sync(Gio.BusType.SESSION,None)
    with socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM) as srv:
        srv.setsockopt(socket.SOL_SOCKET,socket.SO_PASSCRED,1)
        srv.bind('\0org.daisytools.Fingerprint.osd')
        while True:
            srv.settimeout(2.2 if note else None)
            try:msg,control,flags,_=srv.recvmsg(24,socket.CMSG_SPACE(12))
            except TimeoutError:hide(bus);continue
            if flags or not any(level==socket.SOL_SOCKET and typ==socket.SCM_CREDENTIALS and len(c)==12
                    and struct.unpack('3i',c)[1]==0 for level,typ,c in control):continue
            if msg in (b'clear',b'short',b'denied',b'unreadable'):feedback(bus,msg.decode('ascii'))
if __name__=='__main__':main()
