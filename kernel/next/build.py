#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build the next Daisy kernel from a disposable copy of the r8 inputs."""
import argparse
import shutil
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
BASE = HERE.parent
FILES = (
    "board/daisy-combined.dts",
    "board/lab-opps.dtsi",
    "daisy_defconfig",
    "rc7/build.sh",
    "rc7/board.patch",
    "rc7/base/0001-scm.patch",
    "rc7/base/0002-smbchg.patch",
    "rc7/patches/0001-csiphy.patch",
    "rc7/patches/0003-camss.patch",
    "rc7/usb/0001-keep-ncm-requests.patch",
    "rc7/clocks/0001-daisy-gpu-default.patch",
)


def prepare(dst):
    for rel in FILES:
        target = dst / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(BASE / rel, target)
    shutil.copyfile(HERE / "ak09918-scale.patch", dst / "rc7/base/0003-ak09918-scale.patch")
    shutil.copyfile(HERE / "ak09918-buffer.patch", dst / "rc7/base/0004-ak09918-buffer.patch")
    shutil.copyfile(HERE / "pmi8994-fg-timeout.patch", dst / "rc7/base/0005-pmi8994-fg-timeout.patch")
    subprocess.run(["git", "apply", "--no-index", "--whitespace=error",
                    HERE / "inputs.patch"], cwd=dst, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prepare-only", action="store_true", help="stop after kernel configuration and DTBs")
    parser.add_argument("graph", type=Path)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    graph = args.graph.resolve(strict=True)
    archive = args.archive.resolve(strict=True)
    output = args.output.absolute()
    if output.exists() or output.is_symlink():
        parser.error("output must be a new directory")
    with TemporaryDirectory(prefix="daisy-next-") as temp:
        inputs = Path(temp)
        prepare(inputs)
        cmd = ["bash", inputs / "rc7/build.sh"]
        if args.prepare_only:
            cmd.append("--prepare-only")
        subprocess.run([*cmd, graph, archive, inputs, output], check=True)


if __name__ == "__main__":
    main()
