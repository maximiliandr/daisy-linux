#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Offline source audit, partial rebuild and reference-file verification for Daisy R9."""
import argparse
from hashlib import sha256
import json
import mmap
import os
from pathlib import Path
import re
import struct
import subprocess as sp
import sys

HERE = Path(__file__).resolve().parent
BASE = 'f4eba61cf06f2d9899e1a0431823daa59aab5cf5'
OLD = '7.3.9-msm8953-daisy-rc1'
NEW = '7.3.11-msm8953-daisy-rc1'
CONFIG = '17a1355d643330085994334cb41e6ce019345a8d0370f5b21476f74b3ee0d38c'
SYMVERS = '80a1eea0ee5ac9cdf795b70c57cb86a9d5c7ab27625b737732e56e87ae615e00'
AUDIO = ('q6adm.ko', 'snd-soc-apq8016-sbc.ko')
IIO = ('industrialio-configfs.ko', 'industrialio-sw-trigger.ko', 'iio-trig-hrtimer.ko')
AF = ('quick-return.patch', 'settle.patch', 'parallel-wb.patch')
UNAVAILABLE = {'fingerprint/driver', 'fingerprint/driver-wake',
               'components/isp/kernel', 'components/isp/secondary'}

def need(ok, text):
    if not ok:
        raise ValueError(text)

def sha(b):
    return sha256(b).hexdigest()

def enc(x):
    return (json.dumps(x, indent=2, sort_keys=True)+'\n').encode()

def read(path, expected):
    b = path.read_bytes()
    need(sha(b) == expected, 'input digest: '+str(path))
    return b

def notes_id(blob):
    ids = []
    off = 0
    while off+12<=len(blob):
        n,d,t = struct.unpack_from('<III',blob,off)
        off += 12
        owner = blob[off:off+n]
        off += (n+3)&~3
        if owner==b'GNU\0' and t==3:
            ids.append(blob[off:off+d].hex())
        off += (d+3)&~3
    need(off==len(blob) and len(ids)==1 and re.fullmatch('[a-f0-9]{40}',ids[0]),'unique build ID')
    return ids[0]

def sections(blob,names):
    need(blob[:7]==b'\x7fELF\x02\x01\x01' and blob[18:20]==b'\xb7\0','AArch64 ELF')
    off, step, num, strings = struct.unpack_from('<Q10xHHH',blob,40)
    need(step==64 and 0<strings<num and off+step*num<=len(blob),'ELF section header bounds')
    def data(i):
        a,n = struct.unpack_from('<QQ',blob,off+i*step+24)
        need(a+n<=len(blob),'ELF section bounds')
        return blob[a:a+n]
    table = data(strings)
    result = {}
    for i in range(num):
        start, = struct.unpack_from('<I',blob,off+i*step)
        name = table[start:table.index(b'\0',start)].decode()
        if name in names:
            need(name not in result,'duplicate ELF section')
            result[name] = data(i)
    need(set(result)==set(names),'missing ELF section '+str(names))
    return result

def module(b, release):
    need(b[16:18]==b'\1\0','relocatable module')
    s = sections(b,('.modinfo','.note.gnu.build-id'))
    note = s['.note.gnu.build-id']
    def field(name):
        vals = [v.split(b'=',1)[1].decode() for v in s['.modinfo'].split(b'\0') if v.startswith((name+'=').encode())]
        need(len(vals)==1, 'module metadata '+name)
        return vals[0]
    magic = field('vermagic')
    need(magic.rstrip()==release+' SMP preempt mod_unload aarch64','vermagic '+magic)
    return dict(name=field('name'),sha256=sha(b),id=notes_id(note),note_sha256=sha(note),
                depends=sorted(filter(None,field('depends').split(','))),vermagic=magic)


SOURCES = {
    'kernel/imx486': {'daisy_imx486_capture.ko':'dual-mode.ko'},
    'kernel/imx486/baseline': {'daisy_imx486_capture.ko':'baseline.ko'},
    'kernel/link-profile': {'daisy_imx486_link_profile.ko':'dual-link-profile.ko'},
    'fingerprint/driver': {'daisy_goodix_live.ko':'daisy_goodix_live.ko'},
    'fingerprint/driver-wake': {'daisy_goodix_contact.ko':'daisy_goodix_contact.ko'},
    'kernel/haptics': {'pmi8998-haptics.ko':'pmi8998-haptics.ko'},
    'gyro': {k:k for k in IIO}, 'mic': {k:k for k in AUDIO},
    'components/isp/kernel': {'daisy_camera_vfe.ko':'daisy_camera_vfe.ko'},
    'components/isp/secondary': {'daisy_depth.ko':'daisy_depth.ko'},
    'components/torch': {'daisy_lamp.ko':'daisy_lamp.ko'}}


def inventory(name):
    result = {}
    for line in (HERE/name).read_text().splitlines():
        h, path = line.split('  ')
        need(re.fullmatch('[a-f0-9]{64}', h) and path not in result and
             re.fullmatch(r'[A-Za-z0-9_./+-]+', path) and not Path(path).is_absolute()
             and '..' not in Path(path).parts, 'bad manifest row')
        result[path] = h
    return result

def verify_tree(path, entries):
    for filename, expected in entries.items():
        p = path/filename
        need(p.resolve(strict=True)==p and p.is_file(), 'regular file required: '+filename)
        read(p, expected)

def inputs(checkout, local):
    files = {}
    entries = inventory('checkout.sha256')
    need(len(entries)==25, 'checkout manifest')
    for path,h in entries.items():
        b = sp.check_output(['git','--no-optional-locks','-C',checkout,'show',BASE+':'+path])
        need(sha(b)==h, path)
        if not path.startswith('fingerprint/'):
            files[path.replace('kernel/next/torch/','components/torch/')] = b
    for name,h in local.items():
        if name.startswith('components/'):
            files[name] = read(HERE/name,h)
    return files

def linux_sources(kout, files):
    src = (kout/'source').resolve(strict=True)
    need((kout/'include/config/kernel.release').read_text().strip()==NEW, 'kernel release')
    read(kout/'.config',CONFIG)
    entries = inventory('linux.sha256')
    need(len(entries)==6, 'kernel source manifest')
    for name,h in entries.items():
        dest = ('mic/'+name.removeprefix('sound/soc/qcom/') if name.startswith('sound/') else
                ('gyro/' if name.startswith('drivers/iio/') else 'kernel/haptics/') + Path(name).name)
        files[dest] = read(src/name,h)
    return src

def prepare(work,files,patches):
    for n,b in files.items():
        f = work/n
        f.parent.mkdir(parents=True,exist_ok=True)
        f.write_bytes(b)
    for name,data in zip(AF,patches,strict=True):
        recount = ['--recount'] if name.endswith('parallel-wb.patch') else []
        sp.run(['git','apply','--no-index',*recount,'--whitespace=nowarn','-'],
               cwd=work,input=data,check=True)
    for n in ('isp/kernel/daisy_camera_vfe.c','isp/secondary/daisy_depth.c','torch/board.h'):
        p = work/'components'/n
        b = p.read_bytes()
        need(b.count(OLD.encode())==1,'expected one identity check in '+n)
        p.write_bytes(b.replace(OLD.encode(),NEW.encode()))
    for name,patch in [('kernel/haptics','kernel/haptics/0001-pmi8998-brake-and-magnitude.patch'),
                       ('mic','components/microphone/kernel/daisy-r8.patch')]:
        sp.run(['patch','-p4','--fuzz=0','--batch','--forward'],cwd=work/name,check=True,input=files[patch])
    (work/'mic/q6adm.c').write_bytes((work/'mic/qdsp6/q6adm.c').read_bytes())
    (work/'mic/daisy-pp.h').write_bytes(files['components/microphone/kernel/daisy-pp.h'])
    (work/'mic/Kbuild').write_text('obj-m := q6adm.o snd-soc-apq8016-sbc.o\n'
        'snd-soc-apq8016-sbc-y := apq8016_sbc.o\n'
        'ccflags-y += -I$(srctree)/sound/soc/qcom -I$(srctree)/sound/soc/qcom/qdsp6\n')
    (work/'gyro/Kbuild').write_text('obj-m := industrialio-configfs.o industrialio-sw-trigger.o iio-trig-hrtimer.o\n')
    (work/'kernel/haptics/Kbuild').write_text('obj-m := pmi8998-haptics.o\n')
    sp.run([sys.executable,'-I','-B','check_modes.py'],cwd=work/'kernel/imx486',check=True)


def identity(kout):
    with (kout/'vmlinux').open('rb') as f, mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as elf:
        notes = sections(elf,('.notes',))['.notes']
    return dict(id=notes_id(notes),notes_sha256=sha(notes),config=sha((kout/'.config').read_bytes()),
                symvers=sha((kout/'Module.symvers').read_bytes()),release=NEW)

def exports(p):
    return set(re.findall(r'\b__ksymtab_(\w+)',sp.check_output(['llvm-nm','--defined-only',p],text=True)))

def build(kout,src,out,jobs,kid):
    root = out/'modules'
    root.mkdir()
    old = json.loads((HERE/'metadata.json').read_bytes())
    flags = ' '.join(f'-ffile-prefix-map={a}={b}' for a,b in [
        (src,'/daisy-kernel/source'),(kout,'/daisy-kernel/out'),(out,'/daisy-external')])
    symbols = {s.split()[1] for s in (kout/'Module.symvers').read_text().splitlines() if s.strip()}
    result = {}
    for part,entries in SOURCES.items():
        if part in UNAVAILABLE:
            continue
        folder = out/'work'/part
        print('Kbuild:',part,flush=True)
        sp.run(['make','-s','-C',src,'O='+str(kout),'M='+str(folder),'ARCH=arm64','LLVM=1',
                'KCFLAGS='+flags,'-j'+str(jobs),'modules'],check=True)
        extra = {s.split()[1] for s in (folder/'Module.symvers').read_text().splitlines() if s.strip()}
        for source,n in entries.items():
            f = folder/source
            if n in AUDIO:
                stock = kout/'sound/soc/qcom'/('qdsp6' if n=='q6adm.ko' else '')/n
                need(exports(f)==exports(stock),'EANS export mismatch '+n)
            imports = {l.split()[-1] for l in sp.check_output(['llvm-nm','-u',f],text=True).splitlines()
                       if l.split() and l.split()[0]=='U'}
            absent = imports-symbols-extra
            need(not absent, 'unresolved imports '+n+' '+str(sorted(absent)))
            sp.run(['llvm-strip','--strip-debug','-o',root/n,f],check=True)
            b = (root/n).read_bytes()
            row = module(b,NEW)
            need(OLD.encode() not in b and row['name']==old[n]['name'] and
                 row['depends']==old[n]['depends'], 'stale module or changed dependencies '+n)
            need(n not in result, 'module identity '+n)
            result[n] = row
    expected = {n for p,t in SOURCES.items() if p not in UNAVAILABLE for n in t.values()}
    need(set(result)==expected and len(result)==10,'wrong module set')
    need(identity(kout)==kid,'changed kernel build')
    (out/'manifest.json').write_bytes(enc(dict(kernel=kid,modules=result,af=AF)))
    print('Verified',len(result),'modules in',root)



def main():
    a = argparse.ArgumentParser(description=__doc__)
    a.add_argument('action',choices=('audit','prepare','build','verify-root'))
    a.add_argument('path',type=Path,help='Daisy Git checkout, or an offline extracted system for verify-root')
    a.add_argument('--kout',type=Path,help='kernel output directory containing .config and source link')
    a.add_argument('--output',type=Path,help='new directory for prepare or build')
    a.add_argument('--jobs',type=int,default=3,choices=range(1,9))
    args = a.parse_args()
    os.environ.update(LC_ALL='C',GIT_CONFIG_GLOBAL=os.devnull,GIT_CONFIG_SYSTEM=os.devnull,
        GIT_NO_LAZY_FETCH='1',KBUILD_BUILD_TIMESTAMP='Mon Dec 14 12:00:00 UTC 2026',
        KBUILD_BUILD_VERSION='1',KBUILD_BUILD_USER='daisy',KBUILD_BUILD_HOST='builder')
    local = inventory('SHA256SUMS')
    verify_tree(HERE,local)
    installed = inventory('installed.sha256')
    all_names = {n for names in SOURCES.values() for n in names.values()}
    need(len(installed)==len(all_names)==14 and all_names=={Path(k).name for k in installed},'module list')
    path = args.path.resolve(strict=True)
    if args.action=='verify-root':
        need(path!=Path(path.anchor), 'use an offline extraction directory')
        verify_tree(path,installed)
        print('All 14 external modules match the reference image.')
        return
    files = inputs(path,local)
    print('Verified local source bundle and 25 Git inputs. Inventory covers 14 modules.')
    if args.kout:
        kout = args.kout.resolve(strict=True)
        src = linux_sources(kout,files)
        print('Verified kernel release, configuration and six kernel inputs.')
    if args.action=='audit':
        return
    need(args.kout and args.output, 'use --kout and --output')
    need(sys.platform=='linux' and os.getuid()!=0, 'build as an unprivileged Linux user')
    os.umask(0o077)
    out = args.output.resolve()
    need(re.fullmatch(r'[/A-Za-z0-9_.-]+',str(out)) and
         not any(out.is_relative_to(p) for p in (HERE,path,kout,src)), 'choose a separate build directory')
    if args.action=='build':
        read(kout/'Module.symvers',SYMVERS)
        need('clang version 22.1.3' in sp.check_output(['clang','--version'],text=True),'LLVM version')
        kid = identity(kout)
    out.mkdir(mode=0o700)
    os.environ['TMPDIR']=str(out)
    prepare(out/'work',files,[read(HERE/'patches'/p,local['patches/'+p]) for p in AF])
    print('Partial source build. Two Goodix modules, VFE and depth are excluded.')
    if args.action=='build':
        build(kout,src,out,args.jobs,kid)
        reference = {Path(k).name:v for k,v in installed.items()}
        diff = [p.name for p in (out/'modules').glob('*.ko') if sha(p.read_bytes())!=reference[p.name]]
        need(not diff,'built modules differ from the reference image: '+', '.join(sorted(diff)))
        print('All 10 rebuilt modules match the reference image.')

if __name__=='__main__':
    main()
