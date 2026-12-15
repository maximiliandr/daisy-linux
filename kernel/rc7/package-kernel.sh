#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

if (( $# != 4 )); then
    echo "Usage: bash package-kernel.sh APK_V3 PACKAGE_ROOT SIGNING_KEY OUTPUT_APK" >&2
    exit 2
fi

apk=$(realpath -e "$1")
stage=$(realpath -e "$2")
key=$(realpath -e "$3")
dest=$(realpath -m "$4")
test ! -e "$dest"
test "$(<"$stage/usr/share/kernel/postmarketos-qcom-msm8953/kernel.release")" = 7.3.9-msm8953-daisy-rc1
case "$key/" in "$stage/"*) echo "Signing key inside package root" >&2; exit 1 ;; esac

"$apk" mkpkg --sign-key "$key" --files "$stage" --output "$dest" \
    --info name:linux-postmarketos-qcom-msm8953 --info version:7.3.9_rc1-r0 \
    --info arch:aarch64 --info license:GPL-2.0-only \
    --info 'description:Linux kernel and board descriptions for the Xiaomi Mi A2 Lite Daisy release candidate' \
    --info url:https://github.com/msm8953-mainline/linux
