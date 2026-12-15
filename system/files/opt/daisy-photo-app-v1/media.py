# SPDX-License-Identifier: GPL-2.0-or-later
"""Unprivileged viewer. Only finalized local Daisy media, no album cache."""
import gettext
_tr = gettext.translation("daisy", localedir="/usr/share/locale", fallback=True).gettext

from pathlib import Path
import os, re, stat, sys
ALBUM=Path('/home/user/DCIM/Daisy')
PLAYER=Path('/usr/lib/daisy-video/video.py')

def valid(name):
    return re.fullmatch(r'(?:IMG_\d{8}_\d{6}_\d{1,9}\.jpg|VID_\d{8}_\d{6}_\d{1,9}\.mp4)',name,flags=re.ASCII) is not None

def photo(fd):
    import gi,signal
    gi.require_version('Gtk','4.0')
    gi.require_version('Gdk','4.0')
    gi.require_version('GdkPixbuf','2.0')
    from gi.repository import Gtk,Gdk,GdkPixbuf,GLib
    GLib.set_prgname('org.daisytools.Photo')
    Gtk.init()
    loop=GLib.MainLoop()
    win=Gtk.Window(title=_tr('Daisy Photos'))
    win.set_decorated(False)
    win.set_default_size(320,400)
    win.fullscreen()
    css=Gtk.CssProvider()
    css.load_from_data(b'window {background: #0c2028; color: #eaf5f2;} button {background: #69d4b8; color: #0d1f25; border: 0; border-radius: 26px; padding: 12px; font-size: 16px; font-weight: bold; box-shadow: none;} button:active {background: #4ab899;}')
    Gtk.StyleContext.add_provider_for_display(win.get_display(),css,600)
    box=Gtk.Box(orientation=Gtk.Orientation.VERTICAL,spacing=14)
    box.set_margin_bottom(20)
    win.set_child(box)
    # Reserve both possible notch edges after an orientation change.
    previous=None
    def insets(*_):
        nonlocal previous
        width,height=win.get_width(),win.get_height()
        if not width or not height:
            g=win.get_display().get_monitors().get_item(0).get_geometry()
            width,height=g.width,g.height
        landscape=width>height
        if previous==landscape:return
        previous=landscape
        box.set_margin_start(42 if landscape else 10)
        box.set_margin_end(42 if landscape else 10)
        box.set_margin_top(10 if landscape else 42)
    insets()
    win.connect('notify::default-width',insets)
    win.connect('notify::default-height',insets)
    try:
        # Keep native resolution at scale 3, without a Python Cairo callback.
        px=GdkPixbuf.Pixbuf.new_from_file_at_scale('/proc/self/fd/'+str(fd),2280,2280,True)
        fmt=Gdk.MemoryFormat.R8G8B8A8 if px.get_has_alpha() else Gdk.MemoryFormat.R8G8B8
        texture=Gdk.MemoryTexture.new(px.get_width(),px.get_height(),fmt,px.read_pixel_bytes(),px.get_rowstride())
        img=Gtk.Picture.new_for_paintable(texture)
        img.set_can_shrink(True)
        img.set_content_fit(Gtk.ContentFit.CONTAIN)
    except (GLib.Error,ValueError,TypeError):
        img=Gtk.Label(label=_tr('Could not open photo'),wrap=True)
    finally:
        os.close(fd)
    img.set_vexpand(True)
    img.set_hexpand(True)
    box.append(img)
    back=Gtk.Button(label=_tr('Back to camera'))
    back.set_size_request(250,52)
    back.set_halign(Gtk.Align.CENTER)
    back.connect('clicked',lambda *_:win.close())
    box.append(back)
    keys=Gtk.EventControllerKey()
    def key(_,k,*args):
        if k not in (Gdk.KEY_Escape,Gdk.KEY_BackSpace):return False
        win.close()
        return True
    keys.connect('key-pressed',key)
    win.add_controller(keys)
    # Touch starts inside the physical left edge, travels into the screen.
    gesture=Gtk.GestureDrag()
    gesture.set_propagation_phase(Gtk.PropagationPhase.CAPTURE)
    def back_drag(g,dx,dy):
        valid,x,y=g.get_start_point()
        if valid and x<=32 and dx>=64 and dx>1.55*abs(dy):win.close()
    gesture.connect('drag-end',back_drag)
    win.add_controller(gesture)
    win.connect('close-request',lambda *_:loop.quit() or False)
    # The camera supervisor requests an orderly exit when the viewer is closed.
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT,signal.SIGTERM,lambda:win.close() or False)
    win.present()
    loop.run()

def rescue(name):
    """Only rewrap a complete prefix, never overwrite or delete the original."""
    import subprocess,json,tempfile
    if not valid(name) or not name.endswith('.mp4') or os.getuid()!=10000:return 1
    if ALBUM.resolve()!=ALBUM or ALBUM.stat().st_uid!=10000:return 1
    os.umask(0o077)
    final=ALBUM/name
    source=ALBUM/('.'+name+'.part')
    if os.path.lexists(final):return 1
    fd=os.open(source,os.O_NOFOLLOW|os.O_NONBLOCK|os.O_RDONLY)
    try:
        s=os.fstat(fd)
        if not (stat.S_ISREG(s.st_mode) and s.st_uid==10000 and 0<s.st_size<=96*1024**2):return 1
        def run(args,seconds):
            return subprocess.run(args,timeout=seconds,pass_fds=(fd,),stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,check=True)
        ff=['/usr/bin/ffmpeg','-nostdin','-v','error','-protocol_whitelist','file','-f','mov']
        with tempfile.TemporaryDirectory(dir=ALBUM,prefix='.daisy-rescue-') as name:
            path=Path(name)/'clip.mp4'
            run(ff+['-i','/proc/self/fd/'+str(fd),'-map','0:v:0','-map','0:a:0?','-c','copy',
                    '-movflags','+faststart','-n',str(path)],8)
            result=run(['/usr/bin/ffprobe','-v','error','-protocol_whitelist','file','-f','mov','-show_entries',
                'stream=codec_name,nb_frames,duration','-of','json',str(path)],4)
            streams=json.loads(result.stdout)['streams']
            if not any(z.get('codec_name')=='h264' and int(z.get('nb_frames',0))>=2 for z in streams):return 1
            run(ff+['-threads','2','-xerror','-i',str(path),'-frames:v','2','-f','null','-'],6)
            if source.lstat()[:3]!=s[:3] or os.fstat(fd).st_size!=s.st_size:return 1
            with path.open('rb') as f:os.fsync(f.fileno())
            os.link(path,final)
            d=os.open(ALBUM,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)
            try:os.fsync(d)
            finally:os.close(d)
            return 0
    finally:
        os.close(fd)

def main():
    if len(sys.argv)==3 and sys.argv[1]=='--salvage':raise SystemExit(rescue(sys.argv[2]))
    if len(sys.argv)!=2 or not valid(sys.argv[1]) or os.getuid()!=10000:raise SystemExit(2)
    name=sys.argv[1]
    d=os.open(ALBUM,os.O_NOFOLLOW|os.O_DIRECTORY|os.O_RDONLY)
    fd=os.open(name,os.O_NOFOLLOW|os.O_NONBLOCK|os.O_RDONLY,dir_fd=d)
    os.close(d)
    s=os.fstat(fd)
    if not stat.S_ISREG(s.st_mode) or s.st_uid!=os.getuid() or s.st_size<1:raise SystemExit(3)
    if name.endswith('.mp4'):
        if (ALBUM/name).lstat()[:3]!=s[:3]:raise SystemExit(4)
        os.close(fd)
        os.execv('/usr/bin/python3',['python3','-I','-B',str(PLAYER),str(ALBUM/name)])
    if s.st_size>64*1024**2:raise SystemExit(5)
    if (ALBUM/name).lstat()[:3]!=s[:3]:raise SystemExit(4)
    # Use the same viewer as Files. D-Bus activation lets it keep its own lifetime
    # and user language instead of inheriting the SDK or our process group.
    try:
        from gi.repository import Gio,GioUnix
        app=Gio.AppInfo.get_default_for_type('image/jpeg',False)
        if app and app.get_id()=='org.gnome.Loupe.desktop' and GioUnix.DesktopAppInfo.new(app.get_id()).get_boolean('DBusActivatable'):
            obj=Gio.File.new_for_path(str(ALBUM/name))
            # Wait for the default application to handle Open. A successful
            # launch() alone can leave a pending bus message at process exit.
            from gi.repository import GLib
            bus=Gio.bus_get_sync(Gio.BusType.SESSION,None)
            bus.call_sync('org.gnome.Loupe','/org/gnome/Loupe','org.freedesktop.Application','Open',
                 GLib.Variant('(asa{sv})',([obj.get_uri()],{})),None,Gio.DBusCallFlags.NONE,8500,None)
            os.close(fd)
            return
    except Exception:
        pass
    photo(fd)
if __name__=='__main__':main()
