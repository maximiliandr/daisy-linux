# SPDX-License-Identifier: GPL-2.0-only
"""Circular damping and quality hysteresis for the screen only. Never edit samples."""
from collections import deque
from math import exp

def arc(to,origin):
    return (to-origin+180.)%360.-180.

class Needle:
    def __init__(self):
        self.key=None
        self.target=self.drawn=self.number=None
        self.clock=self.previous=None
        self.state='waiting'
        self.cause=''
        self.ratio=None
        self.warning=False
        self.good=0
        self.clean=0
        self.held=0
        self.rejected=0
        self.lost=0
        self.history=deque(maxlen=4)
        self.trend=0.
        self.last_valid=None
        self.was_ready=False
        self.last_tilt=None
        self.gyro=False
        self.last_motion=None
        self.swept=0.
        self.anchor=None
        self.agree=self.opposed=0
        self.disabled=False

    def advance(self,value):
        """Follow rotation between magnetic readings, including across north."""
        old=self.last_motion
        self.last_motion=value
        self.gyro=False
        if self.disabled or old is None or value is None or self.state not in ('live','caution'):return
        delta=value-old
        if abs(delta)>30.:return
        self.gyro=True
        if abs(delta)<1.e-6:return
        self.swept+=abs(delta)
        self.target=(self.target+delta)%360.
        if self.drawn is not None:self.drawn=(self.drawn+delta)%360.
        self.history=deque(((a+delta)%360. for a in self.history),maxlen=4)

    def align(self,heading,at,stamp):
        # Compare independent sensors only over clear, substantial turns.
        if not self.gyro or at is None or self.warning:
            self.anchor=None
            return heading
        if self.anchor is not None:
            before,old,t=self.anchor
            a,b=arc(heading,before),at-old
            if stamp-t>.6 or abs(b)>75:
                self.anchor=None
            elif abs(b)>=12 and abs(a)>=6:
                if a*b>0:self.agree+=1
                else:self.opposed+=1
                self.anchor=None
                if self.opposed>=3 and not self.agree:
                    self.disabled=True
                    self.gyro=False
                    return heading
        if self.anchor is None:self.anchor=heading,at,stamp
        delta=self.last_motion-at
        return (heading+delta)%360. if abs(delta)<25 else heading

    def pause(self,reason):
        self.held+=1
        self.rejected+=1
        self.good=0
        self.history.clear()
        self.trend=0.
        self.cause=reason
        # Taps or a missing single sample must not erase or re-point the arrow.
        if self.target is None or self.held>=3 or reason in ('interference','sensor'):
            self.state='paused'

    def observe(self,r,radius=None,at=None):
        ts=r['monotonic_ns']*1e-9
        if self.key==r['monotonic_ns']:return
        self.key=r['monotonic_ns']
        dt=.1 if self.previous is None else max(.02,min(.22,ts-self.previous))
        self.previous=ts
        status=r['status']
        heading=r['azimuth_deg']
        flat=r['flat_deg']
        if radius is not None:
            rel=abs(r['field_uT']-radius)/max(8.,.2*radius)
            self.ratio=rel if self.ratio is None else (self.ratio*.78+rel*.22)
            if rel>=1. or self.ratio>.96:
                self.warning=True
                self.clean=0
            elif self.warning:
                self.clean=self.clean+1 if rel<.92 and self.ratio<.82 else 0
                if self.clean>=3:self.warning=False
            # Keep a clearly marked approximate bearing at the edge of the
            # tolerance. Strong distortion freezes the last usable direction.
            if rel>1.45 or r['field_uT']<20 or r['field_uT']>70:
                return self.pause('interference')
            if r['tilt_deg']!='' and r['tilt_deg']>50:return self.pause('tilted')
            if status=='moving':return self.pause('moving')
            if status=='weak_horizontal':return self.pause('weak_horizontal')
            if r['tilt_deg']=='':
                if self.last_tilt is not None and ts-self.last_tilt<.55:return self.pause('no_accel')
                heading=flat
            else:self.last_tilt=ts
        elif heading=='':heading=flat
        if heading=='':return self.pause('weak_horizontal')
        if radius is not None:heading=self.align(heading,at,ts)
        self.held=0
        self.good+=1
        if self.state=='paused' and self.target is not None and self.good<3:return
        if self.last_valid is None or ts-self.last_valid>.75:
            self.target=heading
            self.history.clear()
            self.trend=0.
        else:
            d=arc(heading,self.target)
            # A single noisy reading has little weight. Successive readings
            # in the same direction give the pointer a much shorter time constant.
            previous=arc(self.history[-1],self.target) if self.history else 0.
            if len(self.history)>=2 and d*previous>0 and abs(d)>5 and abs(previous)>1.25:
                self.trend=min(1.,max(self.trend,abs(d)/9.))
            else:self.trend*=.56
            # With a live gyro, only correct its slow drift from the magnetic
            # reference. A turn is already represented by advance().
            alpha=1-exp(-dt/(1.25 if self.gyro else .65))
            alpha+=self.trend*((.26 if self.gyro else .92)-alpha)
            if abs(d)>43 and abs(previous)<18:alpha=min(alpha,.04)
            self.target=(self.target+alpha*d)%360
        self.history.append(heading)
        self.last_valid=ts
        self.state='caution' if self.warning else 'live'
        self.cause='interference' if self.warning else status

    def draw(self,now,ready=True):
        if not ready and self.was_ready:
            self.lost+=1
            self.pause('sensor')
        self.was_ready=ready
        if self.target is None:return None
        if self.drawn is None or self.clock is None or now-self.clock>.5:
            self.drawn=self.target
        else:
            dt=max(0.,now-self.clock)
            decay=.18 if self.gyro else (.062 if abs(arc(self.target,self.drawn))>2. else .105)
            self.drawn=(self.drawn+arc(self.target,self.drawn)*(1-exp(-dt/decay)))%360
        self.clock=now
        if self.number is None or abs(arc(self.drawn,self.number))>=.84:
            self.number=round(self.drawn)%360
        return self.number
