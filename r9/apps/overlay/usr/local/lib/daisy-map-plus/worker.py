"""One local UI connection. The client can request a touch, never submit one."""
import gettext
_tr = gettext.translation("daisy", localedir="/usr/share/locale", fallback=True).gettext

import contextlib
import fcntl
import json
import os
from pathlib import Path
import runpy
import select
import socket
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE/'auth'))
import desktop
import checklog
import release_runtime
from enrollment import Refused
from profile import (DATA, LIVE, LEGACY_GATE, POSES, SELECTION, bank_hash, change_selection,
                     clean_name, display_name, enabled_entries, load_profile, private_read, profile_path, save)

desktop.ACTION = 'org.daisytools.MapPlus.manage'


@contextlib.contextmanager
def locked(path):
    with path.open('rb') as file:
        try:
            fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise Refused('busy') from None
        yield


def snapshot():
    selection = private_read(SELECTION)
    records = {slot:load_profile(slot) for slot in range(1,11) if profile_path(slot).exists()}
    names = {slot:display_name(slot, record) for slot,record in records.items()}
    return dict(calibrated=(DATA/'sensor/background.bin').is_file(),active=selection['slot'], enabled=[e['slot'] for e in enabled_entries(selection)],
                profiles={slot:len(r['samples']) for slot,r in records.items()},names=names,
                pending=[slot for slot,r in records.items() if r.get('pending')])


def select_profile(slot, refs, guard, enable=True):
    prior = private_read(SELECTION)
    target = change_selection(prior, slot, refs, enable)
    if prior == target:
        return
    unit = 'daisy-session-finger.service'
    def control(action):
        subprocess.run(['/usr/bin/systemctl', action, unit], check=True, timeout=16,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    guard()
    control('stop')
    try:
        guard()
        save(SELECTION, target)
        control('start')
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            pid = int(subprocess.check_output(['/usr/bin/systemctl','show',unit,'-p','MainPID','--value']))
            if pid:
                cmd = (Path('/proc')/str(pid)/'cmdline').read_bytes().split(b'\0')
                if target['slot'] == -1 and any(x.endswith(b'/gate_start.py') for x in cmd):
                    return
                ready = LIVE/'gate/ready'
                if ready.exists() and private_read(ready)['pid'] == pid and (LIVE/'gate/armed').exists():
                    expected = HERE/'gate_new.py' if target['slot'] or target.get('also') else LEGACY_GATE
                    if os.fsencode(expected) in cmd:
                        return
            time.sleep(.15)
        raise Refused('service')
    except Exception:
        save(SELECTION, prior)
        control('restart')
        raise


def serve(conn):
    peer = desktop.peer(conn)
    desk = desktop.Desktop()
    session, is_locked = desk.active()
    if is_locked or session.uid != 10000:
        raise Refused('locked')
    def guard():
        desk.check_caller(session, peer)
        if select.select([conn], [], [], 0)[0] and not conn.recv(1, socket.MSG_PEEK):
            raise Refused('closed')
    def send(**fields):
        conn.sendall(json.dumps(fields).encode())
    def request():
        nonlocal probe_finger, new_name
        payload = conn.recv(1024)
        if not payload:
            return '', 0
        fields = payload.decode('utf8').split(' ',2)
        if len(fields) == 3 and fields[0] == 'rename':
            try: new_name = clean_name(json.loads(fields.pop()))
            except (ValueError,TypeError,AttributeError): raise Refused('name') from None
        if len(fields) == 3 and fields[0] == 'check' and fields[2].isdigit() and 0 <= int(fields[2]) <= 10:
            probe_finger = int(fields.pop())
        if len(fields) != 2 or not fields[1].isdigit():
            raise Refused('request')
        return fields[0], int(fields[1])
    probe_finger = 0
    new_name = None
    guard()
    op, slot = request()
    if op == 'status':
        send(**snapshot())
        return
    if op not in ('enroll','create','rename','check','history','enable','delete','off','scan','calibrate'):
        raise Refused('request')
    if op not in ('scan','create','calibrate') or slot:
        profile_path(slot)
    api = runpy.run_path(str(LIVE/'service.py'))
    def capture():
        guard()
        def verify(full):
            if full:
                guard()
        def notify(row):
            send(event=row['event'])
        with locked(Path('/run/daisy-rear-id-ram-boot.lock')), tempfile.TemporaryDirectory(dir=os.environ['RUNTIME_DIRECTORY']) as tmp:
            return api['capture']('probe', max(0, slot-1), Path(tmp)/'probe.fp', None,
                                  notify, verify, True)['_private']['sample']
    if op not in ('check','history'):
        desktop.authenticate(peer, guard)
    if op == 'calibrate':
        with locked(DATA/'manage.lock'), locked(LIVE/'store/lock'):
            release_runtime.calibrate(guard)
        send(**snapshot())
        return
    if op=='create' and not (DATA/'sensor/background.bin').is_file():
        raise Refused('sensor')
    if op == 'scan':
        cfg = release_runtime.session()
        sys.argv = ['scope', cfg['session'], str(cfg['stamp']), str(cfg['pid']), str(cfg['start']), cfg['boot']]
        scope = runpy.run_path(str(HERE/'scope/reader.py'))
        monitor = scope['Session']()
        monitor.check()
        preview = scope['preview']
        preview.__globals__['mark'] = lambda *args: None
        conn.settimeout(2)
        send(scanner=True)
        while select.select([conn], [], [], 180)[0]:
            msg = conn.recv(4)
            if msg == b'S':
                guard()
                preview(conn, monitor)
            elif msg not in (b'UI', b'N', b'X'):
                break
        return
    with locked(DATA/'manage.lock'):
        selected = {e['slot'] for e in enabled_entries(private_read(SELECTION))}
        if op == 'off':
            select_profile(slot, [], guard, False)
        elif op == 'rename':
            if new_name is None: raise Refused('name')
            path = profile_path(slot) if slot else DATA/'legacy-name.json'
            record = load_profile(slot) if slot else {}
            record['name'] = new_name
            guard()
            save(path,record)
        elif op == 'delete':
            if slot in selected:
                raise Refused('active')
            guard()
            profile_path(slot).unlink()
        elif op in ('enroll','create'):
            if op == 'create':
                slot = next((s for s in range(1,11) if not profile_path(s).exists()),0)
                if not slot: raise Refused('full')
                used_names = set(snapshot()['names'].values())
                number = next(n for n in range(1,13) if _tr('Fingerprint {n}').format(n=n) not in used_names)
                save(profile_path(slot),dict(slot=slot,name=_tr('Fingerprint {number}').format(number=number),samples=[],pending=True))
            if slot in selected:
                raise Refused('active')
            data = load_profile(slot)
            if not data.get('pending'):
                data['pending'] = True
                save(profile_path(slot),data)
            samples = data['samples']
            send(count=len(samples), slot=slot, name=display_name(slot,data))
            idle = time.monotonic() + 180
            while time.monotonic() < idle:
                if not select.select([conn], [], [], .6)[0]:
                    guard()
                    continue
                command, cursor = request()
                if command == '':
                    return
                if command == 'finish' and cursor == len(samples) == len(POSES):
                    try:
                        with locked(LIVE/'store/lock'):
                            sample = capture()
                            matcher = runpy.run_path(str(LIVE/'matcher/step.py'))['Prepared']
                            outcome,_ = checklog.compare(api,samples,sample,matcher,LIVE/'matcher')
                            guard()
                    except (Refused,api['Stop']) as exc:
                        if str(exc) not in ('busy','timeout','unstable','sensor'): raise
                        outcome = str(exc)
                    if outcome == 'match':
                        select_profile(slot,samples,guard)
                        data['pending'] = False
                        save(profile_path(slot),data)
                        send(matched=True, **snapshot())
                        return
                    send(matched=False,retry=outcome,count=len(samples))
                    idle = time.monotonic() + 180
                    continue
                if command != 'take' or cursor != len(samples) or len(samples) >= len(POSES):
                    raise Refused('stale')
                guard()
                try:
                    with locked(LIVE/'store/lock'):
                        sample = capture()
                        q = api['clarity'](sample)
                        if not api['clear_frame'](q):
                            raise Refused('partial' if q['active'] < 36 else 'blur')
                        if any(m['sha256'] == sample['sha256'] for m in samples):
                            raise Refused('duplicate')
                        guard()
                        samples.append(sample)
                        save(profile_path(slot), data)
                    send(count=len(samples), slot=slot)
                except (api['Stop'], Refused) as exc:
                    if str(exc) not in ('partial','blur','duplicate','unstable','timeout','sensor','busy'):
                        raise
                    send(retry=str(exc), count=len(samples))
                idle = time.monotonic() + 180
            return
        else:
            refs = load_profile(slot)['samples'] if slot else json.loads((LIVE/'references.json').read_bytes())
            if not refs or (op == 'enable' and len(refs) != 30):
                raise Refused('incomplete')
            journal = DATA/'checks.sqlite3'
            bank = bank_hash(refs)
            if op == 'history':
                send(rows=checklog.history(journal,slot,bank))
                return
            try:
                with locked(LIVE/'store/lock'):
                    sample = capture()
                    prepared = runpy.run_path(str(LIVE/'matcher/step.py'))['Prepared']
                    outcome, score = checklog.compare(api, refs, sample, prepared, LIVE/'matcher')
                    guard()
            except (api['Stop'], Refused) as exc:
                if op != 'check' or str(exc) not in ('timeout','unstable','sensor','busy'):
                    raise
                outcome, score = str(exc), None
                guard()
            if op == 'check':
                checklog.record(journal, slot, bank, probe_finger, len(refs), outcome, score)
                send(matched=outcome=='match', rows=checklog.history(journal,slot,bank), **snapshot())
                return
            ok = outcome == 'match'
            if op == 'enable' and ok:
                select_profile(slot, refs, guard)
                if slot:
                    data = load_profile(slot)
                    if data.pop('pending',False):
                        save(profile_path(slot),data)
            send(matched=ok, **snapshot())
            return
        send(**snapshot())


if __name__ == '__main__':
    os.umask(0o077)
    with socket.socket(fileno=0) as client:
        try:
            serve(client)
        except Exception as exc:
            known = ('busy','locked','closed','stale','active','partial','blur','duplicate','unstable',
                     'timeout','sensor','denied','incomplete','service','desktop','request','name','full')
            try:
                client.sendall(json.dumps({'error':str(exc) if str(exc) in known else 'unavailable'}).encode())
            except OSError:
                pass
