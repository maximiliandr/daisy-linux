"""Volatile SIGFM diagnostics. No images or descriptors on disk."""
import base64,hashlib,subprocess,os,time
from pathlib import Path
HERE=Path(__file__).resolve().parent
def pixels(m):
    p=base64.b64decode(m['pgm'],validate=True)
    if len(p)!=4849 or p[:13]!=b'P5\n78 62\n255\n' or hashlib.sha256(p).hexdigest()!=m['sha256']:raise ValueError()
    return p[13:]
def matrix(tests,refs,angles=5,profile=0):
    if not 1<=len(refs)<=40 or not 1<=len(tests)<=64 or angles not in (5,11) or profile not in (0,1,2):raise ValueError()
    data=bytes((len(refs),len(tests),angles,profile))+b''.join(pixels(m) for m in refs+tests)
    env=dict(PATH='/usr/bin:/bin',LD_LIBRARY_PATH='/run/daisy-fingerprint/lib',OPENCV_OPENCL_RUNTIME='disabled',OPENCV_FOR_THREADS_NUM='1')
    start=time.monotonic()
    p=subprocess.run([str(HERE/'simd')],input=data,env=env,capture_output=True,timeout=10 if len(tests)==1 else 120)
    ms=round(1000*(time.monotonic()-start))
    rows=[list(map(int,l.split())) for l in p.stdout.splitlines()]
    if p.returncode or len(rows)!=len(tests)*len(refs) or any(len(r)!=angles or min(r)<0 or max(r)>240 for r in rows):raise ValueError()
    return [rows[k:k+len(refs)] for k in range(0,len(rows),len(refs))],ms
