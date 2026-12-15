# SPDX-License-Identifier: GPL-2.0-or-later
"""Passive idle checks for the Daisy IMX486 + OV5675 camera graph.

All camera-device discovery uses stat/readlink/sysfs reads, never open/ioctl on
camera character devices. Bound-idle permits only the known rear pinctrl owner;
shared rails and complete no-opener evidence remain explicit.
"""
import os
import re
import time
import stat
import struct
from pathlib import Path

DT = '/sys/firmware/devicetree/base'
CCI = DT + '/soc@0/cci@1b0c000'
REAR = CCI + '/i2c-bus@0/camera-sensor@10'
FRONT = CCI + '/i2c-bus@1/camera-sensor@10'
CAMSS = DT + '/soc@0/camss@1b00020'
RPM = DT + '/remoteproc/smd-edge/rpm-requests/regulators'
AVDD = DT + '/vreg-cam-front-avdd'
PINMUX = '/sys/kernel/debug/pinctrl/1000000.pinctrl/pinmux-pins'
SCHEMA = 'daisy-capture-resource-assessment-v1'
MODULE_NAME = 'daisy_imx486_capture'


class ResourceError(ValueError):
    pass


def need(condition, message):
    if not condition:
        raise ResourceError(message)


def _camera_clock(name):
    return (name.startswith('gcc_camss_') or re.fullmatch(
        r'gcc_vfe[01]?_tbu_clk|(?:mclk[0-3]|vfe[01]|csi[012](?:p|phytimer)?|'
        r'cci|jpeg0|cpp|camss_(?:top_ahb|gp[01]))_clk_src', name) is not None)


def _expected_camera_clocks():
    names = set(('gcc_vfe_tbu_clk gcc_vfe1_tbu_clk gcc_camss_ahb_clk '
                 'gcc_camss_jpeg_axi_clk gcc_camss_cpp_axi_clk jpeg0_clk_src '
                 'gcc_camss_jpeg0_clk camss_top_ahb_clk_src gcc_camss_top_ahb_clk '
                 'gcc_camss_micro_ahb_clk gcc_camss_jpeg_ahb_clk '
                 'gcc_camss_ispif_ahb_clk gcc_camss_cpp_ahb_clk '
                 'gcc_camss_cci_ahb_clk cpp_clk_src gcc_camss_cpp_clk '
                 'cci_clk_src gcc_camss_cci_clk').split())
    for i in range(2):
        names.update((f'vfe{i}_clk_src', f'gcc_camss_vfe{i}_clk',
                      f'gcc_camss_csi_vfe{i}_clk', f'gcc_camss_vfe{i}_axi_clk',
                      f'gcc_camss_vfe{i}_ahb_clk', f'camss_gp{i}_clk_src',
                      f'gcc_camss_gp{i}_clk'))
    for i in range(4):
        names.update((f'mclk{i}_clk_src', f'gcc_camss_mclk{i}_clk'))
    for i in range(3):
        names.update((f'csi{i}_clk_src', f'csi{i}p_clk_src',
                      f'csi{i}phytimer_clk_src', f'gcc_camss_csi{i}_clk',
                      f'gcc_camss_csi{i}rdi_clk', f'gcc_camss_csi{i}pix_clk',
                      f'gcc_camss_csi{i}phy_clk', f'gcc_camss_csi{i}_csiphy_3p_clk',
                      f'gcc_camss_csi{i}phytimer_clk', f'gcc_camss_csi{i}_ahb_clk'))
    return names


EXPECTED_CAMERA_CLOCKS = _expected_camera_clocks()


def parse_clk_summary(text):
    """Return clocks by exact CCF name; ignore continuation consumer-only rows."""
    rows = {}
    pattern = re.compile(r'^\s*(\S+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)'
                         r'\s+(\d+)\s+(-?\d+)\s+(\d+)\s+([YN?])(?:\s+(.*))?$')
    for line in text.splitlines():
        match = pattern.match(line)
        if not match:
            first = (line.split() or [''])[0]
            need(not _camera_clock(first), 'Unparsed camera clock row: ' + first)
            continue
        name, enable, prepare, protect, rate, accuracy, phase, duty, hardware, tail = match.groups()
        need(name not in rows, 'Duplicate clock name: ' + name)
        rows[name] = dict(enable=int(enable), prepare=int(prepare), protect=int(protect),
                          rate=int(rate), hardware=hardware, consumer_text=tail or '')
    need(bool(rows), 'Empty clock summary')
    return rows


def parse_regulator_summary(text):
    """Preserve regulator ancestry and repeated consumers, including dummy/RPM twins."""
    regulator = re.compile(r'^(\s*)(\S+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\S+)'
                           r'\s+(-?\d+)mV\s+(-?\d+)mA\s+(-?\d+)mV\s+(-?\d+)mV\s*$')
    consumer = re.compile(r'^(\s*)(\S+)\s+(\d+)\s+(-?\d+)mA(\*)?'
                          r'\s+(-?\d+)mV\s+(-?\d+)mV\s*$')
    nodes, consumers, stack = {}, [], []
    for line in text.splitlines():
        if not line.strip() or line.lstrip().startswith(('regulator ', '---')):
            continue
        match = regulator.match(line)
        if match:
            spaces, name, use, opened, bypass, opmode, voltage, current, minimum, maximum = match.groups()
            depth = len(spaces)
            while stack and stack[-1][0] >= depth:
                stack.pop()
            parent = stack[-1][1] if stack else ''
            path = parent + '/' + name if parent else name
            need(path not in nodes, 'Duplicate regulator tree path: ' + path)
            nodes[path] = dict(name=name, parent=parent, use=int(use), open=int(opened),
                               bypass=int(bypass), opmode=opmode, voltage_mv=int(voltage),
                               minimum_mv=int(minimum), maximum_mv=int(maximum))
            stack.append((depth, path))
            continue
        match = consumer.match(line)
        need(match is not None, 'Unparsed regulator summary row: ' + line.strip()[:120])
        spaces, name, use, current, inactive, minimum, maximum = match.groups()
        depth = len(spaces)
        while stack and stack[-1][0] >= depth:
            stack.pop()
        need(bool(stack), 'Consumer without a regulator: ' + name)
        consumers.append(dict(parent=stack[-1][1], name=name, use=int(use),
                              current_ma=int(current), inactive_load=bool(inactive),
                              minimum_mv=int(minimum), maximum_mv=int(maximum)))
    need(bool(nodes), 'Empty regulator summary')
    return dict(regulators=nodes, consumers=consumers)


def _text(record):
    if isinstance(record, str):
        return record
    need(isinstance(record, dict) and isinstance(record.get('text'), str)
         and not record.get('truncated', False), 'Missing or truncated resource text')
    return record['text']


def _one(records, field, value):
    matches = [record for record in records if record.get(field) == value]
    need(len(matches) == 1, 'Expected one resource at ' + value)
    return matches[0]


def check_shared_l6(tree, path, consumers, values, front_id):
    """Use one locked regulator_summary for L6 ownership/count consistency.

    Exact target core.c counts enabled handles (enable_count >0), not the sum
    of nested enable references. This pinned board has no L6 always-on vote or
    child regulator. Separate sysfs state/num_users samples are not atomic with
    the summary or each other and cannot be substituted for its counts.
    """
    row = tree['regulators'][path]
    expected_names = sorted((front_id + '-dovdd', '0-006a-vddio',
                             '1a94000.dsi-vddio', '2-005d-VDDIO'))
    names = sorted(item['name'] for item in consumers)
    observed = dict(use=row['use'], open=row['open'], bypass=row['bypass'],
                    consumers=sorted([item['name'], item['use']] for item in consumers))
    detail = repr(observed)
    need(names == expected_names, 'Shared L6 consumer identities differ: ' + detail)
    need(row['open'] == 4 and row['bypass'] == 0,
         'Shared L6 expected open4/bypass0: ' + detail)
    need(row['voltage_mv'] == 1800,
         'Shared L6 coherent voltage differs from fixed1.8V: ' + str(row['voltage_mv']))
    children = sorted(name for name, item in tree['regulators'].items() if item['parent'] == path)
    need(not children, 'Unexpected hidden L6 child regulator: ' + repr(children))
    need(all(0 <= item['use'] <= 0xffffffff for item in consumers),
         'Invalid L6 consumer enable count: ' + detail)
    camera = next(item for item in consumers if item['name'] == front_id + '-dovdd')
    need(camera['use'] == 0, 'Front camera L6 consumer is active: ' + detail)
    active = sorted(item['name'] for item in consumers if item['use'] > 0)
    need(row['use'] == len(active),
         'Shared L6 use_count does not equal enabled handle count: ' + detail)
    users_text = values.get('num_users')
    need(isinstance(users_text, str) and re.fullmatch(r'0|[1-9][0-9]*', users_text) is not None,
         'Invalid separate L6 sysfs num_users sample: ' + repr(users_text))
    users = int(users_text)
    # Only the three known noncamera handles may be enabled in this phase.
    # Four users would imply activity beyond that allowed set; do not hide it
    # merely because this separate sample predates the coherent summary.
    need(0 <= users <= 3, 'Separate L6 sysfs num_users exceeds allowed noncamera activity: ' + str(users))
    state = values.get('state')
    need(state in ('enabled', 'disabled'), 'Invalid separate L6 sysfs state sample: ' + repr(state))
    return dict(policy='known-owners-coherent-counts-v1', summary=observed,
                active_handles=active, camera_consumer=dict(name=camera['name'], use=camera['use']),
                sysfs_sample=dict(state=state, num_users=users, atomic_with_summary=False),
                sysfs_num_users_differs_from_summary=users != row['use'],
                sysfs_state_differs_from_summary_activity=(state == 'enabled') != bool(row['use']))


def check_idle(resources, bound=False, before=None):
    """Raise on changed power ownership/activity; permit exact bound pinctrl.

    Disabled RPM L2/L17 may retain a changed *cached* voltage after consumer votes
    are dropped. Do not equate that cache with physical voltage or restore it.
    L6 is shared: known noncamera consumers may change their enable counts.
    Their coherent summary counters are reconciled without a historical rebase.
    """
    r = resources
    prior = None
    if before is not None:
        need(before.get('schema') == SCHEMA, 'Expected a prior resource assessment')
        prior = before
    samples = r['clock_samples']
    need(bool(samples), 'No camera clock samples')
    selected = None
    for sample in samples:
        rows = parse_clk_summary(_text(sample['data']))
        current = {name: row for name, row in rows.items() if _camera_clock(name)}
        need(set(current) == EXPECTED_CAMERA_CLOCKS, 'Camera clock inventory differs')
        for name, row in current.items():
            need((row['enable'], row['prepare'], row['protect']) == (0, 0, 0),
                 'Camera clock is in use/protected: ' + name)
            need(row['hardware'] == 'N', 'Camera clock hardware is still enabled/unknown: ' + name)
        for name in ('mclk0_clk_src', 'mclk1_clk_src', 'gcc_camss_mclk0_clk', 'gcc_camss_mclk1_clk'):
            need(current[name]['rate'] == 19200000, 'Camera MCLK not restored/idle: ' + name)
        selected = current

    front = _one(r['i2c_devices'], 'of_node', FRONT)
    rear = _one(r['i2c_devices'], 'of_node', REAR)
    front_id, rear_id = Path(front['sysfs']).name, Path(rear['sysfs']).name
    need(re.fullmatch(r'\d+-0010', front_id) and re.fullmatch(r'\d+-0010', rear_id)
         and front_id != rear_id, 'Unexpected camera client identities')
    need(front['driver'] == '/sys/bus/i2c/drivers/ov5675'
         and front['power']['runtime_status'] == 'suspended', 'Front sensor is not idle')
    if bound:
        need(rear['driver'] == '/sys/bus/i2c/drivers/' + MODULE_NAME
             and rear['power']['runtime_status'] == 'suspended', 'Rear capture sensor is not bound-idle')
    else:
        need(rear['driver'] is None, 'Rear capture client is unexpectedly bound')
    runtime = {FRONT: front['power']['runtime_status']}
    for of_node, driver in ((CCI, 'i2c-qcom-cci'), (CAMSS, 'qcom-camss')):
        item = _one(r['platform_devices'], 'of_node', of_node)
        need(item['driver'] == '/sys/bus/platform/drivers/' + driver
             and item['power']['runtime_status'] == 'suspended', 'Camera controller is not idle: ' + driver)
        runtime[of_node] = item['power']['runtime_status']

    tree = parse_regulator_summary(_text(r['debug']['regulator_summary']))
    node_specs = {
        'l2': (RPM + '/l2', 'vph_pwr/s3/l2', 0, 0, 975000, 1225000),
        'l6': (RPM + '/l6', 'vph_pwr/s4/l6', None, 4, 1800000, 1800000),
        'l17': (RPM + '/l17', 'vph_pwr/l17', 0, 0, 2750000, 2850000),
        'l22': (RPM + '/l22', 'vph_pwr/l22', 0, 1, 2800000, 2850000),
        'l23': (RPM + '/l23', 'vph_pwr/s3/l23', 0, 1, 1200000, 1225000),
        'avdd': (AVDD, 'vph_pwr/l22/vreg-cam-front-avdd', 0, 1, None, None),
    }
    regulator_refs, regulator_values = {}, {}
    l6_observation = None
    for name, (of_node, path, use, opened, minimum, maximum) in node_specs.items():
        item = _one(r['regulators'], 'of_node', of_node)
        values = item['values']
        need(path in tree['regulators'], 'Expected regulator tree path missing: ' + path)
        row = tree['regulators'][path]
        consumers = [item for item in tree['consumers'] if item['parent'] == path]
        if name == 'l6':
            l6_observation = check_shared_l6(tree, path, consumers, values, front_id)
            # Preserve the observed coherent count. Never replace it with an
            # expected/historical aggregate or subtract another owner's votes.
            use = row['use']
        else:
            need((row['use'], row['open'], row['bypass']) == (use, opened, 0),
                 'Regulator references differ: ' + path)
            need(values['state'] == ('enabled' if use else 'disabled') and int(values['num_users']) == use,
                 'Regulator state/users differ: ' + of_node)
        if minimum is not None:
            need(int(values['min_microvolts']) == minimum and int(values['max_microvolts']) == maximum,
                 'Regulator constraints differ: ' + of_node)
            need(minimum <= int(values['microvolts']) <= maximum, 'Cached voltage outside provider range: ' + of_node)
            need((row['minimum_mv'], row['maximum_mv']) == (minimum // 1000, maximum // 1000),
                 'Regulator summary constraints differ: ' + path)
        else:
            need(int(values['microvolts']) == 2800000 and row['voltage_mv'] == 2800,
                 'Shared AVDD value differs')
        if name in ('l2', 'l17', 'l22'):
            need(not consumers, 'Unexpected direct regulator consumer: ' + path)
        elif name in ('avdd', 'l23'):
            expected = front_id + ('-avdd' if name == 'avdd' else '-dvdd')
            need(len(consumers) == 1 and consumers[0]['name'] == expected and consumers[0]['use'] == 0,
                 'Front regulator consumer is active or changed: ' + path)
        regulator_refs[name] = dict(use=use, open=opened,
            consumers=sorted([item['name'], item['use']] for item in consumers))
        regulator_values[name] = dict(of_node=of_node, summary_path=path,
                                     state=values['state'], microvolts=int(values['microvolts']))
    need(not any(item['name'].startswith(rear_id + '-') for item in tree['consumers']),
         'Rear capture power consumer remains')

    pins = {}
    for line in _text(r['pinctrl'][PINMUX]).splitlines():
        match = re.fullmatch(r'pin (\d+) \(GPIO_\d+\): (.*)', line)
        if match and int(match.group(1)) in (26, 27, 33, 62):
            number = int(match.group(1))
            need(number not in pins, 'Duplicate pin ownership row')
            pins[number] = match.group(2)
    need(set(pins) == {26, 27, 33, 62}, 'Missing camera pin ownership rows')
    for number in (26, 27):
        need(pins[number] == f'device 1b0c000.cci function cam_mclk group gpio{number}',
             'CCI MCLK pin owner changed')
    expected_reset = {'UNCLAIMED'}
    if bound:
        expected_reset.add(f'device {rear_id} function gpio group gpio33')
    need(pins[33] in expected_reset, 'Unexpected rear reset GPIO33 owner')
    need(pins[62] == 'GPIO 1000000.pinctrl:574', 'Shared AVDD GPIO62 ownership differs')
    # GPIO33 may remain electrically asserted/output after clean release. That
    # is expected; only its ownership, not its original direction, is compared.
    if prior:
        for name, references in regulator_refs.items():
            if name != 'l6':
                need(prior['regulator_refs'][name] == references,
                     'Post-trial regulator references differ: ' + name)
        # Ownership is invariant; the three already-qualified unrelated owners'
        # enable counts are observations. Current camera use0 is checked above.
        previous_l6 = prior['regulator_refs']['l6']
        current_l6 = regulator_refs['l6']
        need(previous_l6['open'] == current_l6['open'] and
             sorted(x[0] for x in previous_l6['consumers']) ==
             sorted(x[0] for x in current_l6['consumers']),
             'Post-trial shared L6 ownership differs')
        need(all(prior['gpio_owners'][str(k)] == pins[k] for k in (26, 27, 62)),
             'Shared GPIO ownership changed')
        need((prior['rear_client'], prior['front_client']) == (rear_id, front_id),
             'Post-trial camera client identities differ')
    return dict(schema=SCHEMA, phase='bound_idle' if bound else 'unbound_idle',
                camera_clock_count=len(selected), camera_clocks=selected,
                regulator_refs=regulator_refs, regulator_values=regulator_values,
                shared_l6_observation=l6_observation,
                gpio_owners={str(k): v for k, v in pins.items()}, runtime=runtime,
                rear_client=rear_id, front_client=front_id,
                capture_fds=r.get('capture_fds', []),
                no_rear_regulator_consumers=True)


def _read(path, limit=262144):
    with open(path, 'rb') as stream:
        raw = stream.read(limit + 1)
    need(len(raw) <= limit, 'Resource text too large: ' + str(path))
    return raw.decode('utf-8')


def _optional(path):
    try:
        return _read(path, 8192).strip()
    except FileNotFoundError:
        return None


def _link(path):
    p = Path(path)
    return str(p.resolve()) if p.is_symlink() and p.exists() else None


def _device(path):
    return dict(sysfs=str(path), of_node=_link(path / 'of_node'),
                driver=_link(path / 'driver'), name=_optional(path / 'name'),
                power={'runtime_status': _optional(path / 'power/runtime_status')})


def read_resources():
    """Read only the surfaces needed for a fresh before/after idle check."""
    start = time.monotonic_ns()
    clocks = [dict(monotonic_ns=time.monotonic_ns(), data=_read('/sys/kernel/debug/clk/clk_summary'))]
    regulators = []
    for path in sorted(Path('/sys/class/regulator').glob('regulator.*')):
        of_node = _link(path / 'of_node')
        if of_node not in {AVDD, *(RPM + '/' + n for n in ('l2', 'l6', 'l17', 'l22', 'l23'))}:
            continue
        regulators.append(dict(sysfs=str(path), name=_optional(path / 'name'), of_node=of_node,
            values={name: _optional(path / name) for name in
                    ('state', 'microvolts', 'num_users', 'min_microvolts', 'max_microvolts')}))
    i2c = [_device(path) for path in sorted(Path('/sys/bus/i2c/devices').iterdir())
           if _link(path / 'of_node') in (FRONT, REAR)]
    platform = [_device(path) for path in sorted(Path('/sys/bus/platform/devices').iterdir())
                if _link(path / 'of_node') in (CCI, CAMSS)]
    debug = {'regulator_summary': _read('/sys/kernel/debug/regulator/regulator_summary')}
    pinctrl = {PINMUX: _read(PINMUX)}
    inventory = capture_inventory()
    clocks.append(dict(monotonic_ns=time.monotonic_ns(), data=_read('/sys/kernel/debug/clk/clk_summary')))
    return dict(resource_started_ns=start, resource_finished_ns=time.monotonic_ns(),
                clock_samples=clocks, debug=debug, pinctrl=pinctrl, regulators=regulators,
                i2c_devices=i2c, platform_devices=platform,
                capture_fds=inventory['openers'], fd_inventory=inventory)


def build_ids(raw: bytes):
    position, result = 0, []
    while position < len(raw):
        need(position + 12 <= len(raw), 'Truncated ELF note header')
        namesz, descsz, kind = struct.unpack_from('<III', raw, position)
        name = position + 12
        desc = (name + namesz + 3) & ~3
        end = (desc + descsz + 3) & ~3
        need(end <= len(raw), 'Truncated ELF note')
        if kind == 3 and raw[name:name + namesz] == b'GNU\0':
            result.append(raw[desc:desc + descsz].hex())
        position = end
    return result


def process_starttime(process):
    # comm can contain spaces, ')' or non-UTF-8 bytes.
    with open(os.path.join(process, 'stat'), 'rb') as stream:
        raw = stream.read(4096)
    marker = raw.rfind(b') ')
    need(marker >= 0, 'Invalid process stat')
    return int(raw[marker + 2:].split()[19])


def camera_device_flags(resolved):
    """Classify a resolved char-device sysfs path without opening any device.

    Sensor subdevices live below CCI clients, not below the CAMSS platform
    device. Only consider the reviewed CCI controller and sensor address.
    """
    if resolved is None:
        return dict(camss=False, camera_sensor=False)
    path = Path(resolved)
    # CCI bus numbers depend on probe order. Match by controller and client
    # address and require the adapter and client bus numbers to agree.
    sensor = re.match(r'^/sys/devices/platform/soc@0/1b0c000\.cci/i2c-(\d+)/\1-0010/',
                      str(path))
    return dict(camss='1b00020.camss' in path.parts, camera_sensor=bool(sensor))


def capture_inventory():
    """Exclude CAMSS and both sensor FD identities, including path aliases."""
    start = time.monotonic()
    nodes, openers, errors, races, count = [], [], [], 0, 0
    cache = {}

    def device(rdev):
        if rdev not in cache:
            major, minor = os.major(rdev), os.minor(rdev)
            path = Path(f'/sys/dev/char/{major}:{minor}')
            resolved = str(path.resolve(strict=True)) if path.exists() else None
            cache[rdev] = dict(major=major, minor=minor, sysfs=resolved,
                               **camera_device_flags(resolved))
        return cache[rdev]

    for path in sorted(Path('/dev').iterdir()):
        if not re.fullmatch(r'(?:media|video|v4l-subdev)\d+', path.name):
            continue
        info = path.stat()
        need(stat.S_ISCHR(info.st_mode), 'Expected a camera character node: ' + str(path))
        need(device(info.st_rdev)['sysfs'] is not None, 'Camera node lacks sysfs identity: ' + str(path))
        nodes.append(dict(path=str(path), uid=info.st_uid, gid=info.st_gid,
                          mode=oct(stat.S_IMODE(info.st_mode)), **device(info.st_rdev)))
    processes = ['/proc/' + p for p in os.listdir('/proc') if p.isdigit()]
    need(len(processes) <= 8192, 'Unexpected process inventory size')
    for process in processes:
        try:
            stamp = process_starttime(process)
            directory = process + '/fd/'
            descriptors = os.listdir(directory)
            found = []
            for number in descriptors:
                descriptor = directory + number
                count += 1
                need(count <= 100000 and time.monotonic() - start < 15,
                     'FD inventory bound exceeded')
                try:
                    info = os.stat(descriptor)
                    if stat.S_ISCHR(info.st_mode) and (
                            device(info.st_rdev)['camss'] or device(info.st_rdev)['camera_sensor']):
                        # Device identity suffices. No process names or targets are collected.
                        found.append(dict(pid=int(os.path.basename(process)), starttime=stamp,
                                          fd=number, **device(info.st_rdev)))
                except (FileNotFoundError, ProcessLookupError):
                    races += 1
                except OSError as exc:
                    errors.append(dict(path=str(descriptor), error=str(exc)))
            if process_starttime(process) != stamp:
                races += 1
                errors.append(dict(path=str(process), error='PID identity changed during FD scan'))
            else:
                openers.extend(found)
        except (FileNotFoundError, ProcessLookupError):
            races += 1
        except OSError as exc:
            errors.append(dict(path=str(process), error=str(exc)))
    return dict(nodes=nodes, openers=openers, errors=errors, races=races,
                processes=len(processes), descriptors=count, complete=not errors,
                elapsed_seconds=time.monotonic() - start)


def _is_directory(path):
    try:
        mode = path.stat().st_mode
    except FileNotFoundError:
        return False
    need(stat.S_ISDIR(mode), 'Unexpected module or driver path')
    return True


def module_state():
    module = Path('/sys/module') / MODULE_NAME
    driver = Path('/sys/bus/i2c/drivers') / MODULE_NAME
    state = dict(exists=False, driver_exists=False, parameters={}, errors=[],
                 bound_clients=[], stable=False)
    try:
        state['exists'] = _is_directory(module)
        state['driver_exists'] = _is_directory(driver)
        if state['driver_exists']:
            state['driver_module'] = str((driver / 'module').resolve(strict=True))
            state['bound_clients'] = sorted(p.name for p in driver.iterdir()
                if p.is_symlink() and re.fullmatch(r'\d+-[0-9a-f]{4}', p.name))
        if not state['exists']:
            state['stable'] = not state['driver_exists']
            return state
        note = (module / 'notes/.note.gnu.build-id').read_bytes()
        state['build_ids'] = build_ids(note)
        state['initstate'] = _read(module / 'initstate', 1024).strip()
        state['refcnt'] = _read(module / 'refcnt', 1024).strip()
        for name in ('resources_held', 'last_error', 'cleanup_error',
                     'active_stream', 'faulted', 'trace_controls'):
            state['parameters'][name] = _read(module / 'parameters' / name, 1024).strip()
        state['stable'] = note == (module / 'notes/.note.gnu.build-id').read_bytes()
    except (OSError, ValueError) as exc:
        state['errors'].append(str(exc))
    return state


def _validate_contract(build_id, trace, after):
    need(type(after) is bool, 'Expected explicit Boolean after')
    if build_id is None:
        need(trace is None, 'Unbound observation requires no trace flag')
    else:
        need(isinstance(build_id, str) and re.fullmatch(r'[0-9a-f]{40}', build_id),
             'Expected a full lowercase module build ID')
        need(trace in ('Y', 'N'), 'Expected trace_controls Y or N')


def assess_snapshot(raw, state, build_id, trace, before=None, after=False):
    """Check a captured observation without making any system calls.

    The caller selects the expected module and trace flag from a trusted profile.
    A prior observation can be supplied across a bind or unbind transition.
    """
    _validate_contract(build_id, trace, after)
    bound = build_id is not None
    fd = raw['fd_inventory']
    need(fd['complete'] and not fd['errors'], 'Incomplete camera descriptor inventory')
    need(not fd['openers'] and not raw.get('capture_fds'),
         'CAMSS/sensor descriptor exclusion is not established')
    need(not state['errors'] and state['stable'], 'Module state is incomplete or unstable')
    last_error = None
    if bound:
        need(state['exists'] and state['driver_exists'] and state.get('build_ids') == [build_id]
             and state.get('initstate') == 'live'
             and state.get('driver_module') == '/sys/module/' + MODULE_NAME,
             'Expected exact module/driver identity')
        params = dict(state['parameters'])
        need(params.pop('trace_controls', None) == trace, 'Capture trace parameter differs')
        result = params.pop('last_error', None)
        need(isinstance(result, str) and re.fullmatch(r'0|-[1-9][0-9]{0,3}', result),
             'Unexpected last_error value')
        last_error = int(result)
        need(-4095 <= last_error <= 0, 'last_error is outside the kernel errno range')
        # A sticky operation error is useful evidence during teardown. It never
        # exempts a faulted driver, held rail, active stream or cleanup error.
        need(last_error == 0 or after, 'Bound operation reported an error')
        need(params == dict(resources_held='0', cleanup_error='0', active_stream='N', faulted='N'),
             'Probe did not report clean idle state')
        rear = _one(raw['i2c_devices'], 'of_node', REAR)
        need(rear['driver'] == '/sys/bus/i2c/drivers/' + MODULE_NAME and
             state['bound_clients'] == [Path(rear['sysfs']).name],
             'Expected exact module/driver/client binding')
    else:
        need(not state['exists'] and not state['driver_exists'], 'Capture driver already exists')

    prior = before.get('assessment', before) if before is not None else None
    assessment = check_idle(raw, bound=bound, before=prior)
    return dict(resources=raw, assessment=assessment, module=state,
                media_nodes=[n['path'] for n in fd['nodes']
                             if n['camss'] and Path(n['path']).name.startswith('media')],
                cleanup_confirmed=True, power_clean=True, bound=bound, last_error=last_error)


def observe(build_id, trace, before=None, after=False):
    """Collect and assess one passive observation, raising ResourceError on failure.

    Use (None, None) for unbound, (baseline_id, 'Y') for the baseline and
    (capture_id, 'N') for capture. The caller must keep exclusive ownership
    across state transitions. No retries, device opens or module operations.
    """
    _validate_contract(build_id, trace, after)
    try:
        initial = module_state()
        raw = read_resources()
        final = module_state()
        need(initial == final, 'Module changed during resource observation')
        return assess_snapshot(raw, final, build_id, trace, before=before, after=after)
    except ResourceError:
        raise
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError,
            RuntimeError, OverflowError, struct.error) as exc:
        raise ResourceError('Invalid or unavailable camera resource observation') from exc
