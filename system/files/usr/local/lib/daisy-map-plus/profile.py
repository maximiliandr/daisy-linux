"""Daisy Map+ enrollment order and protected, independent user profiles."""
import gettext
_tr = gettext.translation("daisy", localedir="/usr/share/locale", fallback=True).gettext

import hashlib
import json
import os
from pathlib import Path
import stat
import tempfile
import unicodedata

DATA = Path('/var/lib/daisy-map-plus')
LIVE = Path('/run/daisy-fingerprint')
APP = Path('/usr/local/lib/daisy-map-plus')
SELECTION = DATA / 'active.json'
LEGACY_GATE = Path('/usr/local/lib/daisy-finger-release-d9054b0a42b0/gate.py')
GATE_HASH = 'd9054b0a42b0cc8f4afe93d2b9abb3b66dfa03e09daa34addfe7bedc5d8299a6'
STEPS = (('center', 8), ('left', 3), ('right', 3), ('tip', 3), ('base', 3),
         ('left', 2), ('right', 2), ('left', 2), ('right', 2), ('left', 2))
POSES = tuple(pose for pose, count in STEPS for _ in range(count))
FINGERS = (_tr('Thumb'), _tr('Index'), _tr('Middle'), _tr('Ring'), _tr('Little'))


def label(slot):
    return (_tr('Left hand') if slot <= 5 else _tr('Right hand')) + ' · ' + FINGERS[(slot - 1) % 5].lower()


def profile_path(slot):
    if type(slot) is not int or not 1 <= slot <= 10:
        raise ValueError('finger')
    return DATA / f'finger-{slot}.json'


def private_read(path):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_uid or info.st_nlink != 1 or info.st_mode & 0o077:
        raise ValueError('permissions')
    return json.loads(path.read_bytes())


def save(path, data):
    with tempfile.NamedTemporaryFile(dir=DATA, delete=False) as out:
        tmp = Path(out.name)
        try:
            out.write(json.dumps(data, separators=(',', ':')).encode())
            out.flush()
            os.fsync(out.fileno())
            out.close()
            os.replace(tmp, path)
            directory = os.open(DATA, os.O_DIRECTORY)
            try:
                os.fsync(directory)
            finally:
                os.close(directory)
        finally:
            tmp.unlink(missing_ok=True)


def load_profile(slot):
    data = private_read(profile_path(slot))
    samples = data['samples']
    if data['slot'] != slot or len(samples) > 30 or len({m['sha256'] for m in samples}) != len(samples):
        raise ValueError('profile')
    return data


def bank_hash(samples):
    return hashlib.sha256(json.dumps(samples, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


def selected_samples(selection):
    if selection['slot'] == 0:
        samples = private_read(LIVE/'references.json')
        if len(samples) != 30 or len({m['sha256'] for m in samples}) != 30:
            raise ValueError('legacy bank')
        return samples
    samples = load_profile(selection['slot'])['samples']
    if len(samples) != 30 or bank_hash(samples) != selection['digest']:
        raise ValueError('profile')
    return samples


def enabled_entries(selection):
    first = {'slot':selection['slot'], 'digest':selection['digest']}
    extra = selection.get('also', [])
    entries = ([first] if first['slot'] != -1 else []) + extra
    slots = [item['slot'] for item in entries]
    if first['slot'] == -1 and extra or len(slots) != len(set(slots)):
        raise ValueError('selection')
    for item in entries:
        slot = item['slot']
        if type(slot) is not int or not 0 <= slot <= 10 or (slot == 0) != (item['digest'] is None):
            raise ValueError('selection')
    return entries


def change_selection(prior, slot, refs, enable):
    entries = enabled_entries(prior)
    if enable:
        item = {'slot':slot, 'digest':bank_hash(refs) if slot else None}
        if item in entries:
            return prior
        if len(refs) != 30 or any(e['slot'] == slot for e in entries):
            raise ValueError('profile')
        entries.append(item)
    else:
        entries = [item for item in entries if item['slot'] != slot]
    if not entries:
        return {'slot':-1, 'digest':None}
    return dict(entries[0], **({'also':entries[1:]} if len(entries)>1 else {}))


def clean_name(value):
    name = value.strip()
    if not 1 <= len(name) <= 40 or not name.isprintable() or any(unicodedata.category(c).startswith('C') for c in name):
        raise ValueError('name')
    return name


def display_name(slot, record):
    if 'name' in record:
        return record['name']
    if slot == 0:
        return _tr('Saved fingerprint')
    hand = _tr('Left') if slot <= 5 else _tr('Right')
    return hand+' '+FINGERS[(slot-1)%5].lower()
