#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
out=$(realpath -e "${1:?configured 7.3.9 RC1 kernel build}")
src=$(realpath -e "$out/source")
here=$(cd "$(dirname "$0")" && pwd)
test "$(cat "$out/include/config/kernel.release")" = 7.3.9-msm8953-daisy-rc1
echo '8506f621ceb2461718cd2f23610b6f6317457dfe848483cf0604cea1894529c1  drivers/input/misc/pmi8998-haptics.c' | (cd "$src"; sha256sum -c -)
mkdir "${2:?new output directory}"
work=$(realpath -e "$2")
cp "$src/drivers/input/misc/pmi8998-haptics.c" "$work/"
patch -d "$work" -p4 <"$here/0001-pmi8998-brake-and-magnitude.patch"
printf 'obj-m := pmi8998-haptics.o\n' >"$work/Kbuild"
make -s -C "$src" O="$out" ARCH=arm64 LLVM=1 M="$work" modules
llvm-strip --strip-debug "$work/pmi8998-haptics.ko"
