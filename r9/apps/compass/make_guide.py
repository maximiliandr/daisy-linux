# SPDX-License-Identifier: GPL-2.0-only
"""Package the same projected model as the MP4 for offline random access in GTK."""
from io import BytesIO
from pathlib import Path
import zipfile
import os
import hashlib
import json
from PIL import Image, ImageChops
from motion import scene, BG

OUT=Path(__file__).resolve().parent
N=200
def render():
    dest=OUT/'motion-frames.zip'
    tmp=dest.with_suffix('.zip.tmp')
    with zipfile.ZipFile(tmp,'w',compression=zipfile.ZIP_STORED) as pack:
        for axis in range(3):
            for tick in range(12,189):
                raw=scene(axis,tick/N,1.0,simple=True)
                # The same aspect ratio as the portrait widget. No fonts or captions in the bitmap.
                box=(96,194,768,818)
                view=raw.crop(box)
                bg=Image.new('RGB',view.size,BG)
                x,y,x2,y2=ImageChops.difference(view,bg).getbbox()
                if min(x,view.width-x2,y,view.height-y2)<1: raise ValueError((axis,tick,x,y,x2,y2))
                view=view.resize((336,312),Image.Resampling.LANCZOS)
                out=BytesIO()
                view=view.quantize(128,method=Image.Quantize.FASTOCTREE,dither=Image.Dither.NONE)
                view.save(out,format='PNG',compress_level=5)
                meta=zipfile.ZipInfo(f'{axis}-{tick}.png',date_time=(2026,12,29,0,0,0))
                meta.external_attr=0o644<<16
                pack.writestr(meta,out.getvalue())
            print('movement',axis+1,'done',flush=True)
    with zipfile.ZipFile(tmp) as pack:
        assert len(pack.namelist())==3*177 and not pack.testzip()
        for name in pack.namelist():
            with Image.open(BytesIO(pack.read(name))) as frame:
                frame.load()
                assert frame.size==(336,312) and frame.mode=='P'
    os.replace(tmp,dest)
    print(dest.name,dest.stat().st_size,hashlib.sha256(dest.read_bytes()).hexdigest())
if __name__=='__main__':render()
