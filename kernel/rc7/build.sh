#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

mode=build
if [[ ${1:-} == --prepare-only ]]; then mode=prepare; shift; fi
if (( $# != 4 )); then
    echo "Usage: bash build.sh [--prepare-only] KERNEL_GIT LINUX_7_3_9_TAR_XZ DAISY_KERNEL_SOURCES NEW_BUILD_DIR" >&2
    exit 2
fi

recipe=$(cd "$(dirname "$0")" && pwd)
graph=$(realpath -e "$1")
archive=$(realpath -e "$2")
daisy=$(realpath -e "$3")
mkdir -- "$4"
work=$(realpath -e "$4")
cd "$work"

base=c03c1a14507dfaf8b856c2608f9ac216021fc222
stable=d88db0afbbce4f1e9d73fcd16ec4ed872b6a5bc5
device=9e921a3c1eeba9c9826824c8aad6b288227c2682
merged=$(git -C "$graph" merge-tree --merge-base="$base" --write-tree "$stable" "$device")
test "$merged" = 27711c1cd0750559959a0ba1545a17f9f7cb78e3
test "$(sha256sum < "$archive" | cut -d' ' -f1)" = 0b4e36affa68dcfe85fee4575e1760060fbf5d47b1794d63f9509c1a5dcc34ae

mkdir src out board
tar -xJf "$archive" --strip-components=1 -C src
git -C "$graph" -c diff.renames=false diff --binary --full-index "$stable" "$merged" > msm8953.patch
(
    cd src
    git apply --no-index --whitespace=nowarn "$work/msm8953.patch"
    for p in base/0001-scm.patch base/0002-smbchg.patch patches/0001-csiphy.patch \
             patches/0003-camss.patch patches/0004-pmi8950-torch.patch \
             usb/0001-keep-ncm-requests.patch clocks/0001-daisy-gpu-default.patch; do
        git apply --no-index "$recipe/$p"
    done
)

cp "$daisy/board/daisy-combined.dts" "$daisy/board/lab-opps.dtsi" board/
(cd board && git apply --no-index "$recipe/board.patch")
for variant in standard combined; do
    options=()
    if [[ $variant == combined ]]; then options+=(-DDAISY_REPRODUCE_LAB_OPPS); fi
    cc -E -nostdinc -undef -D__DTS__ -I "$work/src/scripts/dtc/include-prefixes" \
       -I "$work/src/arch/arm64/boot/dts/qcom" -x assembler-with-cpp "${options[@]}" \
       board/daisy-combined.dts -o "$variant.dts.i"
    dtc -q -I dts -O dtb -o "$variant.dtb" "$variant.dts.i"
done

export ARCH=arm64 LLVM=1 KBUILD_BUILD_USER=daisy KBUILD_BUILD_HOST=builder
export KBUILD_BUILD_TIMESTAMP='Mon Dec 14 12:00:00 UTC 2026' KBUILD_BUILD_VERSION=1
cp "$daisy/daisy_defconfig" out/.config
src/scripts/config --file out/.config --set-str LOCALVERSION '-msm8953-daisy-rc1' --disable LOCALVERSION_AUTO
make -s -C src O="$work/out" olddefconfig
if [[ $mode == prepare ]]; then exit 0; fi
make -j"${JOBS:-6}" -C src O="$work/out" Image.gz modules
sha256sum out/arch/arm64/boot/Image.gz out/Module.symvers out/.config standard.dtb combined.dtb
