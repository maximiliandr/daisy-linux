#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

if (( $# != 2 )); then
    echo "Usage: bash stage-kernel.sh BUILD_DIR NEW_PACKAGE_ROOT" >&2
    exit 2
fi

build=$(realpath -e "$1")
out=$build/out
src=$(realpath -e "$out/source")
release=$(<"$out/include/config/kernel.release")
test "$release" = 7.3.9-msm8953-daisy-rc1
test -s "$out/Module.symvers"
test -s "$out/modules.order"
mkdir -- "$2"
stage=$(realpath -e "$2")
export ARCH=arm64 LLVM=1
install -Dm644 "$out/arch/arm64/boot/Image.gz" "$stage/boot/vmlinuz"
install -m644 "$out/System.map" "$stage/boot/System.map"
install -m644 "$out/.config" "$stage/boot/config"
install -Dm644 "$build/standard.dtb" "$stage/boot/dtbs/qcom/msm8953-xiaomi-daisy.dtb"
install -Dm644 "$build/combined.dtb" "$stage/usr/share/daisy-kernel/$release/daisy-lab.dtb"
install -Dm644 "$out/include/config/kernel.release" "$stage/usr/share/kernel/postmarketos-qcom-msm8953/kernel.release"
install -Dm644 /dev/stdin "$stage/usr/share/mkinitfs/modules/45-daisy-cci.modules" <<< 'i2c-qcom-cci'
install -Dm644 /dev/stdin "$stage/etc/modprobe.d/daisy-usb.conf" <<< 'options u_ether daisy_keep_requests=1'
install -Dm644 /dev/stdin "$stage/usr/share/mkinitfs/modules/45-daisy-usb.modules" <<< 'u_ether'
install -Dm644 /dev/stdin "$stage/usr/share/mkinitfs/files/45-daisy-usb.files" <<< '/etc/modprobe.d/daisy-usb.conf'
make -s -j"${JOBS:-6}" -C "$src" O="$out" modules_install \
    INSTALL_MOD_PATH="$stage/usr" INSTALL_MOD_STRIP=1
for link in "$stage/usr/lib/modules/$release"/{source,build}; do
    if [[ -L $link ]]; then unlink "$link"; fi
done
depmod -b "$stage/usr" -F "$out/System.map" "$release"
