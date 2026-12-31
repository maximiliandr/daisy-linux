# SPDX-License-Identifier: GPL-2.0-or-later
"""Private-to-service capture path for the matched Daisy r8 open camera.
The camera-facing code runs in the existing exclusive supervisor. It never
reads user preferences or accepts commands/paths from an application socket.
Only profile IDs in the supervisor's fixed table select hardware settings.
"""
from contextlib import contextmanager, ExitStack
import hashlib
import os
from pathlib import Path
import re
import stat
import subprocess
import time

from inventory import BASE, need, trusted

CAMSS = Path('/sys/bus/platform/devices/1b00020.camss')
MODULE = 'daisy_camera_vfe'
LIVE = Path('/sys/module') / MODULE
NODE = Path('/dev/daisy-camera-isp')
CAMSS_FILE = '48e17a3c55a6fe3ac4012a7e75fb33752f58b7a0c92f81938766835ff0967380'
CAMSS_BUILD = '4c2c446d139b640c9917ce7eb8b8534ab14173c22ea1d433b8bd37f3a23e04b2'
SYS = dict(PATH='/usr/sbin:/usr/bin:/sbin:/bin', LANG='C.UTF-8')


def call(*args):
    return subprocess.check_output(args, text=True, env=SYS, timeout=8,
                                   stdin=subprocess.DEVNULL).strip()


def read(path):
    return Path(path).read_text().strip()


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def check(target, digest):
    need(os.geteuid() == 0 and sys_ok(), 'wrong kernel or model')
    trusted(target.parent, directory=True)
    trusted(target)
    need(sha(target) == digest, 'VFE file')
    path = call('modinfo', '-n', 'qcom_camss')
    need(sha(path) == CAMSS_FILE and
         sha('/sys/module/qcom_camss/notes/.note.gnu.build-id') == CAMSS_BUILD,
         'not the matched r8 CAMSS')
    need(call('modinfo', '-F', 'name', target) == MODULE and
         call('modinfo', '-F', 'vermagic', target) == call('modinfo', '-F', 'vermagic', path),
         'VFE ABI')
    need(not LIVE.exists() and not os.path.lexists(NODE) and
         not Path('/sys/module/daisy_vfe_probe').exists(), 'VFE in use')
    need(idle(), 'CAMSS busy')


def sys_ok():
    return (os.uname().release == '7.3.11-msm8953-daisy-rc1' and
            Path('/proc/device-tree/model').read_bytes().rstrip(b'\0') == b'Xiaomi Mi A2 Lite' and
            read('/proc/sys/kernel/modules_disabled') == '0')


def idle():
    return (read(CAMSS / 'power/runtime_status') == 'suspended' and
            read('/sys/module/qcom_camss/refcnt') == '0')


def detach_preview(ctl, initial, sensor):
    """Only detach the exact raw path used by a stopped rear software client.

    The supervisor holds the original exclusive lease, checked the client
    process group and every camera descriptor and will recheck before reuse.
    Leave the normal teardown armed for any other or partial graph.
    """
    name = 'daisy_imx486_capture 3-0010'
    route = ('msm_csiphy0', 'msm_csid0', 'msm_ispif0', 'msm_vfe0_rdi0')
    part = entity(initial, name)
    need(sensor + '\n' in part and '"'+name+'":0 [ENABLED,IMMUTABLE]' in entity(initial, route[0]),
         'preview sensor')
    need('fmt:SRGGB10_1X10/2016x1508@5596320/168000000' in part, 'preview format')
    need(initial.count('[ENABLED]') == 6 and
         ' [ENABLED,' not in initial.replace(' [ENABLED,IMMUTABLE]', ''), 'preview topology')
    lines = []
    for src, dst in zip(route, route[1:]):
        def at(node, number, direction):
            pads = re.split(r'(?m)^\s*pad(?=\d+:)', entity(initial, node))[1:]
            matches = [p for p in pads if p.startswith(str(number)+': '+direction)]
            need(len(matches) == 1, 'preview pad')
            return matches[0]
        need('-> "'+dst+'":0 [ENABLED]' in at(src,1,'SOURCE') and
             '<- "'+src+'":1 [ENABLED]' in at(dst,0,'SINK'), 'preview route')
        lines.append(f'"{src}":1 -> "{dst}":0 [0]')
    need(idle() and ctl('-p') == initial, 'preview changed')
    for line in reversed(lines):
        ctl('-l', line)
    clean = ctl('-p')
    need(clean == initial.replace('[ENABLED]', '[]'), 'preview detach')
    # The raw client propagated non-default colorimetry onto the CSID pads.
    # Establish a known, detached ISP baseline inside this same lease before
    # the ISP snapshots it. Never hand back software pad state to a live user.
    raw = 'SRGGB10_1X10/2016x1508'
    need(all(fmt(clean, key, 2) == raw for key in route[:-1]), 'preview format')
    for key in route[:-1]:
        setformat(ctl, key, raw)
    graph = ctl('-p')
    need('[ENABLED]' not in graph and idle() and
         all(fmt(graph, key, 2) == raw for key in route[:-1]), 'preview format')
    print('Rear preview detached', flush=True)
    return graph


def graph(software_sensor=None):
    media = list(CAMSS.glob('media[0-9]*'))
    need(len(media) == 1 and re.fullmatch(r'media\d+', media[0].name), 'CAMSS media')
    def ctl(*args):
        return call('media-ctl', '-d', '/dev/' + media[0].name, *args)
    initial = ctl('-p')
    if software_sensor and '[ENABLED]' in initial:
        initial = detach_preview(ctl, initial, software_sensor)
    need('[ENABLED]' not in initial and
         ' [ENABLED,' not in initial.replace(' [ENABLED,IMMUTABLE]', ''), 'active media link')
    return ctl, initial


def entity(text, name):
    blocks = [b for b in text.split('\n\n') if ': ' + name + ' (' in b]
    need(len(blocks) == 1, 'missing ' + name)
    return blocks[0]


def fmt(text, name, minimum=1):
    matches = re.findall(r'fmt:([A-Za-z0-9_]+/\d+x\d+) ', entity(text, name))
    need(len(matches) >= minimum and len(set(matches)) == 1, 'unknown format ' + name)
    return matches[0]


def setformat(ctl, name, value):
    ctl('-V', f'"{name}":0 [fmt:{value} field:none]')


def link(stack, ctl, initial, route, value):
    for src, dst in zip(route, route[1:]):
        line = f'"{src}":1 -> "{dst}":0'
        stack.callback(ctl, '-l', line + ' [0]')
        ctl('-l', line + ' [1]')
    for part in route:
        stack.callback(setformat, ctl, part, fmt(initial, part, 2))
        setformat(ctl, part, value)
    result = ctl('-p')
    need(result.count('[ENABLED]') == 4, 'unexpected CAMSS links')
    for part in route:
        need(entity(result, part).count('fmt:' + value + ' ') >= 2, 'format ' + part)
    return result


def reusable(sensor, software=False):
    if not idle() or LIVE.exists() or os.path.lexists(NODE):
        print('Rear cold busy',flush=True)
        return False
    try:
        _,initial=graph(sensor if software else None)
        name='daisy_imx486_capture 3-0010'
        part=entity(initial,name)
        if sensor+'\n' not in part or '"'+name+'":0 [ENABLED,IMMUTABLE]' not in entity(initial,'msm_csiphy0'):
            print('Rear cold node',flush=True)
            return False
        if 'fmt:SRGGB10_1X10/2016x1508@5596320/168000000' not in part:
            print('Rear cold format',flush=True)
            return False
        return True
    except (RuntimeError,ValueError,subprocess.SubprocessError) as exc:
        if str(exc) in ('preview sensor','preview format','preview topology','preview pad',
                        'preview route','preview changed','preview detach'):
            print('Rear cold',str(exc),flush=True)
        else:
            print('Rear cold links' if str(exc)=='active media link' else 'Rear cold graph',flush=True)
        return False

@contextmanager
def rear(s, device, stage, fast, lease=None):
    with ExitStack() as camera:
        if lease is None:
            camera.enter_context(s.transition(device))
            sensor=camera.enter_context(device.capture(stage))
        else:
            sensor=camera.enter_context(lease(stage))
        ctl, initial = graph()
        name = 'daisy_imx486_capture 3-0010'
        value = 'SRGGB10_1X10/2016x1508'
        route = ('msm_csiphy0', 'msm_csid0', 'msm_ispif0')
        need('fmt:' + value + '@5596320/168000000' in entity(initial, name) and
             sensor + '\n' in entity(initial, name) and
             '"' + name + '":0 [ENABLED,IMMUTABLE]' in entity(initial, route[0]), 'IMX486 mode')
        def rate(fps):
            call('v4l2-ctl', '-d', sensor, '--set-subdev-fps', 'pad=0,fps=' + str(fps))
        try:
            with ExitStack() as undo:
                if fast:
                    undo.callback(rate, 30)
                    rate(60)
                now = link(undo, ctl, initial, route, value)
                interval = '3265568/196000000' if fast else '5596320/168000000'
                need('fmt:' + value + '@' + interval in entity(now, name), 'unexpected rate')
                def put(setting):
                    call('v4l2-ctl', '-d', sensor, '--set-ctrl', setting)
                put('analogue_gain=400,exposure=' + ('935' if fast else '2405'))
                put('focus_absolute=393')
                need(read(CAMSS / 'power/runtime_status') == 'suspended', 'busy IMX486')
                yield
        finally:
            final = ctl('-p')
            if final != initial:
                for key in (*route, name, 'msm_vfe0_rdi0'):
                    old, new = entity(initial, key), entity(final, key)
                    if old == new:
                        continue
                    diffs = [k for k in ('fmt','colorspace','xfer','field','quantization','crop','stream','ycbcr','interval','enabled')
                             if re.findall(k+r'[^ \n\]]*', old.lower()) != re.findall(k+r'[^ \n\]]*', new.lower())]
                    print('Rear graph delta', 'sensor' if key == name else key, ' '.join(diffs) or 'other', flush=True)
                raise RuntimeError('rear link restore')


@contextmanager
def selfie(s, device, stage):
    name = 'ov5675 4-0010'
    value = 'SGRBG10_1X10/1296x972'
    route = ('msm_csiphy2', 'msm_csid0', 'msm_ispif0')
    with s.transition(device):
        device.prepare()
        device.idle(BASE)
        ctl, initial = graph()
        node = re.search(r'device node name (/dev/v4l-subdev[0-9]+)', entity(initial, name)).group(1)
        need('"' + name + '":0 [ENABLED,IMMUTABLE]' in entity(initial, route[0]), 'front wiring')
        keys = ['vertical_blanking', 'analogue_gain', 'exposure', 'test_pattern']
        def get():
            raw = call('v4l2-ctl', '-d', node, '--get-ctrl', ','.join(keys))
            return {k: int(re.search('^' + k + r':\s+([0-9]+)', raw, re.M).group(1)) for k in keys}
        def put(**kw):
            call('v4l2-ctl', '-d', node, '--set-ctrl', ','.join(f'{k}={v}' for k, v in kw.items()))
        old = get()
        previous = fmt(initial, name)
        need(not old['test_pattern'] and previous in ('SGRBG10_1X10/2592x1944', value), 'front in use')
        def revert():
            setformat(ctl, name, previous)
            put(vertical_blanking=old['vertical_blanking'])
            put(**old)
        stage('sensor')
        device.clean = False
        try:
            with ExitStack() as undo:
                undo.callback(setformat, ctl, route[0], fmt(initial, route[0]))
                undo.callback(revert)
                setformat(ctl, name, value)
                now = link(undo, ctl, initial, route, value)
                need('fmt:' + value in entity(now, name), 'OV5675 mode')
                put(analogue_gain=512, exposure=1800, test_pattern=0)
                need(get()['exposure'] == 1800 and not get()['test_pattern'], 'front controls')
                need(read(CAMSS / 'power/runtime_status') == 'suspended', 'busy OV5675')
                stage('connect')
                yield
        finally:
            stage('closing')
            need(device.client_stopped and ctl('-p') == initial and get() == old, 'front restore')
            device.idle(BASE, after=True)
            device.clean = True


def board_guard():
    dt=Path('/proc/device-tree')
    soc=dt/'soc@0'
    def prop(p,exp):
        need(p.read_bytes()==b''.join(x.to_bytes(4,'big') for x in exp),str(p))
    prop(soc/'clock-controller@1800000/phandle',[2])
    prop(soc/'pinctrl@1000000/phandle',[56])
    need(not list((soc/'pinctrl@1000000').glob('daisy-aux*')),'pin state already exists')
    bus=soc/'cci@1b0c000'
    prop(bus/'i2c-bus@1/#address-cells',[1])
    prop(bus/'i2c-bus@1/#size-cells',[0])
    rear=bus/'i2c-bus@0/camera-sensor@10'
    prop(rear/'avdd-supply',[90]);prop(rear/'dvdd-supply',[222]);prop(rear/'dovdd-supply',[69])
    prop(rear/'reset-gpios',[56,33,1]);prop(rear/'clocks',[2,107])
    prop(bus/'i2c-bus@1/camera-sensor@10/reset-gpios',[56,129,1])
    need((dt/'compatible').read_bytes().startswith(b'xiaomi,daisy\x00'),'board')
    need(not (bus/'i2c-bus@1/daisy-aux@2d').exists(),'overlay already present')
    need(not os.path.lexists('/sys/bus/i2c/devices/4-002d'),'address in use')
    need(read('/sys/bus/i2c/devices/i2c-4/name')=='Qualcomm-CCI','bus')
    need(Path('/sys/bus/i2c/devices/i2c-4/of_node').resolve()==(bus/'i2c-bus@1').resolve(),'bus node')
    for m in ('daisy_aux','daisy_depth','daisy_stereo'):
        need(not Path('/sys/module',m).exists(),'already loaded')
    lines=read('/sys/kernel/debug/gpio').splitlines()
    for n in (28,41):
        line=next((x for x in lines if x.strip().startswith('gpio'+str(n)+' ')),None)
        need(line is not None and 'func0' in line and 'in ' in line and 'pull down' in line,'pin '+str(n)+' not idle')
    reg={}
    expected={'l2':222,'l22':218,'l6':69,'vreg-cam-front-avdd':90}
    # Linux exposes both SPMI mirrors and rpm-requests providers with names
    # like "l2". Only OF references from the camera wiring identify the latter.
    for p in Path('/sys/class/regulator').glob('*/name'):
        k=read(p)
        ph=p.parent/'of_node'/'phandle'
        if k in expected and ph.exists() and int.from_bytes(ph.read_bytes(),'big')==expected[k]:
            need(k not in reg,'duplicate camera supply')
            reg[k]=[read(p.parent/'num_users'),read(p.parent/'state')]
            if k=='l2':
                dormant_uv=int(read(p.parent/'microvolts'))
    need(set(reg)==set(expected) and dormant_uv in (975000,1100000,1200000),'camera supplies')
    need(reg.get('l2')==['0','disabled'] and reg.get('l22')==['0','disabled'],'rail in use')
    need('vreg-cam-front-avdd' in reg and reg['vreg-cam-front-avdd'][0]=='0','shared switch')
    clk=next(x for x in read('/sys/kernel/debug/clk/clk_summary').splitlines() if x.strip().startswith('gcc_camss_mclk2_clk ')).split()
    need(clk[1:3]==['0','0'] and int(clk[4]) in (19200000,24000000),'mclk in use')
    return dict(rails=reg,rate=clk[4],dormant_uv=dormant_uv)


@contextmanager
def second_lens(s, device, stage, path, digest, report):
    """One sensor at a time. IMX486 and OV5675 stay bound and powered down."""
    trusted(path.parent,directory=True)
    trusted(path)
    need(sha(path)==digest and call('modinfo','-F','name',path)=='daisy_depth','secondary module')
    need(call('modinfo','-F','vermagic',path)==call('modinfo','-F','vermagic',call('modinfo','-n','qcom_camss')),'secondary ABI')
    slot=Path('/sys/module/daisy_depth/parameters')
    route=('msm_csiphy1','msm_csid1','msm_ispif1')
    value='SGRBG10_1X10/1296x972'
    with s.transition(device):
        device.prepare()
        device.idle(BASE)
        ctl,initial=graph()
        before=board_guard()
        report['secondary_before']=before
        stage('sensor')
        device.clean=False
        try:
            call('insmod',path,'match_fps=1')
            try:
                for _ in range(50):
                    if 'state=waiting' not in read(slot/'result'):
                        break
                    time.sleep(.03)
                need('state=ready' in read(slot/'result'),'secondary bind '+read(slot/'result'))
                (slot/'connection').write_text('1')
                try:
                    raw=ctl('-p')
                    need('state=attached' in read(slot/'result'),'attach')
                    need('"daisy_s5k5e8 4-002d":0 [ENABLED,IMMUTABLE]' in entity(raw,route[0]),'lane link')
                    need('"ov5675 4-0010":0 [ENABLED,IMMUTABLE]' in entity(raw,'msm_csiphy2'),'front link')
                    need(' [ENABLED]' not in raw,'active secondary link')
                    with ExitStack() as undo:
                        link(undo,ctl,initial,route,value)
                        need(read(CAMSS/'power/runtime_status')=='suspended','busy secondary')
                        stage('connect')
                        yield
                    need(ctl('-p')==raw,'secondary route restore')
                finally:
                    (slot/'connection').write_text('0')
                    d=dict(t.split('=',1) for t in read(slot/'result').split() if '=' in t)
                    report['secondary_sensor']=d
                    need(d.get('state')=='detached' and d.get('running')==d.get('cleanup')=='0','detach')
                    if report.get('frames'):
                        need(d.get('id')=='5e80' and d.get('streams')=='1' and d.get('stop')=='0','secondary capture')
            finally:
                call('rmmod','daisy_depth')
        finally:
            stage('closing')
            for _ in range(30):
                if idle() and not os.path.lexists('/sys/bus/i2c/devices/4-002d'):
                    break
                time.sleep(.05)
            after=board_guard()
            report['secondary_after']=after
            need(device.client_stopped and ctl('-p')==initial,'secondary media restore')
            need(after['dormant_uv']==before['dormant_uv'] and before['rate']==after['rate'],'standby restore')
            for k in ('l2','l22','vreg-cam-front-avdd'):
                need(after['rails'].get(k)==before['rails'].get(k),'secondary power restore '+k)
            device.idle(BASE,after=True)
            device.clean=True


class Stream:
    def __init__(self, width, front):
        self.width = width
        self.height = width * 3 // 4
        self.length = width * self.height * 3 // 2 + (32 if front else 64)
        self.fd = None
        self.seq = 0

    def start(self):
        need(self.fd is None and not self.seq, 'one capture per session')
        fd = os.open(NODE, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
        self.fd = fd

    def readinto(self, buf):
        need(len(buf) == self.length, 'packet size')
        if self.fd is None:
            self.start()
        n = os.readv(self.fd, [buf])
        need(n == self.length, 'short ISP read')
        self.seq += 1
        need(buf[n-32] + 256 * buf[n-31] == self.seq & 65535, 'ISP frame sequence')
        return self.seq

    def stop(self):
        if self.fd is not None:
            fd, self.fd = self.fd, None
            os.close(fd)


def result(raw):
    d = dict(t.split('=', 1) for t in raw.split() if '=' in t)
    keys = dict(rc='0', halt='1', reset='1', idle='1', stop='0',
                guard_bad='0', race='0', lost='0', repeated='0', violation='00000000')
    if d.get('stage') == '13':
        keys.update(bf_repeat='0', bf_race='0', bf_empty='0', bf_guard='0')
    return all(d.get(k) == v for k, v in keys.items())


@contextmanager
def session(s, device, stage, target, digest, report, width, front=False, fast=False, span=0, secondary=None,
            rear_lease=None):
    need(width in (640, 1280, 1920) and (not (front or secondary) or (width <= 1280 and not fast))
         and not (front and secondary)
         and (span == 0 or 4 <= span <= 18000), 'ISP profile')
    check(target, digest)
    def videos():
        return sorted(read(p) for p in Path('/sys/class/video4linux').glob('video*/name'))
    before = videos()
    report.update(width=width, height=width * 3 // 4, front=front, fast=fast,
                  span=span, restored=False, verified=False)
    report["secondary"]=bool(secondary)
    need(rear_lease is None or (not front and not secondary), 'profile transfer on another lens')
    route = (second_lens(s, device, stage, *secondary, report) if secondary else
             selfie(s, device, stage) if front else rear(s, device, stage, fast, rear_lease))
    stream = Stream(width, front or bool(secondary))
    try:
        with route:
            call('insmod', target, 'width=' + str(width), 'front=' + str(int(front)),
                 'fast=' + str(int(fast)), 'span=' + str(span), 'secondary=' + str(int(bool(secondary))))
            try:
                for _ in range(50):
                    if NODE.exists():
                        break
                    time.sleep(.02)
                st = NODE.lstat()
                need(stat.S_ISCHR(st.st_mode) and st.st_uid == 0 and not st.st_mode & 0o077,
                     'private ISP device')
                need(read('/sys/class/misc/daisy-camera-isp/dev') ==
                     f'{os.major(st.st_rdev)}:{os.minor(st.st_rdev)}', 'device number')
                yield stream
            finally:
                try:
                    stream.stop()
                    report['frames'] = stream.seq
                    raw = read(LIVE / 'parameters/result')
                    report.update(driver=raw, verified=result(raw))
                finally:
                    call('rmmod', MODULE)
    finally:
        for _ in range(30):
            if idle() and not NODE.exists():
                break
            time.sleep(.05)
        media_idle = idle() and not LIVE.exists() and not NODE.exists() and videos() == before
        report['restored'] = device.clean and not os.path.lexists(s.MARKER) and media_idle
        # A transfer is distinct from a restore. Only the exact same driver
        # pair may remain, never the VFE reader, a live stream or its links.
        report['transfer'] = bool(rear_lease and not device.clean and s.MARKER.is_file() and media_idle)
    need(report['restored'] or report['transfer'], 'restore after ISP')
    if stream.seq:
        need(report['verified'], 'VFE did not finish cleanly')
