"""Check the complete R9-rc6 download without fastboot or a phone. Python 3.11+."""
import gzip
import hashlib
from pathlib import Path
import struct
import sys

S = "daisy-phosh-7.3.11-r9-rc6.sparse.img"
G = "daisy-phosh-7.3.11-r9-rc6.img.gz"
L = "lk2nd-daisy-36m.img"
ARTIFACTS = {
    S: (2032332496, "c7b98bebe4232cabb2f119e6211dbccb080ecfefbe60206b9df90559098beb4c"),
    G: (806731689, "2c35a3677d59626a5065fee3c91e035c345c9a7187d3d4117de736ce1e849784"),
    L: (348176, "fe25dae20a4a8d25da19d2d4470351828d1cd885e07d4483ae7090a1e23609b0"),
}
RAW = "890ac64a007bc3a3487d716d17dfb7910d23cfa0f57b6fa4f18676933b3fde7b"

def check(condition, name):
    if not condition:
        raise ValueError(name)

def sparse(f):
    check(struct.unpack("<I4H4I", f.read(28)) ==
          (0xed26ff3a,1,0,28,12,4096,778240,6413,0), "sparse header")
    left = 778240
    for i in range(6413):
        kind, reserved, blocks, size = struct.unpack("<HHII",f.read(12))
        check(0 < blocks <= left and kind in (0xcac1,0xcac2), f"chunk {i}")
        left -= blocks
        remaining = blocks*4096
        check(size == 12+(remaining if kind == 0xcac1 else 4), "chunk length")
        if kind == 0xcac2:
            word = f.read(4)
            check(len(word) == 4, "fill word")
        while remaining:
            part = min(1048576,remaining)
            chunk = f.read(part) if kind == 0xcac1 else word*(part//4)
            check(len(chunk) == part, "short read")
            yield chunk
            remaining -= part
    check(not left and not f.read(1), "end of sparse image")

def verify(root):
    for name,(length,digest) in ARTIFACTS.items():
        f = root/name
        check(f.stat().st_size == length, name+" size")
        check((root/(name+".sha256")).read_text("ascii").split() == [digest,name],name+" manifest")
        with f.open("rb") as src:
            check(hashlib.file_digest(src,"sha256").hexdigest()==digest,name+" digest")
        print("OK",name,flush=True)
    h = hashlib.sha256()
    size = 0
    with (root/S).open("rb") as raw,gzip.open(root/G,"rb") as packed:
        for chunk in sparse(raw):
            check(chunk == packed.read(len(chunk)),f"difference near {size}")
            h.update(chunk)
            size += len(chunk)
        check(not packed.read(1), "trailing data")
    check(h.hexdigest()==RAW and size==3187671040,"full image")
    print("OK",size,"identical expanded bytes")

if __name__ == "__main__":
    if len(sys.argv)!=2:
        raise SystemExit("usage: python3 verify_assets.py FOLDER_WITH_ALL_SIX_DOWNLOADS")
    verify(Path(sys.argv[1]))
