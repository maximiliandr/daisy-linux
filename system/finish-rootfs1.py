#!/usr/bin/env python3
"""Package a compact r8 userdata image after recording a full offline ext4 check."""
import argparse
import gzip
import hashlib
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path


NAME = "daisy-phosh-7.3.9-r8-rootfs1"
CHUNK = 4 * 1024**2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path, help="compact r8 raw image produced by image.sh")
    parser.add_argument("output", type=Path, help="new directory for both release formats and checksums")
    args = parser.parse_args()
    if args.output.exists() or not args.raw.is_file():
        parser.error("Provide an existing raw image and a new output directory")

    with tempfile.TemporaryDirectory(dir=args.output.parent) as temp:
        work = Path(temp)
        raw = work / "userdata.img"
        root = work / "root.ext4"
        shutil.copyfile(args.raw, raw)
        with raw.open("rb") as src:
            mbr = src.read(512)
            if len(mbr) != 512 or mbr[510:] != b"\x55\xaa" or mbr[466] != 0x83:
                raise ValueError("Expected the r8 MBR with a Linux root partition")
            start, sectors = struct.unpack_from("<II", mbr, 470)
            if (start, sectors) != (999424, 5226496) or raw.stat().st_size != (start + sectors) * 512:
                raise ValueError("Unexpected compact r8 root partition boundaries")
            src.seek(start * 512)
            with root.open("xb") as dst:
                shutil.copyfileobj(src, dst, CHUNK)
        # A read-only check after the last mount leaves the old check timestamp.
        # First-boot resize2fs needs the completed check recorded in the superblock.
        result = subprocess.run(["e2fsck", "-fp", root])
        if result.returncode not in (0, 1):
            raise SystemExit(result.returncode or 1)
        subprocess.run(["e2fsck", "-fn", root], check=True)
        with raw.open("r+b") as dst, root.open("rb") as src:
            dst.seek(start * 512)
            shutil.copyfileobj(src, dst, CHUNK)
        root.unlink()

        ready = work / "assets"
        ready.mkdir()
        compressed = ready / (NAME + ".img.gz")
        sparse = ready / (NAME + ".sparse.img")
        with compressed.open("xb") as dst:
            subprocess.run(["gzip", "-n", "-3", "-c", raw], stdout=dst, check=True)
        subprocess.run(["img2simg", raw, sparse], check=True)
        restored = work / "restored.img"
        subprocess.run(["simg2img", sparse, restored], check=True)
        with raw.open("rb") as src, restored.open("rb") as decoded, gzip.open(compressed, "rb") as unzipped:
            reference = hashlib.file_digest(src, "sha256").digest()
            if any(hashlib.file_digest(f, "sha256").digest() != reference for f in (decoded, unzipped)):
                raise ValueError("Packaged images do not both expand to the corrected raw image")
        for asset in (compressed, sparse):
            with asset.open("rb") as src:
                checksum = hashlib.file_digest(src, "sha256").hexdigest()
            (ready / (asset.name + ".sha256")).write_text(f"{checksum}  {asset.name}\n", encoding="ascii")
        ready.rename(args.output)


if __name__ == "__main__":
    main()
