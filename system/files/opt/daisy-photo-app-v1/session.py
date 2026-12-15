# SPDX-License-Identifier: GPL-2.0-or-later
"""Daisy camera session, adapted from the smooth60 service on 2026-12-13."""
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import time

from inventory import (BASE, VIDEO, LINK, CAPTURE, PROFILE, PREFIX, RELEASE,
                       need, note_ids, trusted)
import resources

DT = Path('/sys/firmware/devicetree/base')
MODULE = Path('/sys/module')
REAR = 'soc@0/cci@1b0c000/i2c-bus@0/camera-sensor@10'
FREQ = REAR + '/port/endpoint/link-frequencies'
SCOPES = ('soc@0/cci@1b0c000', 'soc@0/pinctrl@1000000',
          'remoteproc/smd-edge/rpm-requests/regulators', 'vreg-cam-front-avdd',
          'soc@0/clock-controller@1800000', 'soc@0/camss@1b00020')
# Reference build identifiers, shared by copies of these builds.
KERNEL = '7fe37b3183a26d93a3374b50f86474d6c9b5fd55'
SCOPE = '9e5e7cb7cdd9d7108486224fa1cb8e9e3365540ec787b396e10402e746422561'
CORE = {
    'videodev': 'ba42fedf8f0bfec5f80661d5995b8173d50a15f9',
    'v4l2_fwnode': 'dd04ae992a4d6c7e4a3921e1a7d2755912da0536',
    'v4l2_async': 'f692eb7662ba4fbcac2d5e376ff3abc3523aeabf',
    'qcom_camss': 'd90cdcc8383fbc22ebed8d87fe50e8ccf920a1f4',
}
CCI = Path('/usr/lib/modules') / RELEASE / 'kernel/drivers/media/v4l2-core/v4l2-cci.ko'
CCI_SHA = '3915fbd26dace68c20242e64d85bd319b8c2e17eab1e0e80a8642824404d1951'
CCI_ID = 'a2302b674023a7d279252c2469e6ba3e23ec9c18'
SINGLE = (252000000).to_bytes(8, 'big')
MULTI = SINGLE + (498000000).to_bytes(8, 'big') + (288000000).to_bytes(8, 'big')
TRACE = {BASE: 'Y', VIDEO: 'N', None: None}


def read(path, limit=65536):
    with path.open('rb') as f:
        data = f.read(limit + 1)
    need(len(data) <= limit, 'property too large')
    return data


def properties():
    tree = {}
    total = 0

    def fail(error):
        raise error

    for scope in SCOPES:
        need((DT / scope).is_dir(), 'missing DT node')
        for folder, dirs, names in os.walk(DT / scope, onerror=fail):
            root = Path(folder)
            node = '/' + root.relative_to(DT).as_posix()
            tree[node] = {}
            need(len(tree) <= 4096 and not any((root / d).is_symlink() for d in dirs),
                 'unexpected DT layout')
            for name in names:
                if name == 'name':
                    continue
                path = root / name
                need(stat.S_ISREG(path.lstat().st_mode), 'unexpected DT property')
                data = read(path)
                total += len(data)
                need(total <= 2 * 1024**2, 'DT scope limit')
                tree[node][name] = data.hex()
    return tree


def digest(tree):
    rows = sorted((n, sorted(props.items())) for n, props in tree.items())
    return hashlib.sha256(json.dumps(rows, separators=(',', ':')).encode()).hexdigest()


def with_profile(original):
    node = '/' + FREQ.rsplit('/', 1)[0]
    need(original[node]['link-frequencies'] == SINGLE.hex(), 'unexpected baseline endpoint')
    return {**original, node: {**original[node], 'link-frequencies': MULTI.hex()}}


def loaded(name, expected):
    folder = MODULE / name
    need(read(folder / 'initstate').strip() == b'live' and
         note_ids(read(folder / 'notes/.note.gnu.build-id')) == [expected],
         'module mismatch: ' + name)


def guard():
    need(os.uname().machine == 'aarch64' and os.uname().release == RELEASE, 'kernel release')
    need(read(DT / 'model') == b'Xiaomi Mi A2 Lite\0' and
         b'xiaomi,daisy' in read(DT / 'compatible').split(b'\0') and
         read(DT / REAR / 'compatible') == b'xiaomi,daisy-imx486-capture\0', 'board')
    need(note_ids(read(Path('/sys/kernel/notes'), 262144)) == [KERNEL], 'kernel build')
    for name, value in CORE.items():
        loaded(name, value)
    if (MODULE / 'daisy_goodix_live').exists():
        loaded('daisy_goodix_live', '2d1c13f709ff66c7dd6c4b3cadc70fe50422e887')
    need(read(MODULE / 'mc/initstate').strip() == b'live', 'media controller')
    for other in (PROFILE, 'daisy_rear_id_once', 'daisy_focus_lease'):
        need(not (MODULE / other).exists(), 'unexpected camera helper')
    tree = properties()
    need(digest(tree) == SCOPE, 'device tree mismatch')
    return tree


@contextmanager
def release_camss_reference():
    """Release the idle media graph's subdevice reference during sensor removal."""
    module = MODULE / CAPTURE
    refs = module / 'refcnt'
    if read(refs).strip() == b'0':
        yield
        return
    controller = Path('/sys/bus/platform/devices/1b00020.camss')
    driver = Path('/sys/bus/platform/drivers/qcom-camss')
    need(read(refs).strip() == b'1' and not any((module / 'holders').iterdir()),
         'capture module has other users')
    need((controller / 'driver').resolve(strict=True) == driver and
         (driver / 'module').resolve(strict=True) == MODULE / 'qcom_camss' and
         (controller / 'of_node').resolve(strict=True) == DT / 'soc@0/camss@1b00020',
         'unexpected camera controller')
    try:
        (driver / 'unbind').write_text(controller.name)
        need(not (controller / 'driver').exists() and read(refs).strip() == b'0',
             'capture module still in use')
        yield
    finally:
        if not (controller / 'driver').exists():
            (driver / 'bind').write_text(controller.name)
        need((controller / 'driver').resolve(strict=True) == driver, 'CAMSS rebind failed')


def module_command(action, *args):
    need(action in ('insmod', 'rmmod'), 'unexpected action')
    command = [action, *args]
    options = dict(env={'PATH': '/usr/sbin:/usr/bin:/sbin:/bin'},
                   stdin=subprocess.DEVNULL, check=True, timeout=20)
    if action == 'rmmod' and args == (CAPTURE,):
        # Both callers have checked the board, camera descriptors and power state.
        with release_camss_reference():
            subprocess.run(command, **options)
    else:
        subprocess.run(command, **options)


def sensor_node():
    nodes = [p for p in Path('/sys/class/video4linux').glob('v4l-subdev*')
             if read(p / 'name').startswith(b'daisy_imx486_capture ')]
    need(len(nodes) == 1, 'rear sensor node')
    return '/dev/' + nodes[0].name


class Device:
    def __init__(self, ids):
        self.ids = ids
        self.before = None
        self.clean = True
        self.profile_attempted = False
        self.video_attempted = False
        self.client_stopped = True

    def idle(self, role, after=False):
        deadline = time.monotonic() + 5
        for attempt in range(12):
            try:
                return resources.observe(self.ids.get(role), TRACE[role],
                                         self.before if after else None, after)
            except resources.ResourceError as exc:
                # A controller's asynchronous runtime PM can outlive STREAMOFF.
                # Retry only passive observations, never a module operation.
                if str(exc).startswith('CAMSS/sensor descriptor exclusion') and attempt < 2:
                    time.sleep(.15)
                    continue
                if (attempt == 11 or time.monotonic() >= deadline or
                    not str(exc).startswith(('Camera clock is in use/protected:',
                                              'Camera clock hardware is still enabled/unknown:',
                                              'Camera controller is not idle:'))):
                    raise
                time.sleep(.25)

    def verify_profile(self, applied):
        loaded(PROFILE, self.ids[LINK])
        directory = MODULE / PROFILE / 'parameters'
        flags = tuple(read(directory / n).strip() for n in ('applied', 'restored', 'faulted'))
        expected = (b'Y', b'N', b'N') if applied else (b'N', b'Y', b'N')
        need(flags == expected, 'link profile fault')
        need(properties() == (self.multi if applied else self.initial), 'unexpected DT delta')

    def baseline(self):
        if not (MODULE / CAPTURE).exists():
            self.idle(None, after=self.before is not None)
            self.clean = False
            module_command('insmod', PREFIX / BASE, 'trace_controls=1')
        return self.idle(BASE, after=self.before is not None)

    def prepare(self):
        self.initial = guard()
        self.multi = with_profile(self.initial)
        if not (MODULE / 'v4l2_cci').exists():
            need(not (MODULE / CAPTURE).exists(), 'missing dependency')
            self.idle(None)
            trusted(CCI)
            need(hashlib.sha256(read(CCI, 16 * 1024**2)).hexdigest() == CCI_SHA, 'V4L2 CCI dependency')
            module_command('insmod', CCI)
        loaded('v4l2_cci', CCI_ID)
        self.before = self.baseline()
        self.clean = True

    def restore(self):
        need(self.client_stopped, 'camera process group still active')
        if (MODULE / CAPTURE).exists():
            if self.video_attempted:
                self.idle(VIDEO, after=True)
                module_command('rmmod', CAPTURE)
            else:
                self.idle(BASE, after=True)
        if (MODULE / PROFILE).exists():
            need(self.profile_attempted and not (MODULE / CAPTURE).exists(), 'foreign link profile')
            self.idle(None, after=True)
            self.verify_profile(True)
            (MODULE / PROFILE / 'parameters/restore').write_text('1\n')
            self.verify_profile(False)
            module_command('rmmod', PROFILE)
        need(guard() == self.initial, 'device tree restore failed')
        self.baseline()
        self.clean = True

    @contextmanager
    def capture(self, stage):
        self.prepare()
        stage('sensor')
        self.idle(BASE)
        need(properties() == self.initial, 'board changed before capture')
        self.clean = False
        try:
            module_command('rmmod', CAPTURE)
            self.idle(None)
            need(not (MODULE / PROFILE).exists(), 'busy link profile')
            self.profile_attempted = True
            module_command('insmod', PREFIX / LINK)
            self.verify_profile(True)
            stage('connect')
            self.video_attempted = True
            module_command('insmod', PREFIX / VIDEO, 'trace_controls=0')
            self.idle(VIDEO)
            yield sensor_node()
        finally:
            try:
                stage('closing')
            finally:
                self.restore()
