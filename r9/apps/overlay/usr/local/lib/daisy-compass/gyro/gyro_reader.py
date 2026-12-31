#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read-only, on-demand gyro stream for Daisy. Never loads modules or changes the boot image."""
from pathlib import Path
import math,os,select,signal,socket,struct,sys,time
from contextlib import contextmanager

ROOT=Path('/sys/bus/iio/devices')
DEV=(Path('/run/daisy-compass-iio')/'gyro').resolve(strict=True)
CHIP=Path('/sys/devices/platform/i2c-sensors/i2c-0/0-006a')
NAME='daisy-compass-100hz'
SCAN=struct.Struct('<3h2xq')
PACK=struct.Struct('<qfff')
CH=('in_anglvel_x','in_anglvel_y','in_anglvel_z','in_timestamp')

def require(condition,msg):
    if not condition:raise RuntimeError(msg)
def get(name):
    return (DEV/name).read_text().strip()
def set_value(name,val):
    (DEV/name).write_text(str(val)+'\n')

@contextmanager
def session():
    require(b'xiaomi,daisy' in Path('/sys/firmware/devicetree/base/compatible').read_bytes().split(b'\0'),'Daisy only')
    require(DEV.parent==CHIP and (ROOT/DEV.name).resolve(strict=True)==DEV,'gyro location')
    require(get('mount_matrix').replace(' ','')=='-1,0,0;0,-1,0;0,0,1','gyro axes')
    require(get('name')=='lsm6dsl_gyro' and get('buffer/watermark')=='1','gyro identity')
    trigger,=[t for t in ROOT.glob('trigger*') if (t/'name').read_text().strip()==NAME]
    require(float((trigger/'sampling_frequency').read_text())==100.,'unexpected trigger')
    rate=math.degrees(float(get('in_anglvel_scale')))
    require(.001<rate<.1,'gyro scale')
    for index,key in enumerate(CH):
        require(int(get('scan_elements/'+key+'_index'))==index,'scan order')
        require(get('scan_elements/'+key+'_type')==('le:s16/16>>0' if index<3 else 'le:s64/64>>0'),'scan layout')
    channels=['scan_elements/'+k+'_en' for k in CH]
    fields=['buffer/enable','trigger/current_trigger','buffer/length','current_timestamp_clock','sampling_frequency']+channels
    saved={k:get(k) for k in fields}
    require(saved['buffer/enable']=='0' and not saved['trigger/current_trigger']
            and all(saved[k]=='0' for k in channels),'busy gyro')
    fd=None
    try:
        set_value('sampling_frequency',208)
        set_value('current_timestamp_clock','monotonic')
        set_value('buffer/length',64)
        for k in channels:set_value(k,1)
        set_value('trigger/current_trigger',NAME)
        require(get('trigger/current_trigger')==NAME and float(get('sampling_frequency'))==208.,'trigger setup')
        fd=os.open('/dev/daisy-compass-gyro',os.O_RDONLY|os.O_NONBLOCK|os.O_CLOEXEC|os.O_NOFOLLOW)
        dev=os.fstat(fd).st_rdev
        require(get('dev')==f'{os.major(dev)}:{os.minor(dev)}','gyro node')
        set_value('buffer/enable',1)
        require(get('buffer/enable')=='1','not enabled')
        yield fd,rate
    finally:
        # Signals may arrive before all fields were set. Always disable before detaching.
        signal.signal(signal.SIGTERM,signal.SIG_IGN)
        errors=[]
        for k,v in saved.items():
            try:
                if get(k)!=v:set_value(k,v)
                if get(k)!=v:errors.append(k)
            except OSError as exc:errors.append(str(exc))
        if fd is not None:os.close(fd)
        if errors:raise RuntimeError('restore '+repr(errors))

def stop(*args):raise SystemExit
def main(conn):
    with session() as (fd,rate):
        start=time.monotonic_ns()+300_000_000
        prev=0
        while True:
            active=select.select([fd,conn],[],[],.5)[0]
            if not active or conn in active:return
            try:data=os.read(fd,SCAN.size*32)
            except BlockingIOError:continue
            require(data and len(data)%SCAN.size==0,'invalid scan')
            values=bytearray()
            for x,y,z,t in SCAN.iter_unpack(data):
                if t<start or t<=prev or not 0<=time.monotonic_ns()-t<120_000_000:continue
                values+=PACK.pack(t,x*rate,y*rate,z*rate)
                prev=t
            if values:conn.sendall(values)

if __name__=='__main__':
    signal.signal(signal.SIGTERM,stop)
    try:
        with socket.socket(fileno=0) as conn:
            conn.settimeout(.45)
            main(conn)
    except (BrokenPipeError,ConnectionResetError,socket.timeout):pass
