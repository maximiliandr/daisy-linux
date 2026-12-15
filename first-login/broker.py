#!/usr/bin/python3 -I
"""Handle one local greeter request on a systemd-accepted Unix socket."""
import fcntl
import os
from pathlib import Path
import pwd
import re
import socket
import struct
import subprocess


STATE = Path("/var/lib/daisy-first-login")
SHADOW = Path("/etc/shadow")
UNCLAIMED = b"!daisy-first-pin-pending"


def account_field():
    if pwd.getpwnam("user").pw_uid != 10000:
        raise RuntimeError("Unexpected local account")
    with SHADOW.open("rb") as shadow:
        for line in shadow:
            name, field, *_ = line.split(b":", 2)
            if name == b"user":
                return field
    raise RuntimeError("Missing local account")


def finish(directory):
    with SHADOW.open("rb") as shadow:
        os.fsync(shadow.fileno())
    etc = os.open("/etc", os.O_DIRECTORY)
    try:
        os.fsync(etc)
    finally:
        os.close(etc)
    (STATE / "pending").unlink(missing_ok=True)
    os.fsync(directory)


def request(command):
    directory = os.open(STATE, os.O_DIRECTORY)
    try:
        fcntl.flock(directory, fcntl.LOCK_EX)
        if not (STATE / "pending").is_file():
            return b"DONE"
        field = account_field()
        if field.startswith(b"$"):
            # Password committed before a power loss or a normal restart.
            finish(directory)
            return b"DONE"
        if field != UNCLAIMED:
            return b"ERROR"
        if command == b"STATUS\n":
            return b"PENDING"
        match = re.fullmatch(rb"SET ([0-9]{6,12})\n", command)
        if not match:
            return b"INVALID"
        result = subprocess.run(
            ["/usr/sbin/chpasswd"], input=b"user:" + match[1] + b"\n",
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30,
        )
        if result.returncode or not account_field().startswith(b"$"):
            return b"ERROR"
        finish(directory)
        return b"DONE"
    finally:
        os.close(directory)


def main():
    with socket.socket(fileno=0) as conn:
        cred = conn.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i"))
        if struct.unpack("3i", cred)[1] != pwd.getpwnam("greetd").pw_uid:
            return
        conn.settimeout(8)
        with conn.makefile("rb") as stream:
            command = stream.readline(32)
        conn.sendall(request(command) + b"\n")


if __name__ == "__main__":
    main()
