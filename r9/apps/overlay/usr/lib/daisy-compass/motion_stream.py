# SPDX-License-Identifier: GPL-2.0-only
"""Read the optional motion stream. No sensor configuration from the UI."""
from collections import deque
import math,os,socket,statistics,struct,threading,time
PACK=struct.Struct('<qfff')
PATH='/run/daisy-compass-gyro.sock'

class Motion:
    def __init__(self,stop):
        self.stop=stop
        self.axis=None
        self.last=(None,0.,0.,None)
        self.present=False
        self.total=0
        self.gaps=0
        self.max_gap=0.
        self.last_t=None
        self.start_t=None
        self.worker=None
        self.reason='unavailable'
        self.attempts=0
        self.first_ms=None
        self.relative=0.
        self.count=0
        self.trail=deque(maxlen=40)
    def start(self):
        if self.worker is not None or not os.path.exists(PATH):return
        self.worker=threading.Thread(target=self.read,daemon=True)
        self.worker.start()
    def pose(self,rec):
        if rec is None or rec['tilt_deg']=='' or rec['tilt_deg']>50:
            self.axis=None
            return
        x,y,z=(rec['acc_'+k+'_mps2'] for k in 'xyz')
        norm=math.hypot(x,y,z)
        p=x*x+z*z
        if p<20 or not 7.6<norm<12.:
            self.axis=None
            return
        # Heading of the top edge. Project the angular velocity perpendicular
        # to the forward axis onto up, with clockwise positive.
        self.axis=(rec['monotonic_ns'],x*norm/p,z*norm/p)
    def read(self):
        while not self.stop.is_set() and os.path.exists(PATH):
            try:
                with socket.socket(socket.AF_UNIX,socket.SOCK_STREAM) as conn:
                    # A cold start loads three R8 modules. Keep this wait in the
                    # reader thread. The magnetic heading stays usable throughout.
                    self.attempts+=1
                    start=time.monotonic_ns()
                    conn.settimeout(7.)
                    conn.connect(PATH)
                    self.reason='settling'
                    history=deque(maxlen=70)
                    prev=None
                    bias=None
                    self.last_t=None
                    self.start_t=None
                    self.total=0
                    self.trail.clear()
                    with conn.makefile('rb') as f:
                        while not self.stop.is_set():
                            rec=f.read(PACK.size)
                            if len(rec)!=PACK.size:raise OSError('end of stream')
                            t,x,y,z=PACK.unpack(rec)
                            if not 0<=time.monotonic_ns()-t<150_000_000:continue
                            if self.last_t and t<=self.last_t:continue
                            if self.total==0:
                                self.present=True
                                self.first_ms=round((time.monotonic_ns()-start)/1e6,1)
                                conn.settimeout(1.5)
                            self.total+=1
                            self.count+=1
                            if self.start_t is None:self.start_t=t
                            dt=(t-self.last_t)/1e9 if self.last_t else 0.
                            self.last_t=t
                            self.max_gap=max(self.max_gap,dt*1000)
                            if dt>.04:
                                self.gaps+=1
                                self.trail.clear()
                            if not all(math.isfinite(k) and abs(k)<600 for k in (x,y,z)):
                                prev=None
                                continue
                            if bias is None:
                                # Obtain a per-session offset only during a quiet interval.
                                if max(abs(x),abs(y),abs(z))>3.2:history.clear()
                                else:history.append((x,y,z))
                                if len(history)<history.maxlen:continue
                                axes=list(zip(*history))
                                if max(max(v)-min(v) for v in axes)>.8:continue
                                bias=tuple(statistics.median(v) for v in axes)
                                self.reason='ready'
                            wx,wy,wz=x-bias[0],y-bias[1],z-bias[2]
                            if max(abs(wx),abs(wy),abs(wz))<.21:
                                bias=tuple(b+.002*e for b,e in zip(bias,(wx,wy,wz)))
                            up=self.axis
                            if up is None or not -30_000_000<t-up[0]<350_000_000:
                                self.last=(None,self.relative,0.,bias)
                                self.trail.clear()
                                prev=None
                                continue
                            speed=-(wx*up[1]+wz*up[2])
                            if abs(speed)<.14:speed=0.
                            if prev is not None and 0.<dt<=.04:
                                self.relative+=(speed+prev)*.5*dt
                            prev=speed
                            self.trail.append((t,self.relative,speed))
                            self.last=(t,self.relative,speed,bias)
            except OSError:
                self.reason='disconnected'
            finally:
                self.present=False
                self.last=(None,self.relative,0.,None)
            self.stop.wait(2.)
    def snapshot(self,now):
        stamp,value,speed,bias=self.last
        if stamp is None or not -.025<=now-stamp*1e-9<.060:return None
        # Only bridge the sub-frame gap since the latest gyro sample.
        age=max(0.,min(.018,now-stamp*1e-9))
        return value+speed*age
    def at(self,stamp):
        """Relative orientation at the acquisition time of a magnetic reading."""
        samples=tuple(self.trail)
        if not samples or stamp<samples[0][0] or stamp-samples[-1][0]>20_000_000:return None
        for t,v,w in reversed(samples):
            if t<=stamp:return v+w*((stamp-t)*1e-9)
        return None
    def stats(self):
        first,last,n=self.start_t,self.last_t,self.total
        hz=(n-1)*1e9/(last-first) if last and first and last>first else 0.
        return dict(hz=round(hz,2),connected=self.present,samples=self.count,reason=self.reason,
                    attempts=self.attempts,first_ms=self.first_ms,
                    gap_max=round(self.max_gap,2),gaps=self.gaps,bias=[round(x,3) for x in self.last[-1] or ()],degrees=round(self.relative,2))
