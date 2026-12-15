#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
set -eu
test "$#" = 2 || { echo 'Usage: prepare.sh UPSTREAM_TAR_XZ NEW_DIRECTORY' >&2; exit 2; }
archive=$(realpath -e "$1")
test "$(sha256sum < "$archive" | cut -d' ' -f1)" = 0af811e8b70e8e27d711d0b50d4e628c4092332a1a7e25927ab1b1726b0b515f
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mkdir -- "$2"
src=$(realpath -e "$2")
tar -xJf "$archive" --strip-components=1 -C "$src"
patch --batch --fuzz=0 -d "$src" -p1 < "$here/0001-add-daisy-driver.patch"
driver="$src/libfprint/drivers/daisy-live"
mkdir "$driver"
cp "$here/backend.c" "$driver/daisy-goodix-live.c"
cp "$here/../driver/daisy_goodix_abi.h" "$driver/"
for file in COPYING binary.hpp daisy-template.cpp daisy-template.h img-info.hpp sigfm.cpp sigfm.h; do
    cp "$here/../native/$file" "$driver/"
done
