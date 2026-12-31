#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build from the reviewed sources without embedding a personal build-directory name.
set -euo pipefail
export LC_ALL=C
test "$#" = 4 || { echo "Usage: bash build-camera.sh CAMERA_SOURCES MUSL_ROOT LIBCAMERA_SDK NEW_OUTPUT_DIRECTORY" >&2; exit 2; }
src=$(realpath -e "$1")
root=$(realpath -e "$2")
sdk=$(realpath -e "$3")
mkdir -- "$4"
out=$(realpath -e "$4")
cd "$out"
printf '%s  %s\n' fb6ac5d651fb064174f7ded0ed621deb2a8fdd4d93c33d253572817490687bad "$sdk/lib/libcamera.so.0.8.0" | sha256sum --quiet -c -
triple=aarch64-alpine-linux-musl
ver=15.2.0
gcc="$root/usr/lib/gcc/$triple/$ver"
cxx="$root/usr/include/c++/$ver"
clang++ --target="$triple" --sysroot="$root" --gcc-install-dir="$gcc" -fuse-ld=lld -std=c++20 -O3 \
    -mcpu=cortex-a53 -Werror=return-type -Wall -Wextra -pthread \
    "-ffile-prefix-map=$src=/src/camera" "-ffile-prefix-map=$sdk=/opt/daisy-libcamera-v0.8.0" \
    "-ffile-prefix-map=$root=/build/sysroot" "-ffile-prefix-map=$out=/build/output" \
    -nostdinc++ -isystem "$cxx" -isystem "$cxx/$triple" -isystem "$cxx/backward" \
    -isystem "$sdk/include/libcamera" -isystem "$root/usr/include/dbus-1.0" \
    -isystem "$root/usr/lib/dbus-1.0/include" -L"$sdk/lib" -L"$root/usr/lib" \
    -Wl,--build-id=sha1 -Wl,-z,relro,-z,now -fPIE -pie \
    "$src/daisy_camera.cpp" -ldbus-1 -lcamera -lcamera-base -lSDL2 -lSDL2_ttf -ljpeg -lintl -o unstripped
llvm-strip --strip-unneeded -o daisy-camera unstripped
llvm-readelf -d daisy-camera | awk '/NEEDED/{print $NF}' | sort >libs
python3 -I -B - <<'PY'
from pathlib import Path
b=Path('daisy-camera').read_bytes()
assert b[:4]==b'\x7fELF' and b[18:20]==b'\xb7\x00'
clean=b.replace(b'/home/user/.config/daisy-camera/settings',b'').replace(b'/home/user/DCIM/Daisy',b'').replace(b'HOME=/home/user\x00',b'')
assert not any(x in clean for x in [b'/home/',b'/mnt/',b'\\Users\\',b'DAISY_LAB',b'PRIVATE KEY'])
PY
sha256sum daisy-camera
