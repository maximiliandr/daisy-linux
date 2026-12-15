"""Exercise the installed GTK screen inside a disposable headless Phoc session."""
from pathlib import Path
import os
import runpy
import secrets

from gi.repository import GLib


assert Path("/run/daisy-test-overlay").is_file()
ui = runpy.run_path("/usr/libexec/daisy-first-login/screen.py", run_name="daisy_first_login_ui")
app = ui["FirstLogin"]()
passed = []


def exercise():
    if not getattr(app, "window", None) or not app.window.get_mapped():
        return GLib.SOURCE_CONTINUE
    expected_ru = os.environ.get("LANGUAGE") == "ru"
    assert app.title.get_text() == ("Создайте PIN" if expected_ru else "Create your PIN")
    pad = app.next.get_parent()

    def tap(key):
        order = "123456789⌫0→"
        i = order.index(key)
        pad.get_child_at(i % 3, i // 3).emit("clicked")

    pin = f"{secrets.randbelow(10**8):08d}"
    assert app.next.get_sensitive() is False
    tap("1")
    tap("⌫")
    assert app.mask.get_text().strip() == ""
    for digit in pin:
        tap(digit)
    assert app.mask.get_text() == "●" * len(pin)
    tap("→")
    for digit in pin[::-1] + "1":
        tap(digit)
    tap("→")
    assert ("различаются" if expected_ru else "PINs differ") in app.message.get_text()
    app.reset.emit("clicked")
    assert app.first is None and not app.digits
    for _ in range(2):
        for digit in pin:
            tap(digit)
        tap("→")
    assert not Path("/var/lib/daisy-first-login/pending").exists()
    passed.append(True)
    return GLib.SOURCE_REMOVE


GLib.timeout_add(200, exercise)
GLib.timeout_add_seconds(25, app.quit)
app.run(None)
assert passed == [True]
print("PASS mapped GTK keypad, backspace, hidden digits, mismatch, restart, confirmation")
