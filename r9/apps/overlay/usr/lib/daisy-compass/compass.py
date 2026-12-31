#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Portrait field notebook for Daisy. The GUI and recordings run as the owner."""
from pathlib import Path
import json
import math
import os
import signal
import socket
import sys
import threading
import time
import gi
gi.require_version("Gtk","3.0")
from gi.repository import Gio,Gtk,Gdk,GLib,GdkPixbuf,Pango
sys.path.insert(0,str(Path(__file__).resolve().parent))
from readings import Journal,stream_sample,adjusted,reload_trial,FRAME
from display import Display
import motion_guide as guide3d
from needle import Needle,arc
from collections import deque
from motion_stream import Motion
try:
    from smooth_dial import render as fast_dial
except (ImportError,OSError,AttributeError):
    fast_dial=None

BG='#091724'
WHITE='#f0f6fc'
SOFT='#abc1d2'
TEAL='#60ebd3'
GOLD='#ffbe64'
CORAL='#ff927e'
BLUE='#162d41'
RUNTIME=Path(os.environ['XDG_RUNTIME_DIR'])
TEST=any(mode in sys.argv for mode in ('--bench','--check','--calread'))
# Export the transient status snapshot only for explicit diagnostics.
# --diagnostic-state alone must not start a recording or change calibration.
REPORT_STATE=TEST or '--diagnostic-state' in sys.argv
DURATION=12 if '--check' in sys.argv else 120

def dial(bearing,alert,size):
    color=GOLD if alert else TEAL
    parts=[f'<svg width="{size}" height="{size}" viewBox="0 0 240 240" xmlns="http://www.w3.org/2000/svg">',
           '<circle cx="120" cy="120" r="118" fill="#0d2031" stroke="#293f52" stroke-width="1.5"/>',
           '<circle cx="120" cy="120" r="75" fill="none" stroke="#253f52"/>']
    for i in range(72):
        length,stroke,w=(13,'#b3cada',2.2) if i%9==0 else (8,'#7993a9',1.6) if i%3==0 else (4,'#587286',1)
        parts.append(f'<path d="M120 6v{length}" stroke="{stroke}" stroke-width="{w}" transform="rotate({5*i} 120 120)"/>')
    parts.append('<path fill="#e7f0fa" d="M114 1h12l-6 9z"/>')
    if bearing is not None:
        parts.append(f'<g transform="rotate({-bearing:.1f} 120 120)">')
        for index,(cx,cy,letter) in enumerate(((120,38,'N'),(208,126,'E'),(120,214,'S'),(32,126,'W'))):
            shade=color if index==0 else '#deebf4'
            parts.append(f'<text x="{cx}" y="{cy}" transform="rotate({bearing:.1f} {cx} {cy-6})" font-family="DejaVu Sans" font-weight="bold" text-anchor="middle" font-size="19" fill="{shade}">{letter}</text>')
        parts.append(f'<path fill="{color}" d="M120 52l15 68h-30z"/><path d="M120 52v68h15z" fill="#000" opacity=".17"/>')
        parts.append('<path fill="#7293af" d="M105 120h30l-15 68z"/><path d="M120 120v68l15-68z" fill="#000" opacity=".18"/></g>')
    parts.append('<circle cx="120" cy="120" r="10" fill="#0d2031" stroke="#e4eef6" stroke-width="3"/></svg>')
    p=GdkPixbuf.PixbufLoader.new_with_type('svg')
    p.write(''.join(parts).encode())
    p.close()
    return p.get_pixbuf()

class Monitor:
    def __init__(self,application):
        self.app=application
        self.display=Display()
        self.display.hold()
        self.hold_until=time.monotonic()+300
        self.last_pose=0
        self.journal=None
        self.available=reload_trial() if not TEST else None
        self.profile=self.available if "--resume" in sys.argv else None
        self.needle=Needle()
        self.needle_profile=self.profile
        self.done=None
        self.n=0
        self.last=None
        self.fault=''
        self.failure=''
        self.closing=threading.Event()
        self.motion=Motion(self.closing)
        self.draw_dial=fast_dial or dial
        self.dial_warn=True
        self.opaque=True
        self.ticks=deque(maxlen=100)
        self.durations=deque(maxlen=100)
        self.draws=0
        self.turn_frames=0
        self.turn_time=0.
        self.lock=threading.RLock()
        self.stop_limit=0
        self.status_at=0
        self.test_started=False
        self.old_dial=None
        self.frames=None
        self.preparing_until=0
        self.animating=False
        self.last_tick=0
        self.win=Gtk.ApplicationWindow(application=application,title="Daisy Compass")
        self.win.set_decorated(False)
        self.win.set_default_size(360,760)
        self.win.connect('delete-event',self.exit_request)
        self.win.set_name('daisy')
        css=Gtk.CssProvider()
        css.load_from_data(b"""
        #daisy { background-color:#091724; color:#f0f6fc; }
        #daisy label {font-family:'DejaVu Sans';padding:0;margin:0;}
        #daisy button { min-height:0; min-width:0; padding:0; margin:0; border:none;
            background-image:none; box-shadow:none; text-shadow:none; border-radius:15px;
            font-family:'DejaVu Sans';font-size:19px;font-weight:bold; }
        #daisy button label {color:#082029;font-weight:bold;font-size:19px;}
        #daisy button#exit label {color:#e2effb;font-size:23px;}
        #daisy button#start {background:#60ebd3;color:#082029;}
        #daisy button#stop {background:#ff927e;color:#26191b;}
        #daisy button#cal {background:#244254;}
        #daisy button#cal label {color:#bffbf1;}
        #daisy button#exit {background:#193043;color:#e2effb;font-size:23px;}
        #daisy button:disabled {background:#254453;color:#aec5d7;}
        #daisy button:active {opacity:0.72;}
        #daisy progressbar trough {background-color:#233d51;min-height:6px;border:0;border-radius:5px;}
        #daisy progressbar progress {background-color:#60ebd3;min-height:6px;border:0;border-radius:5px;}
        """)
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(),css,Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
        self.fixed=Gtk.Fixed()
        self.root=self.fixed
        self.win.add(self.root)
        self.nodes={}
        self.labels={}
        self.strings={}
        def place(w,x,y,width,height):
            self.nodes[w]=(x,y,width,height)
            self.fixed.put(w,x,y)
            return w
        def label(name,y,h,x=6,w=348,align=.5):
            lab=Gtk.Label()
            lab.set_ellipsize(Pango.EllipsizeMode.END)
            lab.set_xalign(align)
            lab.set_single_line_mode(True)
            self.labels[name]=place(lab,x,y,w,h)
        label('title',34,46,20,261,0)
        self.close=place(Gtk.Button(label='×'),297,36,45,43)
        self.close.set_name('exit')
        self.close.get_accessible().set_name('Close')
        self.close.connect('clicked',self.exit_request)
        label('alert',86,29)
        self.image=place(Gtk.Image(),83,117,194,194)
        label('course',313,42)
        label('field',357,49)
        for idx,axis in enumerate('xyz'):
            label(axis+'t',412,23,6+116*idx,116)
            label(axis,435,36,6+116*idx,116)
        self.animation=place(Gtk.Image(),12,117,336,312)
        self.animation.set_no_show_all(True)
        label('action',433,43)
        self.labels['action'].set_no_show_all(True)
        label('note',478,29)
        label('counter',516,35)
        self.bar=place(Gtk.ProgressBar(),23,559,314,8)
        self.reuse=place(Gtk.Button(label="Restore calibration"),18,516,324,52)
        self.reuse.set_name('cal')
        self.reuse.set_no_show_all(True)
        self.reuse.connect('clicked',self.on_reuse)
        label('guide',583,41)
        label('foot',623,28)
        self.cal_button=place(Gtk.Button(label="Calibrate · 60 s"),18,581,324,63)
        self.cal_button.set_name('cal')
        self.cal_button.set_sensitive(False)
        self.cal_button.connect('clicked',self.on_calibrate)
        self.button=place(Gtk.Button(label="Start recording"),18,657,324,62)
        self.button.set_name('start')
        self.button.connect('clicked',self.on_button)
        self.button.set_sensitive(False)
        label('tail',721,27)
        self.scale=1
        self.wh=None
        self.root.connect('size-allocate',self.layout)
        self.wh=(360,760)
        self.place_controls()
        self.win.fullscreen()
        self.win.show_all()
        self.reader=threading.Thread(target=self.read_stream,daemon=True)
        self.reader.start()
        self.motion.start()
        self.win.add_tick_callback(self.on_frame)
        GLib.timeout_add(30,self.poll)
        try:
            gi.require_version('GLibUnix','2.0')
            from gi.repository import GLibUnix
            add=GLibUnix.signal_add
        except (ImportError,ValueError,AttributeError):
            add=GLib.unix_signal_add
        add(GLib.PRIORITY_DEFAULT,signal.SIGTERM,self.terminate)
        add(GLib.PRIORITY_DEFAULT,signal.SIGINT,self.terminate)

    def layout(self,widget,a):
        if self.wh==(a.width,a.height):return
        self.wh=a.width,a.height
        GLib.idle_add(self.place_controls)

    def place_controls(self):
        width_px,height_px=self.wh
        self.scale=q=min(width_px/360,height_px/760)
        ox,oy=round((width_px-360*q)/2),round((height_px-760*q)/2)
        self.fixed.set_opacity(1 if height_px>width_px else 0)
        for w,(x,y,width,height) in self.nodes.items():
            self.fixed.move(w,ox+round(x*q),oy+round(y*q))
            w.set_size_request(round(width*q),round(height*q))
        self.strings.clear()
        self.old_dial=None
        self.fixed.queue_resize()
        self.win.queue_resize()
        return False

    def write(self,key,value,size,shade=WHITE,bold=True):
        tag=(value,size,shade,bold)
        if self.strings.get(key)==tag:return
        self.strings[key]=tag
        weight='bold' if bold else 'normal'
        self.labels[key].set_markup(f'<span font_desc="DejaVu Sans {weight} {round(size*self.scale)}px" foreground="{shade}">{GLib.markup_escape_text(value)}</span>')

    def read_stream(self):
        while not self.closing.is_set():
            try:
                with socket.socket(socket.AF_UNIX,socket.SOCK_STREAM) as conn:
                    conn.settimeout(3)
                    conn.connect('/run/daisy-compass-iio.sock')
                    with conn.makefile('rb') as stream:
                        while not self.closing.is_set():
                            line=stream.readline(512)
                            if not line:raise OSError('stream')
                            row=json.loads(line)
                            if isinstance(row,dict):raise OSError(str(row.get('error','sensor')))
                            rec=stream_sample(row)
                            with self.lock:
                                self.last=rec
                                self.n+=1
                                self.fault=''
                                if self.journal:
                                    try:self.journal.push(rec)
                                    except OSError:
                                        self.failure='Write error'
                                        self.finish('error')
            except (OSError,ValueError,TypeError) as e:
                self.fault=str(e)[:70]
                self.closing.wait(.85)

    def ready(self):
        return bool(self.last and not self.fault and time.monotonic_ns()-self.last['monotonic_ns']<900000000)

    def on_reuse(self,*args):
        if self.journal or self.preparing_until or self.profile or not self.available:return
        self.profile=self.available
        self.done=None
        self.hold_until=time.monotonic()+120
        self.display.hold()
        self.tick()

    def on_calibrate(self,*args):
        if self.preparing_until or self.journal or not self.ready():return
        self.display.hold()
        try:
            if self.frames is None:self.frames=guide3d.Frames()
            self.frames.reset()
            self.frames.show(self.animation,self.scale,0,12,-1)
        except Exception as e:
            print('guide unavailable',str(e)[:100],flush=True)
            self.failure='Guide unavailable'
            self.hold_until=time.monotonic()+45
            if TEST:self.terminate()
            return
        self.done=None
        self.failure=''
        self.preparing_until=time.monotonic_ns()+guide3d.INTRO
        self.tick()

    def start(self,cal=False):
        if self.journal or not self.ready():return
        self.display.hold()
        self.done=None
        self.failure=''
        self.stop_limit=0
        try:
            with self.lock:
                self.journal=Journal(60 if cal else DURATION,TEST,cal,self.profile)
        except OSError:
            self.failure='Cannot create file'
            self.hold_until=time.monotonic()+30

    def finish(self,reason):
        with self.lock:
            j=self.journal
            if not j:return
            self.journal=None
            try:
                if j.cal and self.frames is not None:j.guide_stats=self.frames.stats
                self.done=j.finish(reason)
                self.done['file']=j.path.name
                if j.cal and self.done['calibration']['accepted']:
                    self.profile=self.done['calibration']
            except OSError:
                self.failure='Save failed'
        self.stop_limit=0
        self.hold_until=time.monotonic()+45
        if TEST:GLib.timeout_add(1600,self.terminate)

    def on_button(self,*args):
        if self.preparing_until:
            self.preparing_until=0
            self.hold_until=time.monotonic()+45
        elif self.journal:
            now=time.monotonic()
            if now<self.stop_limit:self.finish('manual')
            else:self.stop_limit=now+2.5
        else:self.start()
        self.tick()

    def exit_request(self,*args):
        if self.journal or self.preparing_until:
            self.on_button()
            return True
        self.terminate()
        return True

    def terminate(self):
        self.app.quit()
        return False

    def shutdown(self):
        self.closing.set()
        self.finish('close')
        self.reader.join(.4)
        if self.motion.worker:self.motion.worker.join(.3)
        if self.frames is not None:self.frames.close()
        self.display.restore()
        (RUNTIME/'daisy-compass-state.json').unlink(missing_ok=True)

    def on_frame(self,widget,frame_clock):
        if self.closing.is_set():return False
        if self.animating or not self.wh:return True
        now=time.monotonic()
        n=self.needle
        prev=n.swept
        n.advance(self.motion.snapshot(now) if self.profile and self.ready() else None)
        n.draw(now,self.ready())
        if self.ticks and n.swept-prev>.08 and 0<now-self.ticks[-1]<.2:
            self.turn_time+=now-self.ticks[-1]
            self.turn_frames+=1
        self.ticks.append(now)
        angle=n.drawn
        warn=self.dial_warn
        size=round(self.scale*194)
        old=self.old_dial
        if old is not None and (warn,size)==old[1:]:
            if angle is None and old[0] is None:return True
            if angle is not None and old[0] is not None:
                epsilon=.035 if n.swept-prev>.025 else .16
                if abs(arc(angle,old[0]))<epsilon:return True
        if not 32<=size<=1000:return True
        icon=angle,warn,size
        try:picture=self.draw_dial(*icon)
        except (RuntimeError,ValueError,OSError,TypeError) as e:
            if self.draw_dial is dial:raise
            print('dial fallback',str(e)[:120],flush=True)
            self.draw_dial=dial
            picture=dial(*icon)
        self.image.set_from_pixbuf(picture)
        self.old_dial=icon
        self.draws+=1
        self.durations.append((time.monotonic()-now)*1000.)
        return True

    def display_stats(self):
        n=self.needle
        hz=(len(self.ticks)-1)/(self.ticks[-1]-self.ticks[0]) if len(self.ticks)>1 else 0.
        return dict(hz=round(hz,1),draws=self.draws,ms=round(sorted(self.durations)[len(self.durations)//2],2) if self.durations else None,
                    fast=self.draw_dial is not dial,gyro=n.gyro,disabled=n.disabled,turn=round(n.swept,1),
                    turn_hz=round(self.turn_frames/self.turn_time,1) if self.turn_time else None,
                    agree=n.agree,opposed=n.opposed)

    def poll(self):
        if self.preparing_until or self.animating or time.monotonic()-self.last_tick>=.052:
            return self.tick()
        return True

    def switch_mode(self,show):
        if self.animating==show:return
        self.animating=show
        if not show:self.needle=Needle()
        self.image.set_visible(not show)
        for key in ('course','field','xt','yt','zt','x','y','z'):
            self.labels[key].set_visible(not show)
        self.animation.set_visible(show)
        self.labels['action'].set_visible(show)
        if not show:self.old_dial=None

    def tick(self):
        now=time.monotonic()
        self.last_tick=now
        if not self.wh:return True
        if now-self.last_pose>1.2 and self.wh[0]>self.wh[1]:
            self.last_pose=now
            self.display.portrait()
        ready=self.ready()
        if TEST and not self.test_started and ready:
            self.test_started=True
            if '--calread' in sys.argv:
                self.on_calibrate()
                return True
            self.start()
        if self.preparing_until and time.monotonic_ns()>=self.preparing_until:
            self.preparing_until=0
            if ready:self.start(True)
            else:
                self.failure='No sensor data'
                self.hold_until=now+30
                if TEST:self.terminate()
        if self.journal and time.monotonic_ns()>=self.journal.end_ns:
            self.finish('timer')
        if not self.preparing_until and not self.journal and now>self.hold_until:
            self.display.release()
        raw=self.last if ready else {}
        j=self.journal
        calibrating=bool(j and j.cal)
        guided=bool(calibrating or self.preparing_until)
        self.switch_mode(guided)
        use=bool(self.profile and ready and not calibrating)
        r=adjusted(raw,self.profile) if use else raw
        status=r.get('status','')
        if self.profile is not self.needle_profile:
            self.needle=Needle()
            self.needle_profile=self.profile
        needle=self.needle
        bearing=None
        self.motion.pose(r if use and not guided else None)
        if not guided:
            needle.advance(self.motion.snapshot(now) if use else None)
            if ready and needle.key!=r['monotonic_ns']:
                stamp=self.motion.at(r['monotonic_ns']) if use else None
                needle.observe(r,self.profile['radius_uT'] if use else None,stamp)
            bearing=needle.draw(now,ready)
        paused=needle.state=='paused'
        warn=not use or paused or needle.state=='caution' or needle.cause=='no_accel'
        heading='—'
        if paused:heading='Paused'
        elif bearing is not None:
            sector=('N','NE','E','SE','S','SW','W','NW')[int((bearing+22.5)//45)%8]
            heading=f'≈ {bearing}°  {sector}'
        if self.opaque==paused:
            self.opaque=not paused
            self.image.set_opacity(.43 if paused else 1.)
        self.dial_warn=warn
        if not guided:
            self.write('title','Daisy Compass',24)
            msg='Uncalibrated'
            if not ready:msg='Waiting for sensor…' if not self.fault else 'No data · retrying'
            elif paused:
                msg={'tilted':'Tilt too steep','interference':'Strong interference','moving':'Hold steady',
                     'weak_horizontal':'Heading unavailable','sensor':'No data · retrying'}.get(needle.cause,'Keep the screen level')
            elif use and needle.state=='caution':msg='Interference · estimate'
            elif use and needle.cause=='trial':msg='Magnetic heading'
            elif status=='no_accel' and use:msg='Keep the screen level'
            elif status=='moving':msg='Hold steady'
            elif status=='tilted':msg='Tilt too steep'
            elif status=='high_field':msg='Strong field · low accuracy'
            elif status=='low_field':msg='Weak field · low accuracy'
            elif bearing is None:msg='Heading unavailable'
            self.write('alert',msg,17,GOLD if warn else SOFT)
            self.write('course',heading,29)
            def fmt(v):return f'{v:.1f}'.replace('-','−')
            self.write('field',fmt(r['field_uT'])+' µT' if ready else '— µT',33,TEAL)
            for axis in 'xyz':
                self.write(axis+'t',axis.upper(),16,SOFT)
                self.write(axis,fmt(r['screen_'+axis+'_uT']) if ready else '—',20)
            note='Hold the phone face up'
            if paused:note='Last direction held' if bearing is not None else 'Waiting for a stable signal'
            elif use:note='Raw field   '+fmt(raw['field_uT'])+' µT'
            self.write('note',note,16,SOFT,False)
        info='Calibration on' if use else 'Ready to record' if ready else 'Connecting…'
        hue=WHITE
        fraction=0
        caption='Record · 2 min'
        footer=''
        guide=''
        tail='Saved on this phone' if not use else 'Calibration on for this session'
        if guided:
            # Use the exact origin used for every CSV timestamp, independent of draw rate.
            ns=time.monotonic_ns()
            prep=bool(self.preparing_until)
            elapsed=ns-(self.preparing_until if prep else j.start_ns)
            step,axis,frame,secs,action=guide3d.cue(elapsed)
            mm,ss=divmod(max(0,60-elapsed//guide3d.SECOND),60)
            try:self.frames.show(self.animation,self.scale,step,frame,elapsed)
            except Exception as e:
                print('frame failed',str(e)[:110],flush=True)
                self.failure='Guide unavailable'
                self.preparing_until=0
                if j:self.finish('animation-error')
                self.hold_until=now+45
                return True
            self.write('title','Get ready' if prep else guide3d.NAMES[axis],23)
            self.write('alert',guide3d.GRIP[axis] if ready else 'Sensor disconnected',17,WHITE if ready else CORAL)
            self.write('action','Face up · USB near you' if prep else action,22,TEAL)
            self.write('note','Hold at the yellow dots' if axis!=2 else 'Keep it flat like a tabletop',16,SOFT,False)
            if prep:
                info=f'Starting in {max(1,math.ceil(-elapsed/1e9))} s'
                hue=GOLD
                caption='Cancel'
                fraction=1-max(0,-elapsed)/guide3d.INTRO
                guide='First, flip forward'
                footer='Follow the animation'
                tail='Recording starts automatically'
            else:
                info=f'Step {step+1} of 6    ·    {secs} s left'
                hue=TEAL
                fraction=(elapsed%guide3d.STEP)/guide3d.STEP
                guide=guide3d.NEXT[axis] if step<5 else 'Final turn'
                footer=f'Time left   {mm}:{ss:02d}'
                tail=f'●  Recording    ·    {len(j.measurements)} samples'
                caption='Tap again to stop' if now<self.stop_limit else 'Stop'
        elif j:
            remaining=max(0,(j.end_ns-time.monotonic_ns())/1e9)
            mm,ss=divmod(math.ceil(remaining),60)
            info=f'●  Recording    {mm}:{ss:02d}'
            hue=CORAL
            fraction=max(0,1-remaining/j.seconds)
            caption='Tap again to stop' if now<self.stop_limit else 'Stop'
            tail=f'{len(j.measurements)} samples  ·  Auto-stop'
            guide='Saving on device'
            footer='Stops after two minutes' if DURATION==120 else 'Test'
        elif self.failure:
            info=self.failure
            hue=CORAL
            tail='Check free space'
        elif self.done:
            full=self.done['coverage_ok']
            fraction=1 if full else 0
            info='Saved  ·  2:00' if full and DURATION==120 else 'Recording saved'
            hue=TEAL if full else GOLD
            tail=f"{self.done['sample_count']} samples  ·  Daisy-Compass"
            caption='Record again'
            trial=self.done.get('calibration')
            if trial:
                caption='Record · 2 min'
                if trial['accepted']:
                    info='Calibration accepted'
                    tail='Saved · on for this session'
                    hue=TEAL
                else:
                    info={'coverage':'Rotate on all axes','rank':'Rotate on all axes','short':'Incomplete run',
                          'repeat':'Turns differ'}.get(trial['reason'],'Field unstable')
                    tail='Saved · calibration unchanged'
                    hue=GOLD
        reuse=bool(self.available and not self.profile and not self.done and not self.failure and not guided and not j and ready)
        self.reuse.set_visible(reuse)
        self.bar.set_visible(not reuse)
        self.labels['counter'].set_visible(not reuse)
        self.bar.set_fraction(fraction)
        self.write('counter',info,22,hue)
        self.write('foot',footer,16,SOFT,False)
        self.write('guide',guide,22,WHITE)
        self.write('tail',tail,14,SOFT,False)
        self.cal_button.set_visible(not (j or guided))
        self.cal_button.set_sensitive(bool(ready and not (j or guided)))
        if self.button.get_child().get_text()!=caption:
            self.button.get_child().set_text(caption)
            self.button.get_accessible().set_name(caption)
            self.button.get_child().show()
        name='stop' if j or guided else 'start'
        if self.button.get_name()!=name:self.button.set_name(name)
        self.button.set_sensitive(bool(j or guided or ready))
        if REPORT_STATE and now>self.status_at:
            self.status_at=now+.8
            state=dict(pid=os.getpid(),utc=time.time(),ready=ready,wh=self.wh,active=self.win.is_active(),
                       button=[self.button.get_child().get_text(),self.button.get_allocated_width(),self.button.get_allocated_height()],
                       dial=self.image.get_allocated_width(),scale=self.scale,
                       hold=self.display.cookie is not None,count=self.n,saved=self.done,
                       recording=len(j.measurements) if j else None,field=r.get('field_uT'),
                       tilt=r.get('tilt_deg'),cal=calibrating,trial=use,
                       guide=self.frames.key if self.frames and guided else None,preparing=bool(self.preparing_until),
                       frame=FRAME,profile_source=self.profile.get('source_csv') if self.profile else None,
                       heading=bearing if not paused else None,restorable=reuse,magnetic_status=status,
                       pointer_state=needle.state,rejected=needle.rejected,lost=needle.lost,
                       motion=self.motion.stats(),display=self.display_stats(),
                       err=self.failure or self.fault)
            try:
                tmp=RUNTIME/'daisy-compass-state.tmp'
                tmp.write_text(json.dumps(state))
                os.replace(tmp,RUNTIME/'daisy-compass-state.json')
            except OSError:pass
        return True

class App(Gtk.Application):
    ui=None
    def do_activate(self):
        if self.ui:self.ui.win.present()
        else:
            try:self.ui=Monitor(self)
            except Exception:
                import traceback
                traceback.print_exc()
                self.quit()
    def do_shutdown(self):
        try:
            if self.ui:self.ui.shutdown()
        finally:Gtk.Application.do_shutdown(self)

if __name__=='__main__':
    os.umask(0o077)
    GLib.set_prgname('org.daisy.Compass')
    GLib.set_application_name('Daisy Compass')
    sys.exit(App(application_id='org.daisy.Compass',flags=Gio.ApplicationFlags.FLAGS_NONE).run(['org.daisy.Compass']))
