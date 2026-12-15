"""Integration check. Run as root only inside a disposable ARM64 rootfs overlay."""
import concurrent.futures
import ctypes
import os
from pathlib import Path
import pwd
import secrets
import socket
import subprocess
import sys
import threading


ROOT = Path("/var/lib/daisy-first-login")
ENDPOINT = "/run/daisy-first-login.sock"
GREETER = pwd.getpwnam("greetd")
BROKER = "/usr/libexec/daisy-first-login/broker.py"


def stored():
    return next(row.split(b":", 2)[1] for row in Path("/etc/shadow").read_bytes().splitlines()
                if row.startswith(b"user:"))


def submit(data, uid=GREETER.pw_uid):
    result = subprocess.run([sys.executable, "-I", "-B", __file__, "--client"],
                            input=data + b"\n", stdout=subprocess.PIPE,
                            user=uid, group=GREETER.pw_gid, extra_groups=[], timeout=40)
    if result.returncode not in (0, 3):
        raise RuntimeError("Test client failed")
    return result.stdout.strip()


def client():
    with socket.socket(socket.AF_UNIX) as conn:
        conn.settimeout(35)
        try:
            conn.connect(ENDPOINT)
        except PermissionError:
            raise SystemExit(3)
        conn.sendall(sys.stdin.buffer.readline(32))
        sys.stdout.buffer.write(conn.recv(64))


def serve(listener):
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for _ in range(16):
            try:
                conn, _ = listener.accept()
            except TimeoutError:
                return
            pool.submit(handle, conn)


def handle(conn):
    with conn:
        subprocess.run([sys.executable, "-I", "-B", BROKER], stdin=conn,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=45)


def main():
    assert Path("/run/daisy-test-overlay").is_file()
    assert stored() == b"!daisy-first-pin-pending"
    assert (ROOT / "pending").exists()
    pin = f"{secrets.randbelow(10**8):08d}".encode()
    with socket.socket(socket.AF_UNIX) as listener:
        listener.bind(ENDPOINT)
        os.chown(ENDPOINT, GREETER.pw_uid, GREETER.pw_gid)
        os.chmod(ENDPOINT, 0o600)
        listener.listen()
        listener.settimeout(6)
        thread = threading.Thread(target=serve, args=(listener,), daemon=True)
        thread.start()
        assert submit(b"STATUS") == b"PENDING"
        assert submit(b"SET 1") == b"INVALID"
        assert submit(b"SET 1234567890123") == b"INVALID"
        assert submit(b"STATUS", pwd.getpwnam("user").pw_uid) == b""
        assert (ROOT / "pending").exists()
        # A fresh broker after a cancelled entry still sees a locked account.
        assert submit(b"STATUS") == b"PENDING"
        assert submit(b"SET " + pin) == b"DONE"
        first_hash = stored()
        libc = ctypes.CDLL(None)
        libc.crypt.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        libc.crypt.restype = ctypes.c_char_p
        assert libc.crypt(pin, first_hash) == first_hash
        assert not (ROOT / "pending").exists()
        assert submit(b"SET 456789") == b"DONE" and stored() == first_hash
        # Power loss after the shadow write and before removing the pending flag.
        (ROOT / "pending").touch()
        assert submit(b"STATUS") == b"DONE" and stored() == first_hash
        assert not (ROOT / "pending").exists()
        thread.join(8)
    print("PASS local peer, PIN bounds, cancelled setup, password hash, repeated setup, interrupted commit")


if __name__ == "__main__":
    if sys.argv[1:] == ["--client"]:
        client()
    else:
        main()
