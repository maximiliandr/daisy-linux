#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# In an isolated arm64 Alpine build environment. No package installation,
# target-device access or network downloads. Use a fresh working directory.
set -eu
LC_ALL=C
export LC_ALL
unset CDPATH
here=$(CDPATH='' cd -- "$(dirname "$0")" && pwd -P)
if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo 'usage: sh phosh-rebuild.sh prepare|compile|strip ABSOLUTE_WORK_DIRECTORY [jobs]' >&2
    exit 2
fi
mode=$1
work=$2
jobs=2
if [ "$#" -eq 3 ]; then jobs=$3; fi
case "$work" in /*) ;; *) exit 2;; esac
case "$jobs" in 1|2|3|4) ;; *) exit 2;; esac
test -d "$work" && test "$(CDPATH='' cd -- "$work" && pwd -P)" = "$work"
if [ "$mode" = prepare ]; then
    cd "$here"
    sha256sum -c SHA256SUMS
    test ! -e "$work/phosh"
    mkdir "$work/phosh"
    tar -xJf phosh-0.55.0.tar.xz -C "$work/phosh" --strip-components=1
    cd "$work/phosh"
    for change in use-after-free-fix extend-timeout-with-pid; do
        patch -p1 --batch --fuzz=0 < "$here/$change.patch"
    done
    # The upstream packaging patch has one outdated context line.
    # Check the entire file before and after allowing that one line.
    cfg=data/00_mobi.Phosh.gschema.override
    echo "b821abbe315a2e58ca14131ca0cee9725bf5afbe5f00063d1953741ee940711c  $cfg" | sha256sum -c -
    patch -p1 --batch --no-backup-if-mismatch --fuzz=1 < "$here/firefox-esr.patch"
    echo "85235c9b85c3b21750160a9104be7a61c3ea9b5b495c27bd4b94afe712f1e02a  $cfg" | sha256sum -c -
    patch -p1 --batch --fuzz=0 < "$here/wake-led.patch"
    # Mirrors the distro release-candidate normalization on the stable tag.
    sed -i 's/\.rc/_rc/' meson.build
    printf 'Prepared Phosh 0.55.0 with the Daisy LED update.\n'
elif [ "$mode" = compile ]; then
    test "$(uname -m)" = aarch64
    test -d "$work/phosh" && test ! -e "$work/build"
    cd "$work"
    export CFLAGS="-O2 -g0 -fstack-protector-strong -fno-plt -fPIE -Wformat -Werror=format-security -ffile-prefix-map=$work/phosh=."
    export CXXFLAGS="$CFLAGS"
    export LDFLAGS='-Wl,-z,relro,-z,now -Wl,--as-needed'
    meson setup build phosh --prefix=/usr --libdir=lib --buildtype=release \
        --wrap-mode=nodownload -Db_lto=false -Dphoc_tests=disabled -Dman=false \
        -Dbindings-lib=true -Db_pie=true
    ninja -C build -j "$jobs" src/phosh
elif [ "$mode" = strip ]; then
    test -f "$work/build/src/phosh" && test ! -e "$work/phosh-daisy"
    llvm-strip --strip-all -o "$work/phosh-daisy" "$work/build/src/phosh"
    sha256sum "$work/phosh-daisy"
else
    exit 2
fi
