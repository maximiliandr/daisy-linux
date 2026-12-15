"""Finish a prepared Daisy chroot using the image stage of pmbootstrap 3.13.0."""
import hashlib
import os
from pathlib import Path
import sys

import pmb
from pmb.chroot.init import mark_in_chroot
from pmb.core import Chroot, ChrootType
from pmb.core.context import get_context
from pmb.install._install import install_system_image


def main():
    if len(sys.argv) != 2 or pmb.__version__ != "3.13.0":
        raise SystemExit("Expected pmbootstrap 3.13.0 and one prepared configuration file")
    config = Path(sys.argv[1]).resolve(strict=True)
    sys.argv[1:] = ["--as-root", "-c", str(config), "install"]
    pmb.parse.arguments()
    pmb.require_programs()
    context = get_context()
    if context.config.device != "qcom-msm8953" or context.config.ui != "phosh":
        raise SystemExit("Expected a prepared qcom-msm8953 Phosh system")
    root = Chroot(ChrootType.ROOTFS, context.config.device)
    kernel = (root / "boot/vmlinuz").read_bytes()
    if hashlib.sha256(kernel).hexdigest() != "f37dfa8541c9b5b3e75c518799140cd16c640e9ed39f023ca62387a806f93502":
        raise SystemExit("Prepared rootfs contains a different kernel")
    pmb.chroot.init(Chroot.native())
    pmb.chroot.apk.install(pmb.config.install_native_packages, Chroot.native(), build=False)
    images = Chroot.native() / "home/pmos/rootfs"
    if any(images.glob("qcom-msm8953*.img")):
        raise SystemExit("Keep the existing test images before starting a new build")
    mark_in_chroot(root)
    os.umask(0o022)
    install_system_image(cipher="", filesystem="ext4", full_disk_encryption=False,
                         install_cgpt=False, install_local_pkgs=False, iter_time="",
                         rsync=False, sector_size=None, sparse=False, verbose=False,
                         chroot=root, step=3, steps=4, disk=None)


if __name__ == "__main__":
    main()
