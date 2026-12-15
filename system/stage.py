"""Assemble the RC2 application package in a new directory."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import wave

HERE = Path(__file__).resolve().parent
CAMERA = Path("opt/daisy-photo-app-v1")


def digest(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def tone(path, frequency):
    with wave.open(str(path), "wb") as track:
        track.setparams((1, 2, 16000, 0, "NONE", "not compressed"))
        track.writeframes(b"".join(struct.pack("<h", int(3000 * math.sin(math.pi*i/1280)**2
                                                        * math.sin(2*math.pi*i*frequency/16000)))
                                   for i in range(1280)))


def stage(inputs, camera, target):
    with camera.open("rb") as exe:
        header = exe.read(20)
    if header[:6] != b"\x7fELF\x02\x01" or header[18:20] != b"\xb7\x00":
        raise ValueError("Expected the little-endian AArch64 Daisy camera executable")
    if target.exists() or target.is_symlink():
        raise FileExistsError(target)
    manifest = json.loads((HERE / "payload.json").read_text())
    with tempfile.TemporaryDirectory(dir=target.parent) as scratch:
        root = Path(scratch) / "files"
        root.mkdir(mode=0o755)
        for key, entry in manifest.items():
            path = root / key
            path.parent.mkdir(parents=True, exist_ok=True)
            if "link" in entry:
                path.symlink_to(entry["link"])
                continue
            if key == str(CAMERA / "daisy-camera"):
                shutil.copyfile(camera, path)
            elif entry["kind"] == "source":
                shutil.copyfile(HERE / "files" / key, path)
            elif entry["kind"] == "input":
                shutil.copyfile(inputs / key, path)
            elif entry["kind"] == "tone":
                tone(path, {"begin": 620, "done": 830}[path.stem])
            else:
                raise ValueError(key)
            if "sha256" in entry and key != str(CAMERA / "daisy-camera") and digest(path) != entry["sha256"]:
                raise ValueError(f"Incorrect build input: {key}")
            path.chmod(int(entry["mode"], 8))
        inventory_file = root / CAMERA / "camera-release.json"
        inventory = json.loads(inventory_file.read_text())
        for name, metadata in inventory.items():
            payload = root / CAMERA / name
            if payload.is_file():
                metadata["sha256"] = digest(payload)
        inventory_file.write_text(json.dumps(inventory, indent=2) + "\n")
        locale = root / "usr/share/locale/ru/LC_MESSAGES/daisy.mo"
        locale.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["msgfmt", "--check", "-o", str(locale), str(HERE.parent / "po/ru.po")], check=True)
        root.rename(target)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inputs", type=Path, help="directory with the pinned AArch64 inputs listed in payload.json")
    parser.add_argument("camera", type=Path, help="camera executable from this checkout")
    parser.add_argument("output", type=Path, help="new package staging directory")
    args = parser.parse_args()
    stage(args.inputs, args.camera, args.output)
