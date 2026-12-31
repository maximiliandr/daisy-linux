#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build only. Operates on a new host directory, with no device interaction.
set -euo pipefail
export LC_ALL=C GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null
export ARCH=arm64 LLVM=1 KBUILD_BUILD_USER=daisy KBUILD_BUILD_HOST=builder
export KBUILD_BUILD_TIMESTAMP='Mon Dec 14 12:00:00 UTC 2026' KBUILD_BUILD_VERSION=1
prepare=0
if [[ ${1:-} == --prepare-only ]]; then prepare=1; shift; fi
if [[ $# != 3 ]]; then
    echo "Usage: bash build.sh [--prepare-only] DAISY_GIT LINUX_7_3_11_TAR_XZ NEW_DIRECTORY" >&2
    exit 2
fi
recipe=$(cd "$(dirname "$0")" && pwd -P)
repo=$(realpath -e "$1")
archive=$(realpath -e "$2")
base=f4eba61cf06f2d9899e1a0431823daa59aab5cf5
verify() {
    printf '%s  %s\n' "$1" "$2" | sha256sum --check --quiet -
}
(cd "$recipe" && sha256sum --check --quiet SHA256SUMS)
verify 8113b22d40f3b971283e134e5c666b3ad7f3874d9c1e9bbc0356ca3ff6cfc65e "$archive"
# The omitted Kconfig entry is a public module selection for an ASN.1 parser.
opt=$(git -C "$repo" show "$base:kernel/daisy_defconfig" | grep -Fx 'CONFIG_PKCS8_PRIVATE_KEY_PARSER=m')
test "$opt" = 'CONFIG_PKCS8_PRIVATE_KEY_PARSER=m'
mkdir -- "$3"
work=$(realpath -e "$3")
cd "$work"
mkdir src out
tar -xJf "$archive" --strip-components=1 -C src
(
    cd src
    psci=drivers/cpuidle/cpuidle-psci-domain.c
    verify d0b2d714548a9b9154a44e21b34f1f3ab9be27f470e6ded8ba73486082216bff "$psci"
    while IFS= read -r patch; do
        opts=()
        if [[ $patch == device-stable.patch ]]; then opts+=(--exclude="$psci"); fi
        git apply --no-index --whitespace=nowarn "${opts[@]}" "$recipe/$patch"
    done < "$recipe/series"
)
cp -R "$recipe/board" .
git apply --no-index "$recipe/board-inputs.patch"
(cd board && git apply --no-index "$recipe/board.patch")
verify 89e51f53c742226812bbc1f0406b1498e4b291895b40fe442d27ba259973109d board/daisy-combined.dts
for variant in standard combined; do
    flags=()
    if [[ $variant == combined ]]; then flags+=(-DDAISY_REPRODUCE_LAB_OPPS); fi
    cc -E -nostdinc -undef -D__DTS__ -I "$work/src/scripts/dtc/include-prefixes" \
       -I "$work/src/arch/arm64/boot/dts/qcom" -x assembler-with-cpp "${flags[@]}" \
       board/daisy-combined.dts -o "$variant.dts.i"
    dtc -q -I dts -O dtb -o "$variant.dtb" "$variant.dts.i"
done
sed "s/^# Daisy public PKCS8 parser option goes here$/$opt/" "$recipe/config-7.3.11.in" > out/.config
config=17a1355d643330085994334cb41e6ce019345a8d0370f5b21476f74b3ee0d38c
verify "$config" out/.config
make -s -C src O="$work/out" olddefconfig
verify "$config" out/.config
test "$(make -s -C src O="$work/out" kernelrelease)" = 7.3.11-msm8953-daisy-rc1
sha256sum standard.dtb combined.dtb out/.config
if ((prepare)); then exit 0; fi
make -j"${JOBS:-6}" -C src O="$work/out" Image.gz modules
verify "$config" out/.config
gzip -t out/arch/arm64/boot/Image.gz
test "$(wc -l < out/modules.order)" -eq 925
sha256sum out/arch/arm64/boot/Image.gz out/Module.symvers out/System.map
