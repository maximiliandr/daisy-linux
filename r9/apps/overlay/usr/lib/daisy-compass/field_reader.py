#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Daisy native IIO magnetic samples. No access to a raw I2C device or to network sockets."""
from contextlib import contextmanager
from pathlib import Path
import json,os,select,signal,socket,struct,sys,threading,time
sys.path.insert(0,str(Path(__file__).resolve().parent))
from field_setup import match,read,need,LINK,TAG,XYZ

SCAN=struct.Struct('<3h2xq')
ACC=Path('/run/daisy-compass-iio/accel')
FIELDS=('in_magn_x','in_magn_y','in_magn_z','in_timestamp')
def write(p,v):
    p.write_text(str(v)+'\n')

@contextmanager
def tilt():
    folder=ACC.resolve(strict=True)
    need(folder.parent==Path('/sys/devices/platform/i2c-sensors/i2c-0/0-006a'),'imu path')
    need(read(folder/'name')=='lsm6dsl_accel','accelerometer type')
    need(read(folder/'mount_matrix').replace(' ','')=='-1,0,0;0,-1,0;0,0,1','acceleration axes')
    hz=folder/'sampling_frequency'
    busy=folder/'buffer/enable'
    scale=float(read(folder/'in_accel_scale'))
    need(.0001<scale<.01,'acceleration scale')
    prior=read(hz)
    latest=[(0,(None,None,None))]
    stop=threading.Event()
    def update():
        while not stop.is_set():
            start=time.monotonic_ns()
            try:
                # Daisy board orientation measured with the earpiece up.
                samples=tuple(round(int(read(folder/('in_accel_'+axis+'_raw')))*scale,5) for axis in XYZ)
            except (OSError,ValueError):
                return
            if time.monotonic_ns()-start>240000000:return
            latest[0]=(start,samples)
            stop.wait(.060)
    worker=None
    changed=False
    try:
        if float(prior)==12.5 and read(busy)=='0':
            try:
                write(hz,416)
                changed=True
                worker=threading.Thread(target=update,daemon=True)
                worker.start()
            except OSError:pass
        yield latest
    finally:
        stop.set()
        if worker and worker.is_alive():worker.join(.45)
        if changed and float(read(hz))==416 and read(busy)=='0':write(hz,prior)

@contextmanager
def field_buffer():
    p=match()
    need((LINK/'sensor').resolve(strict=True)==p,'stale mapping')
    clock=LINK/'timer'
    need(read(clock/'name')==TAG,'timer identity')
    rate=clock/'sampling_frequency'
    need(read(p/'buffer/watermark')=='1','watermark')
    bits=['scan_elements/'+k+'_en' for k in FIELDS]
    for i,k in enumerate(FIELDS):
        ch='scan_elements/'+k
        need(int(read(p/(ch+'_index')))==i,'scan order')
        need(read(p/(ch+'_type'))==('le:s16/16>>0' if i<3 else 'le:s64/64>>0'),'scan type')
    keys=['buffer/enable','trigger/current_trigger','buffer/length','current_timestamp_clock']+bits
    state={k:read(p/k) for k in keys}
    need(state['buffer/enable']=='0' and state['trigger/current_trigger']=='' and
         all(state[b]=='0' for b in bits),'device busy')
    fd=None
    try:
        if float(read(rate))!=10.:write(rate,10)
        need(float(read(rate))==10.,'sample rate')
        write(p/'current_timestamp_clock','monotonic')
        write(p/'buffer/length',16)
        for b in bits:write(p/b,1)
        write(p/'trigger/current_trigger',TAG)
        need(read(p/'trigger/current_trigger')==TAG,'trigger mismatch')
        fd=os.open('/dev/daisy-compass-field',os.O_RDONLY|os.O_NONBLOCK|os.O_NOFOLLOW|os.O_CLOEXEC)
        node=os.fstat(fd).st_rdev
        need(read(p/'dev')==f'{os.major(node)}:{os.minor(node)}','wrong device')
        write(p/'buffer/enable',1)
        need(read(p/'buffer/enable')=='1','buffer disabled')
        yield fd
    finally:
        signal.signal(signal.SIGTERM,signal.SIG_IGN)
        errors=[]
        for key,v in state.items():
            try:
                if read(p/key)!=v:write(p/key,v)
                if read(p/key)!=v:errors.append(key)
            except OSError:errors.append(key)
        if fd is not None:os.close(fd)
        need(not errors,'could not restore '+repr(errors))

def serve(conn):
    with field_buffer() as fd,tilt() as latest:
        seq=0
        previous=0
        while True:
            ready=select.select([fd,conn],[],[],1.25)[0]
            if not ready or conn in ready:return
            try:data=os.read(fd,16*SCAN.size)
            except BlockingIOError:continue
            need(data and len(data)%SCAN.size==0,'incomplete record')
            for x,y,z,stamp in SCAN.iter_unpack(data):
                now=time.monotonic_ns()
                if not (stamp>previous and 0<=now-stamp<180000000):continue
                if max(abs(x),abs(y),abs(z))>=32752:continue
                t,acc=latest[0]
                if abs(t-stamp)>160000000:acc=(None,None,None)
                row=[seq,stamp,time.time_ns()-(now-stamp),x,y,z,*acc]
                conn.sendall(json.dumps(row,separators=(',',':'),allow_nan=False).encode('ascii')+b'\n')
                previous=stamp
                seq+=1

def stop(*_):raise SystemExit
if __name__=='__main__':
    signal.signal(signal.SIGTERM,stop)
    try:
        with socket.socket(fileno=0) as sock:
            sock.settimeout(1.)
            serve(sock)
    except (BrokenPipeError,ConnectionResetError,socket.timeout):pass
