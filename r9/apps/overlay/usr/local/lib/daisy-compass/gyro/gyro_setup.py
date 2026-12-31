#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""R9 only. No arguments or bytes from the client enter the module loader."""
import hashlib
import os
from pathlib import Path
import stat
import subprocess
import sys
import time

BASE=Path('/usr/local/lib/daisy-compass/gyro')
IIO=Path('/sys/bus/iio/devices')
CHIP=Path('/sys/devices/platform/i2c-sensors/i2c-0/0-006a')
LINKS=Path('/run/daisy-compass-iio')
TAG='daisy-compass-100hz'
DIR=Path('/sys/kernel/config/iio/triggers/hrtimer')/TAG
RELEASE='7.3.11-msm8953-daisy-rc1'
NOTES='f29349c997b59bf9c221e2a6994cc058aa07dc0455e4fea23a26d3a4454abf61'
MODULES={
    "industrialio-configfs.ko": "2a8937cffa3243f5747c54b1d739e9db51168c73cb2ae3eb0e9e175420d23618",
    "industrialio-sw-trigger.ko": "5e57594b0a44f8bcb0026a4c236795044d559861444628025ca173f4ff323a80",
    "iio-trig-hrtimer.ko": "2d7fdf620ca4a2266e1d9e646e3332fddc46872c5ca69a862d579e3979f6dc73"
}

def need(cond,msg):
    if not cond:raise RuntimeError(msg)

def text(p):
    return p.read_text().strip()

def target():
    need(os.geteuid()==0 and os.uname().release==RELEASE,'kernel')
    need(b'xiaomi,daisy' in Path('/sys/firmware/devicetree/base/compatible').read_bytes().split(b'\0'),'model')
    need(hashlib.sha256(Path('/sys/kernel/notes').read_bytes()).hexdigest()==NOTES,'kernel identity')
    need(BASE.resolve(strict=True)==BASE,'directory')
    for p in (BASE,*BASE.parents):
        st=p.stat()
        need(st.st_uid==0 and not st.st_mode&0o022,'path permissions')
    devices={}
    for kind in ('gyro','accel'):
        matches=[p for p in CHIP.glob('iio:device*') if (p/'name').is_file()
                 and text(p/'name')=='lsm6dsl_'+kind]
        need(len(matches)==1,'unavailable or ambiguous '+kind)
        p=matches[0]
        need(p.resolve(strict=True)==p and (IIO/p.name).resolve(strict=True)==p,'wrong sensor')
        need(text(p/'mount_matrix').replace(' ','')=='-1,0,0;0,-1,0;0,0,1','unexpected axes')
        node=Path('/dev')/p.name
        dev=node.lstat()
        need(stat.S_ISCHR(dev.st_mode) and text(p/'dev')==f'{os.major(dev.st_rdev)}:{os.minor(dev.st_rdev)}','device node')
        devices[kind]=p
        if kind=='gyro':devices['gyro-node']=node
    return devices

def resolve(devices,create):
    need(LINKS.resolve(strict=True)==LINKS,'runtime directory')
    for d in (LINKS,LINKS.parent):
        need(d.is_dir() and d.stat().st_uid==0 and not d.stat().st_mode&0o022,'runtime permissions')
    for key,p in devices.items():
        dest=LINKS/key
        if create and not dest.is_symlink():dest.symlink_to(p)
        need(dest.is_symlink() and dest.resolve(strict=True)==p,'stale device mapping')
    if create:print('Identified LSM6DSL at 0-006a, gyro',devices['gyro'].name,'accel',devices['accel'].name,flush=True)

def installed(name):
    return (Path('/sys/module')/name).is_dir()

def call(argv):
    return subprocess.run(argv,timeout=4,check=True,stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,
        text=True,env={'PATH':'/usr/sbin:/usr/bin:/sbin:/bin','LC_ALL':'C'}).stdout.strip()

def modules():
    pending=[]
    for file,digest in MODULES.items():
        p=BASE/file
        st=p.lstat()
        need(stat.S_ISREG(st.st_mode) and st.st_uid==0 and not st.st_mode&0o022 and st.st_size<64000,'module file')
        need(hashlib.sha256(p.read_bytes()).hexdigest()==digest,'module checksum')
        name=p.stem.replace('-','_')
        if installed(name):continue
        need(call(['/usr/sbin/modinfo','-F','vermagic',str(p)])==RELEASE+' SMP preempt mod_unload aarch64','ABI')
        need(call(['/usr/sbin/modinfo','-F','name',str(p)])==name,'module name')
        pending.append((p,name))
    for p,name in pending:
        if not installed(name):call(['/usr/sbin/insmod',str(p)])
        need(installed(name),'module missing')
    print('R9 motion timer support ready, loaded',len(pending),flush=True)

def timer():
    need(DIR.parent.is_dir() and DIR.parent.resolve()==DIR.parent,'configfs unavailable')
    new=False
    if not DIR.exists():
        DIR.mkdir()
        new=True
    try:
        for _ in range(40):
            timers=[d for d in IIO.glob('trigger*') if (d/'name').is_file() and text(d/'name')==TAG]
            if len(timers)==1:break
            time.sleep(.01)
        need(len(timers)==1 and float(text(timers[0]/'sampling_frequency'))==100.,'100 Hz trigger unavailable')
    except Exception:
        if new:DIR.rmdir()
        raise
    print('Gyro timer ready, 100 Hz, created',int(new),flush=True)

if __name__=='__main__':
    resolve(target(),sys.argv[1:]==['links'])
    if sys.argv[1:]==['links']:pass
    elif sys.argv[1:]==['modules']:modules()
    elif sys.argv[1:]==['timer']:timer()
    else:raise SystemExit('invalid operation')
