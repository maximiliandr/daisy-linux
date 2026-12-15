#!/usr/bin/python3 -I
"""Daisy-only local file player. No per-user mpv settings or resume history."""
import gettext
_tr = gettext.translation("daisy", localedir="/usr/share/locale", fallback=True).gettext

from pathlib import Path
import os,sys,stat,subprocess,re,datetime
HERE=Path(__file__).resolve().parent
MOVIES=Path.home()/'DCIM'/'Daisy'
PLAYER=['/usr/bin/mpv','--no-config','--load-scripts=no','--no-osc','--osd-level=0','--no-input-terminal',
        '--fullscreen','--no-resume-playback','--no-save-position-on-quit','--no-sub-auto','--no-audio-file-auto',
        '--no-ytdl','--hwdec=no','--vd-lavc-threads=4','--vo=gpu','--gpu-context=wayland','--gpu-api=opengl',
        '--opengl-es=yes','--scale=bilinear','--dscale=bilinear','--cscale=bilinear','--dither-depth=no',
        '--correct-downscaling=no','--sigmoid-upscaling=no','--deband=no','--interpolation=no',
        '--video-sync=display-resample','--gpu-dumb-mode=yes','--input-touch-emulate-mouse=yes',
        '--wayland-edge-pixels-touch=8',_tr('--title=Daisy Video'),'--wayland-app-id=org.daisytools.Video',
        '--script='+str(HERE/'controls.lua')]
def local(p):
    try:return p.is_absolute() and not p.is_symlink() and p.suffix.lower()=='.mp4' and stat.S_ISREG(p.stat().st_mode)
    except OSError:return False
def command(p):
    if not local(p):raise ValueError()
    return PLAYER+['--',str(p)]
def load_gtk():
    global Gtk,Gdk,GLib,Pango
    import gi
    gi.require_version('Gtk','3.0')
    gi.require_version('Gdk','3.0')
    from gi.repository import Gtk,Gdk,GLib,Pango
    GLib.set_prgname('org.daisytools.Video')
    GLib.set_application_name(_tr('Daisy Video'))
    css=Gtk.CssProvider()
    css.load_from_data(b"""
    window, scrolledwindow, viewport, list {background:#0b222a; color:#f1faf6;}
    label {font: 15px Sans; color:#effaf5;}
    label.hero {font: bold 27px Sans;}
    label.kicker {font: bold 12px Sans; color:#7de3c7; letter-spacing:1px;}
    label.sub {font: 13px Sans; color:#b4cfce;}
    label.name {font: bold 17px Sans;}
    label.play {font: 18px Sans; background:#215055; color:#8ee9ce; border-radius:17px;}
    label.warm {font: bold 14px Sans;color:#ffd16c;}
    button {background:#14343e; box-shadow:none; border:none; border-radius:17px; padding:0; color:#effaf5;}
    button:active,button:hover {background:#205059;}
    button.primary {background:#75dfc0;}
    button.primary label {font:bold 15px Sans;color:#0b262c;}
    button.close label {font: 26px Sans;color:#d9ebe7;}
    scrollbar slider {min-width:3px;background:#568783;border:none;}
    """)
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(),css,Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
def recordings():
    if MOVIES.is_symlink() or not MOVIES.is_dir():return []
    out=[]
    try:
        for p in MOVIES.iterdir():
            if not re.fullmatch(r'VID_\d{8}_\d{6}_\d{1,12}\.mp4',p.name) or not local(p):continue
            try:
                dt=datetime.datetime.strptime(p.name[4:19],'%Y%m%d_%H%M%S')
                out.append((dt,p,p.stat().st_size))
            except (OSError,ValueError):continue
    except OSError:return []
    return sorted(out,reverse=True)
def box(vertical=False,space=0):
    return Gtk.Box(orientation=Gtk.Orientation.VERTICAL if vertical else Gtk.Orientation.HORIZONTAL,spacing=space)
def label(value,cls,align=0):
    t=Gtk.Label(label=value,xalign=align)
    t.get_style_context().add_class(cls)
    return t
def button(title,style,cb):
    b=Gtk.Button(label=title)
    b.get_style_context().add_class(style)
    b.set_size_request(50,50)
    b.connect('clicked',cb)
    return b
class Home:
    def __init__(self,window,items):
        self.w=window
        self.proc=None
        self.rows=items
        self.cursor=0
        self.w.set_title(_tr('Daisy Video'))
        self.w.set_default_size(360,650)
        root=box(True,12)
        root.set_margin_start(16)
        root.set_margin_end(16)
        root.set_margin_top(32)
        root.set_margin_bottom(16)
        self.w.add(root)
        header=box(False,8)
        text=box(True,4)
        text.pack_start(label(_tr('DAISY   /   VIDEO'),'kicker'),False,False,0)
        text.pack_start(label(_tr('My videos'),'hero'),False,False,0)
        header.pack_start(text,True,True,0)
        header.pack_end(button('×','close',lambda *_:self.w.destroy()),False,False,0)
        root.pack_start(header,False,False,0)
        self.hint=label(_tr('Tap the video to show controls.'),'sub')
        self.hint.set_line_wrap(True)
        root.pack_start(self.hint,False,False,0)
        scroll=Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER,Gtk.PolicyType.AUTOMATIC)
        self.list=box(True,8)
        scroll.add(self.list)
        root.pack_start(scroll,True,True,0)
        if items:self.more()
        else:self.list.pack_start(label(_tr('There are no videos in DCIM / Daisy yet.'),'sub'),False,False,20)
        root.pack_end(button(_tr('Open file'),'primary',self.pick),False,False,0)
        self.w.connect('key-press-event',lambda w,e:w.destroy() if e.keyval==Gdk.KEY_Escape else None)
    def more(self,btn=None):
        if btn:btn.destroy()
        for dt,p,size in self.rows[self.cursor:self.cursor+16]:
            if self.cursor==0 or dt.date()!=self.rows[self.cursor-1][0].date():
                date=dt.strftime('%d.%m.%Y')
                if dt.date()==datetime.date.today():date=_tr('Today')
                if dt.date()==datetime.date.today()-datetime.timedelta(days=1):date=_tr('Yesterday')
                self.list.pack_start(label(date,'warm'),False,False,6)
            self.cursor+=1
            row=box(False,12)
            row.set_border_width(12)
            tri=label('▶','play',.5)
            tri.set_size_request(44,44)
            row.pack_start(tri,False,False,0)
            info=box(True,3)
            info.pack_start(label(dt.strftime('%H:%M:%S'),'name'),True,False,0)
            info.pack_start(label(_tr('Daisy Camera'),'sub'),True,False,0)
            row.pack_start(info,True,True,0)
            row.pack_end(label((_tr('%0.1f MB')%(size/1000000)).replace('.',','),'sub'),False,False,0)
            b=Gtk.Button()
            b.add(row)
            b.connect('clicked',lambda _,file=p:self.play(file))
            self.list.pack_start(b,False,False,0)
        if self.cursor<len(self.rows):
            self.list.pack_start(button(_tr('Show more'),'more',self.more),False,False,0)
        self.list.show_all()
    def pick(self,*_):
        dialog=Gtk.FileChooserNative.new(_tr('Open video'),self.w,Gtk.FileChooserAction.OPEN,_tr('Open'),_tr('Cancel'))
        dialog.set_local_only(True)
        f=Gtk.FileFilter()
        f.set_name(_tr('MP4 video'))
        f.add_pattern('*.[mM][pP]4')
        dialog.add_filter(f)
        if MOVIES.is_dir():dialog.set_current_folder(str(MOVIES))
        accepted=dialog.run()==Gtk.ResponseType.ACCEPT
        name=dialog.get_filename() if accepted else None
        dialog.destroy()
        if name:self.play(Path(name))
    def play(self,p):
        if self.proc:return
        try:self.proc=subprocess.Popen(command(p),stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        except (OSError,ValueError):
            self.hint.set_text(_tr('Could not open this file.'))
            return
        self.w.hide()
        GLib.timeout_add(220,self.poll)
    def poll(self):
        rc=self.proc.poll()
        if rc is None:return True
        self.proc=None
        self.hint.set_text(_tr('Could not play video.') if rc else _tr('Tap the video to show controls.'))
        self.w.present()
        return False
def main():
    if len(sys.argv)==2 and local(Path(sys.argv[1])):
        os.execv(PLAYER[0],command(Path(sys.argv[1])))
    load_gtk()
    win=Gtk.Window()
    win.connect('destroy',Gtk.main_quit)
    window=Home(win,recordings())
    window.w.show_all()
    Gtk.main()
if __name__=='__main__':main()
