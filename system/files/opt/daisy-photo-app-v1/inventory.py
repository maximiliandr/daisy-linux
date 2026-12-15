# SPDX-License-Identifier: GPL-2.0-or-later
"""Daisy, 2026-12-13. Validate fixed release inputs without running any of them."""
import hashlib
import json
import re
import stat
import struct
import sys
from pathlib import Path

PREFIX = Path('/opt/daisy-photo-app-v1')
SDK = Path('/opt/daisy-libcamera-v0.8.0')
CAPTURE = 'daisy_imx486_capture'
PROFILE = 'daisy_imx486_link_profile'
BASE = 'baseline.ko'
VIDEO = 'dual-mode.ko'
LINK = 'dual-link-profile.ko'
MODULES = {BASE: (CAPTURE, '0.3-live-controls-candidate'),
           VIDEO: (CAPTURE, '0.9-photo-video60-candidate'),
           LINK: (PROFILE, '0.4-photo-video60-profile')}
FILES = (*MODULES, 'daisy-camera', 'media.py', 'launch.py', 'supervisor.py',
         'inventory.py', 'resources.py', 'session.py', 'raw8/libcamera.so.0.8',
         'softisp/daisy_imx486_capture.yaml')
RELEASE = '7.3.9-msm8953-daisy-rc1'


def need(condition, message):
    if not condition:
        raise RuntimeError(message)


def trusted(path, directory=False):
    """Runtime only. The package and all ancestors belong to the administrator."""
    for p in (path, *path.parents):
        s = p.lstat()
        test = stat.S_ISDIR if p != path or directory else stat.S_ISREG
        need(test(s.st_mode) and s.st_uid == 0 and not s.st_mode & 0o022,
             'unsafe package ownership or type')


def note_ids(raw):
    result, offset = [], 0
    while offset + 12 <= len(raw):
        ns, ds, kind = struct.unpack_from('<III', raw, offset)
        a = offset + 12
        b = (a + ns + 3) & ~3
        end = (b + ds + 3) & ~3
        need(end <= len(raw), 'ELF_NOTE_BOUNDS')
        if kind == 3 and raw[a:a + ns] == b'GNU\0':
            result.append(raw[b:b + ds].hex())
        offset = end
    need(offset == len(raw), 'ELF_NOTE_TRAILING_DATA')
    return result


def module_metadata(raw):
    need(len(raw) >= 64 and raw[:7] == b'\x7fELF\x02\x01\x01', 'MODULE_ELF_CLASS')
    header = struct.unpack_from('<16sHHIQQQIHHHHHH', raw)
    need(header[1] == 1 and header[2] == 183 and header[8] == 64, 'MODULE_ELF_ARCH')
    offset, entsize, count, string_index = header[6], header[11], header[12], header[13]
    need(entsize == 64 and 0 < count <= 4096 and 0 < string_index < count and
         offset + count * entsize <= len(raw), 'MODULE_SECTION_BOUNDS')
    sections = [struct.unpack_from('<IIQQQQIIQQ', raw, offset + i * entsize) for i in range(count)]
    def section_data(section):
        begin, size = section[4], section[5]
        need(begin + size <= len(raw), 'MODULE_SECTION_DATA_BOUNDS')
        return raw[begin:begin + size]
    strings = section_data(sections[string_index])
    wanted = {}
    for section in sections:
        start = section[0]
        need(start < len(strings), 'MODULE_SECTION_NAME_BOUNDS')
        end = strings.find(b'\0', start)
        need(end >= 0, 'MODULE_SECTION_NAME_TERMINATOR')
        name = strings[start:end].decode('ascii')
        if name in ('.modinfo', '.note.gnu.build-id'):
            need(name not in wanted, 'MODULE_DUPLICATE_SECTION')
            wanted[name] = section_data(section)
    need(set(wanted) == {'.modinfo', '.note.gnu.build-id'}, 'MODULE_METADATA_MISSING')
    info = {}
    for item in wanted['.modinfo'].split(b'\0'):
        if item:
            key, value = item.decode().split('=', 1)
            info.setdefault(key, []).append(value)
    return dict(info=info, build_ids=note_ids(wanted['.note.gnu.build-id']))


def inspect(root, installed=False):
    result = {}
    for rel in FILES:
        path = root / rel
        if installed:
            trusted(path)
        st = path.lstat()
        need(stat.S_ISREG(st.st_mode) and 0 < st.st_size <= 64 * 1024**2, 'invalid input file')
        data = path.read_bytes()
        row = dict(sha256=hashlib.sha256(data).hexdigest())
        if rel in MODULES:
            name, version = MODULES[rel]
            elf = module_metadata(data)
            info = elf['info']
            need(info.get('name') == [name] and info.get('version') == [version],
                 'module role or version mismatch')
            need(info.get('vermagic') == [RELEASE + ' SMP preempt mod_unload aarch64'],
                 'kernel ABI mismatch')
            ids = elf['build_ids']
            need(len(ids) == 1 and re.fullmatch('[a-f0-9]{40}', ids[0]), 'build ID')
            row['id'] = ids[0]
        if rel in ('daisy-camera', 'raw8/libcamera.so.0.8'):
            types = (2, 3) if rel == 'daisy-camera' else (3,)
            need(len(data) >= 64 and data[:7] == b'\x7fELF\x02\x01\x01' and
                 struct.unpack_from('<H', data, 16)[0] in types and
                 data[18:20] == b'\xb7\x00' and data[52:54] == b'\x40\x00', 'AArch64 binary')
        result[rel] = row
    need(result[BASE]['id'] != result[VIDEO]['id'], 'duplicate driver')
    return result


def verified_ids():
    manifest = PREFIX / 'camera-release.json'
    trusted(manifest)
    need(manifest.stat().st_size <= 8192, 'inventory size')
    expected = json.loads(manifest.read_bytes())
    actual = inspect(PREFIX, installed=True)
    need(expected == actual, 'deployment differs from the reviewed build')
    return {key: actual[key]['id'] for key in MODULES}


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('Usage: python3 -I -B inventory.py STAGING_DIRECTORY')
    print(json.dumps(inspect(Path(sys.argv[1])), indent=2, sort_keys=True))
