#!/bin/sh
set -eu
if [ -f /var/lib/daisy-first-login/pending ]; then
    config=/usr/share/phosh/phoc.ini
    for path in /etc/phrog/phoc.ini /usr/share/phrog/phoc.ini /etc/phosh/phoc.ini; do
        if [ -f "$path" ]; then config=$path; break; fi
    done
    # A fullscreen GTK window is the only client. Do not wait for a shell.
    set -- /usr/bin/phoc --no-xwayland -C "$config" -E '/usr/bin/python3 -I -B /usr/libexec/daisy-first-login/screen.py'
    if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then set -- /usr/bin/dbus-run-session -- "$@"; fi
    "$@"
    # greetd starts the greeter again if the compositor or screen closed early.
    if [ -f /var/lib/daisy-first-login/pending ]; then exit 1; fi
fi
exec /usr/libexec/phrog-greetd-session
