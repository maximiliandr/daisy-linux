#!/bin/sh
set -eu
test "$#" -eq 1
src=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mkdir -- "$1"
stage=$(realpath "$1")
lib=$stage/usr/libexec/daisy-first-login
units=$stage/usr/lib/systemd/system
install -Dm755 "$src/session.sh" "$lib/session"
install -m644 "$src/screen.py" "$src/broker.py" "$lib/"
install -Dm644 "$src/greetd.toml" "$stage/usr/share/daisy-first-login/greetd.toml"
install -Dm644 "$src/zz-daisy-first-login.conf" "$units/greetd.service.d/zz-daisy-first-login.conf"
install -m644 "$src/daisy-first-login.socket" "$src/daisy-first-login@.service" "$units/"
