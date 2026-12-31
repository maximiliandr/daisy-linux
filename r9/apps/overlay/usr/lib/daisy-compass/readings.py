# SPDX-License-Identifier: GPL-2.0-only
"""Math and local CSV journal. Axes follow the portrait display, top edge forward."""
from datetime import datetime, timezone
from pathlib import Path
import csv
import json
import math
import os
import statistics
import time
from calibration import estimate

COLS=('elapsed_s','utc_ns','monotonic_ns','seq','raw_x','raw_y','raw_z',
      'screen_x_uT','screen_y_uT','screen_z_uT','field_uT','acc_x_mps2','acc_y_mps2',
      'acc_z_mps2','tilt_deg','azimuth_deg','flat_deg','status')
EXTENDED=('trial_field_uT','trial_course_deg','trial_status')
MAG_STEP=0.15
FRAME='daisy-portrait-v2'
LEGACY='Y,-X,Z for portrait display. Magnetic estimates only. No offset or declination applied.'
DESCRIPTION='-Y,X,Z for physical portrait. Raw magnetic data plus separate trial columns. No declination.'
SOURCE='AK09918 WIA=48 0c single measurement, 0.15 uT/count'

def screen_field(x,y,z):
    return -y*MAG_STEP,x*MAG_STEP,z*MAG_STEP

def stream_sample(row):
    # The IIO reader returns sensor counts and portrait acceleration in SI units.
    return calculate(row)

def axis_sign(meta):
    if meta.get('frame')==FRAME and meta.get('axes')==DESCRIPTION:return 1
    if 'frame' not in meta and meta.get('axes')==LEGACY:return -1
    raise ValueError('unknown recording axes')

def reload_trial(folder=None):
    """Validate the most recent good calibration against raw CSV under the owner account."""
    import re
    folder=Path(folder) if folder is not None else Path.home()/'Documents'/'Daisy-Compass'
    if folder.is_symlink() or not folder.is_dir():return None
    for doc in sorted(folder.glob('cal-*.json'),reverse=True)[:16]:
        if not re.fullmatch(r'cal-\d{8}-\d{6}-\d{6}\.json',doc.name):continue
        try:
            raw=doc.with_suffix('.csv')
            if any(f.is_symlink() or not f.is_file() or f.stat().st_size>600000 for f in (doc,raw)):continue
            meta=json.loads(doc.read_text('utf8'))
            if (not meta.get('calibration',{}).get('accepted') or not meta.get('coverage_ok')
                or meta.get('reason')!='timer' or meta.get('requested_s')!=60 or meta.get('source')!=SOURCE):continue
            sign=axis_sign(meta)
            data=[]
            prev=None
            with raw.open('r',encoding='utf8',newline='') as f:
                for row in csv.DictReader(f):
                    t=float(row['elapsed_s'])
                    vals=[int(row['raw_'+k]) for k in 'xyz']
                    if not 0<=t<60 or (prev is not None and not 0<t-prev<.9) or max(map(abs,vals))>32752:raise ValueError('rows')
                    v=tuple(round(x,3) for x in screen_field(*vals))
                    if any(not math.isclose(float(row['screen_'+k+'_uT']),a*m,abs_tol=.00001)
                           for k,a,m in zip('xyz',v,(sign,sign,1))):raise ValueError('axes')
                    data.append((t,*v))
                    prev=t
            if len(data)!=meta.get('sample_count') or not 480<=len(data)<=670 or data[-1][0]-data[0][0]<59.25:continue
            trial=estimate(data,True)
            if not trial.get('accepted'):continue
            c=meta['calibration']
            want=[s*float(v) for s,v in zip((sign,sign,1),c['center_uT'])]
            if not math.dist(trial['center_uT'],want)<.002 or not abs(trial['radius_uT']-float(c['radius_uT']))<.002:continue
            return dict(trial,source_csv=raw.name)
        except (OSError,ValueError,IndexError,KeyError,OverflowError,TypeError,AttributeError,csv.Error):
            continue
    return None


def calculate(row,center=None):
    seq,ns,utc,x,y,z,ax,ay,az=row
    bx,by,bz=screen_field(x,y,z)
    if center is not None:
        bx,by,bz=bx-center[0],by-center[1],bz-center[2]
    b=math.hypot(bx,by,bz)
    flat=math.degrees(math.atan2(-bx,by))%360 if math.hypot(bx,by)>0.2 else None
    heading=tilt=None
    acc_ok=False
    if ax is not None and ay is not None and az is not None:
        force=math.hypot(ax,ay,az)
        if force>0.15:
            axn,ayn,azn=ax/force,ay/force,az/force
            tilt=math.degrees(math.acos(max(-1,min(1,azn))))
            acc_ok=7.6<=force<=12.0
            # Project the top edge onto the horizontal plane and construct its right vector.
            length=math.hypot(axn,azn)
            if length>.25:
                fwd=(by-ayn*(bx*axn+by*ayn+bz*azn))/length
                right=(bx*azn-bz*axn)/length
                if math.hypot(fwd,right)>1.0:
                    heading=math.degrees(math.atan2(-right,fwd))%360
    if b>70: flag='high_field'
    elif b<20: flag='low_field'
    elif tilt is None: flag='no_accel'
    elif tilt>50: flag='tilted'
    elif not acc_ok: flag='moving'
    elif heading is None: flag='weak_horizontal'
    else: flag='uncalibrated' if center is None else 'trial'
    return dict(zip(COLS[1:],(utc,ns,seq,x,y,z,round(bx,3),round(by,3),round(bz,3),round(b,4),ax,ay,az,
                 round(tilt,2) if tilt is not None else '',round(heading,2)%360 if heading is not None else '',
                 round(flat,2)%360 if flat is not None else '',flag)))

def adjusted(record,profile):
    if not profile:return record
    row=tuple(record[k] for k in ('seq','monotonic_ns','utc_ns','raw_x','raw_y','raw_z',
                                  'acc_x_mps2','acc_y_mps2','acc_z_mps2'))
    out=calculate(row,profile['center_uT'])
    if abs(out['field_uT']-profile['radius_uT'])>max(8.,.2*profile['radius_uT']):
        out['status']='disturbed'
    return out

class Journal:
    def __init__(self,seconds=120,bench=False,cal=False,profile=None):
        self.seconds=seconds
        self.cal=cal
        self.profile=profile if not cal else None
        self.vectors=[]
        self.base=Path.home()/'Documents'/'Daisy-Compass'
        self.base.mkdir(mode=0o700,parents=True,exist_ok=True)
        if self.base.is_symlink():
            raise OSError("unexpected folder")
        self.measurements=[]
        self.first_ns=self.last_ns=None
        self.largest_gap=0
        self.counts={}
        self.next_flush=0
        stamp=datetime.now().strftime('%Y%m%d-%H%M%S-%f')
        self.name=('check-' if bench else 'cal-' if cal else 'walk-')+stamp
        self.path=self.base/(self.name+'.csv')
        self.fd=self.path.open('x',encoding='utf8',newline='')
        self.writer=csv.DictWriter(self.fd,fieldnames=COLS+EXTENDED)
        self.writer.writeheader()
        self.fd.flush()
        self.start_ns=time.monotonic_ns()
        self.end_ns=self.start_ns+int(seconds*1e9)
        self.start_utc=datetime.now(timezone.utc).isoformat()
    def push(self,rec):
        ns=rec['monotonic_ns']
        if not self.start_ns<=ns<self.end_ns or (self.last_ns is not None and ns<=self.last_ns):
            return
        elapsed=(ns-self.start_ns)/1e9
        written=dict(rec,elapsed_s=round(elapsed,6))
        if self.cal:
            self.vectors.append((elapsed,rec['screen_x_uT'],rec['screen_y_uT'],rec['screen_z_uT']))
        if self.profile:
            trial=adjusted(rec,self.profile)
            written.update(trial_field_uT=trial['field_uT'],
                           trial_course_deg=trial['azimuth_deg'] if trial['status']=='trial' else '',
                           trial_status=trial['status'])
        self.writer.writerow(written)
        if elapsed>=self.next_flush:
            self.fd.flush()
            self.next_flush=elapsed+1
        if self.last_ns is not None:
            self.largest_gap=max(self.largest_gap,(ns-self.last_ns)/1e6)
        else:
            self.first_ns=ns
        self.last_ns=ns
        self.measurements.append(rec['field_uT'])
        flag=rec['status']
        self.counts[flag]=self.counts.get(flag,0)+1
    def finish(self,why):
        elapsed=(time.monotonic_ns()-self.start_ns)/1e9
        try:
            self.fd.flush()
            os.fsync(self.fd.fileno())
        finally:
            self.fd.close()
        n=len(self.measurements)
        span=(self.last_ns-self.first_ns)/1e9 if n else 0
        ok=bool(why=='timer' and n>=self.seconds*8 and span>=self.seconds-.75 and self.largest_gap<900)
        out=dict(sample_count=n,reason=why,coverage_ok=ok,elapsed_s=round(elapsed,3),
                 requested_s=self.seconds,span_s=round(span,3),max_gap_ms=round(self.largest_gap,2),
                 started_utc=self.start_utc,rate_hz=round((n-1)/span,3) if span else 0,
                 flags=self.counts,source=SOURCE,frame=FRAME,axes=DESCRIPTION)
        if self.cal:
            out['calibration']=estimate(self.vectors,ok)
            if hasattr(self,'guide_stats'):out['guide']=self.guide_stats
        if self.profile:
            out['applied_trial']=self.profile
        if n:
            out.update(min_uT=min(self.measurements),median_uT=statistics.median(self.measurements),max_uT=max(self.measurements))
        with self.path.with_suffix('.json').open('x',encoding='utf8') as f:
            json.dump(out,f,indent=2)
            f.write('\n')
        return out
