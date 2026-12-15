#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
set -euo pipefail
archive=$(realpath -e "${1:?lk2nd 22.0 source archive}")
mkdir -- "${2:?new build directory}"
work=$(realpath -e "$2")
expected=404409f89aa4555125a428e291531d2bc2bb0b951865bcb94568280d25272f6d
[[ $(sha256sum < "$archive" | cut -d' ' -f1) == "$expected" ]]
mkdir "$work/src"
tar -xf "$archive" --strip-components=1 -C "$work/src"
cd "$work/src"
python3 - <<'PY'
from pathlib import Path
import re
path = Path('lk2nd/boot/extlinux.c')
source, changed = re.subn(r'(?m)^(#define MAX_KERNEL_SIZE\s+\()32( \* 1024 \* 1024\))$',
                          r'\g<1>36\2', path.read_text())
if changed != 1:
    raise SystemExit('Unexpected lk2nd extlinux memory layout')
path.write_text(source)
PY
make -j"${JOBS:-4}" TOOLCHAIN_PREFIX=arm-none-eabi- \
    LK2ND_VERSION=22.0-r0-postmarketos-daisy-36m-ram \
    BOOTLOADER_OUT="$work/build" QCDTBS= lk2nd-msm8953
install -m644 "$work/build/build-lk2nd-msm8953/lk2nd.img" "$work/lk2nd-daisy-36m.img"
sha256sum "$work/lk2nd-daisy-36m.img"
