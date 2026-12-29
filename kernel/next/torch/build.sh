#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build an external module and a host test. Nothing is installed or loaded.
set -euo pipefail
export LC_ALL=C
if (( $# != 2 )); then
    echo "usage: bash build.sh KERNEL_WORK NEW_DIRECTORY" >&2
    exit 2
fi
here=$(dirname "$(realpath -e "$0")")
O=$(realpath -e "$1/out")
K=$(realpath -e "$O/source")
test "$(cat "$O/include/config/kernel.release")" = 7.3.9-msm8953-daisy-rc1
test -s "$O/Module.symvers"
test -s "$O/arch/arm64/boot/Image.gz"
mkdir -- "$2"
dst=$(realpath -e "$2")
cp -- "$here"/{Kbuild,board.h,sequence.h,daisy_lamp.c,test.c} "$dst/"
cc -std=c11 -O2 -Wall -Wextra -Werror "$dst/test.c" -o "$dst/check"
"$dst/check"
export ARCH=arm64 LLVM=1 KBUILD_BUILD_USER=daisy KBUILD_BUILD_HOST=builder
export KBUILD_BUILD_TIMESTAMP='Mon Dec 14 12:00:00 UTC 2026' KBUILD_BUILD_VERSION=1
make -s -C "$K" O="$O" M="$dst" \
    "KCFLAGS=-fdebug-prefix-map=$dst=/daisy-lamp/r9 -fdebug-prefix-map=$K=/daisy-kernel/source -fdebug-prefix-map=$O=/daisy-kernel/out" \
    -j"${JOBS:-2}" modules
llvm-strip --strip-debug -o "$dst/release.ko" "$dst/daisy_lamp.ko"
test "$(modinfo -F name "$dst/release.ko")" = daisy_lamp
test "$(modinfo -F vermagic "$dst/release.ko" | cut -d' ' -f1)" = 7.3.9-msm8953-daisy-rc1
sha256sum "$dst/release.ko"
