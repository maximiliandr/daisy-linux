#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Resolve the native AK09918 and create a private clock on demand."""
import os
from pathlib import Path
import stat
import time

ROOT=Path('/sys/bus/iio/devices')
CHIP=Path('/sys/devices/platform/i2c-sensors/i2c-0/0-000c')
DT=Path('/sys/firmware/devicetree/base')
LINK=Path('/run/daisy-compass-field')
TAG='daisy-compass-field-10hz'
CONFIG=Path('/sys/kernel/config/iio/triggers/hrtimer')/TAG
XYZ=('x','y','z')
MATRIX='0,-1,0;1,0,0;0,0,1'

def need(value,reason):
    if not value:raise RuntimeError(reason)

def read(p):return p.read_text().strip()

def match():
    need(os.geteuid()==0 and os.uname().release=='7.3.11-msm8953-daisy-rc1','kernel')
    need(b'xiaomi,daisy' in (DT/'compatible').read_bytes().split(b'\0'),'model')
    node=DT/'i2c-sensors/magnetometer@c'
    need((node/'reg').read_bytes()==bytes((0,0,0,12)),'address')
    need((node/'compatible').read_bytes().split(b'\0')[0]==b'asahi-kasei,ak09918','sensor type')
    need((CHIP/'of_node').resolve(strict=True)==node and (CHIP/'driver/module').resolve(strict=True)==Path('/sys/module/ak8975'),'driver')
    found=list(CHIP.glob('iio:device*'))
    need(len(found)==1,'missing or ambiguous IIO device')
    p=found[0]
    need(p.resolve(strict=True)==p and (ROOT/p.name).resolve(strict=True)==p,'device path')
    need(read(p/'in_mount_matrix').replace(' ','')==MATRIX,'portrait axes')
    need(all(read(p/('in_magn_'+axis+'_scale'))=='0.001500' for axis in XYZ),'scale')
    return p

def prepare():
    need(LINK.resolve(strict=True)==LINK and CONFIG.parent.resolve(strict=True)==CONFIG.parent,'system directories')
    for d in (LINK,LINK.parent):
        need(d.is_dir() and d.stat().st_uid==0 and not d.stat().st_mode&0o022,'private path')
    for _ in range(100):
        if list(CHIP.glob('iio:device*')):break
        time.sleep(.02)
    p=match()
    node=Path('/dev')/p.name
    dev=node.lstat()
    need(stat.S_ISCHR(dev.st_mode) and read(p/'dev')==f'{os.major(dev.st_rdev)}:{os.minor(dev.st_rdev)}','device node')
    created=not CONFIG.exists()
    if created:CONFIG.mkdir()
    try:
        for _ in range(45):
            ts=[d for d in ROOT.glob('trigger*') if (d/'name').is_file() and read(d/'name')==TAG]
            if len(ts)==1:break
            time.sleep(.01)
        need(len(ts)==1,'field timer')
        for key,value in (('sensor',p),('sensor-node',node),('timer',ts[0].resolve(strict=True))):
            name=LINK/key
            if not name.is_symlink():name.symlink_to(value)
            need(name.resolve(strict=True)==value,'stale mapping')
        print('AK09918 ready',p.name,ts[0].name,flush=True)
    except BaseException:
        if created:CONFIG.rmdir()
        raise

if __name__=='__main__':prepare()
