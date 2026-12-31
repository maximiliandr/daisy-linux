"""Initialize clean Daisy state and bind enrolled prints to an authenticated local session."""
import hashlib
import itertools
import json
import os
from pathlib import Path
import runpy
import stat
import struct
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE/'auth')]
from profile import DATA, LIVE, SELECTION, bank_hash, enabled_entries, private_read, selected_samples


def atomic(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        tmp = Path(file.name)
        try:
            file.write(data)
            file.flush()
            os.fsync(file.fileno())
            file.close()
            os.replace(tmp, path)
            fd = os.open(path.parent, os.O_DIRECTORY)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
        finally:
            tmp.unlink(missing_ok=True)


def record(path, data):
    atomic(path, json.dumps(data, separators=(',', ':')).encode())


def initialize():
    DATA.mkdir(mode=0o700, exist_ok=True)
    (DATA/'sensor').mkdir(mode=0o700, exist_ok=True)
    if not SELECTION.exists():
        record(SELECTION, {'slot': -1, 'digest': None})
    for path in (DATA/'manage.lock', DATA/'sensor/lock', Path('/run/daisy-rear-id-ram-boot.lock')):
        path.touch(mode=0o600, exist_ok=True)
    atomic(LIVE/'boot', Path('/proc/sys/kernel/random/boot_id').read_bytes())


def shell_binaries():
    """Keep the distro fallback and trust the local LED build only by identity."""
    yield Path('/usr/libexec/phosh').stat()
    local = Path('/usr/libexec/daisy/phosh')
    try:
        with local.open('rb') as stream:
            info = os.fstat(stream.fileno())
            if (stat.S_ISREG(info.st_mode) and info.st_uid == 0 and not info.st_mode & 0o022
                    and os.path.samestat(info, local.lstat())
                    and hashlib.sha256(stream.read()).hexdigest() ==
                    '69b3789f6d194931338fe50cb8d57810d401994982e786b680d6eccb8d891836'):
                yield info
    except OSError:
        return


def session():
    from desktop import Desktop, process_start
    from enrollment import require
    desk = Desktop()
    local, locked = desk.active()
    require(not locked and local.uid == 10000 and local.name == 'user','locked')
    binaries = tuple(shell_binaries())
    matches = []
    for proc in Path('/proc').glob('[0-9]*'):
        try:
            if proc.stat().st_uid != local.uid:
                continue
            exe = (proc/'exe').stat()
            if any(os.path.samestat(exe, binary) for binary in binaries):
                pid = int(proc.name)
                matches.append((pid, process_start(pid,local.uid)))
        except (FileNotFoundError, ProcessLookupError, PermissionError):
            continue
    require(len(matches)==1,'desktop')
    pid,start = matches[0]
    desk.verify(local,locked=False)
    return dict(session=local.sid, stamp=local.stamp, pid=pid,start=start,boot=(LIVE/'boot').read_text().strip())


def permitted_selection():
    selection = private_read(SELECTION)
    entries = enabled_entries(selection)
    if not entries or any(item['slot'] < 1 for item in entries):
        raise ValueError('empty selection')
    banks = [selected_samples(item) for item in entries]
    return selection,banks


def bind():
    cfg=session()
    selection,banks=permitted_selection()
    key=LIVE/'references.json'
    record(key,banks[0])
    cfg.update(selection=selection,bank=bank_hash(banks[0]),refs=hashlib.sha256(key.read_bytes()).hexdigest(),
               background=hashlib.sha256((DATA/'sensor/background.bin').read_bytes()).hexdigest(),
               files=json.loads((HERE/'runtime-files.json').read_text()))
    if cfg['boot']!=Path('/proc/sys/kernel/random/boot_id').read_text().strip() or session()!={
        k:cfg[k] for k in ('session','stamp','pid','start','boot')}:
        raise ValueError('session changed')
    record(LIVE/'phosh-pin.json',cfg)


def arm(api,cfg,seat):
    # Revalidate selection and local login every time this service is started.
    selection,banks=permitted_selection()
    if selection!=cfg['selection'] or session()!={k:cfg[k] for k in ('session','stamp','pid','start','boot')}:
        raise ValueError('stale binding')
    guide={'slot':selection['slot'],'bank':banks[0]}
    if cfg['bank']!=bank_hash(guide['bank']):
        raise ValueError('bank changed')
    def pinned(a):
        return a is guide and private_read(SELECTION)==selection and private_read(LIVE/'phosh-pin.json')==cfg
    def permit(a):
        if not pinned(a):
            return None
        try:
            ticket=private_read(LIVE/'gate/armed')
        except FileNotFoundError:
            return None
        if (ticket.get('bank')==cfg['bank'] and 0<ticket['created']<=api['bootsec']() and
                type(ticket.get('fails')) is int and ticket['fails']>=0):
            return ticket
        return None
    def current(slot):
        if slot!=1:
            raise ValueError('invalid guide')
        return guide
    api.update(read_guide=current,pinned=pinned,permit=permit,personal_mode=lambda:pinned(guide))
    record(LIVE/'gate/armed',dict(bank=cfg['bank'],created=api['bootsec'](),fails=0))


def calibrate(guard):
    from enrollment import Refused
    cap=runpy.run_path(str(HERE/'capture.py'))
    background=DATA/'sensor/background.bin'
    if background.exists() or any(DATA.glob('finger-*.json')):
        raise Refused('stale')
    deadline=cap['now']()+18
    try:
        # The worker owns the same store lock as the gate. sensor() takes the camera lock as well.
        with cap['sensor'](deadline) as fd:
            frames=cap['frames'](fd,deadline)
            next(frames)
            batch=[]
            for frame in itertools.islice(frames,3):
                guard()
                batch.append(frame)
            median=[sorted(pixel)[1] for pixel in zip(*batch)]
            for frame in batch:
                span,_=cap['normalize'](median,frame)
                if span>=75:
                    raise Refused('unstable')
    except cap['Failure'] as exc:
        raise Refused(str(exc)) from exc
    guard()
    atomic(background,struct.pack('<4I5120H',0x31424644,1,80,64,*median))


if __name__=='__main__' and sys.argv[1:]==['initialize']:
    initialize()

