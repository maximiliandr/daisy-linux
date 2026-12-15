#!/usr/bin/python3 -I
"""Local touchscreen greeter for the unclaimed Daisy account."""
import gettext
_tr = gettext.translation("daisy", localedir="/usr/share/locale", fallback=True).gettext

import socket

import gi
gi.require_version("Adw", "1")
gi.require_version("Gtk", "4.0")
from gi.repository import Adw, Gio, GLib, Gtk


def ask(command):
    with socket.socket(socket.AF_UNIX) as conn:
        conn.settimeout(35)
        conn.connect("/run/daisy-first-login.sock")
        conn.sendall(command + b"\n")
        with conn.makefile("rb") as stream:
            return stream.readline(16).strip()


class FirstLogin(Adw.Application):
    def __init__(self):
        super().__init__(application_id="org.daisytools.FirstLogin",
                         flags=Gio.ApplicationFlags.NON_UNIQUE)
        self.first = None
        self.digits = ""

    def do_activate(self):
        Adw.StyleManager.get_default().set_color_scheme(Adw.ColorScheme.FORCE_DARK)
        self.window = Gtk.ApplicationWindow(application=self, title="PIN Daisy")
        self.window.set_decorated(False)
        self.window.fullscreen()
        scroll = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER)
        self.window.set_child(scroll)
        clamp = Adw.Clamp(maximum_size=360)
        scroll.set_child(clamp)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8,
                      valign=Gtk.Align.CENTER, margin_start=16, margin_end=16,
                      margin_top=12, margin_bottom=12)
        clamp.set_child(box)
        self.title = Gtk.Label(label=_tr('Create your PIN'))
        self.title.add_css_class("title-1")
        box.append(self.title)
        self.message = Gtk.Label(label=_tr('Use 6 to 12 digits to sign in to Daisy'), wrap=True)
        box.append(self.message)
        self.mask = Gtk.Label(label=" ")
        self.mask.add_css_class("title-2")
        box.append(self.mask)
        pad = Gtk.Grid(column_homogeneous=True, row_homogeneous=True,
                       column_spacing=6, row_spacing=6)
        box.append(pad)
        for i, key in enumerate(("1","2","3","4","5","6","7","8","9","⌫","0","→")):
            button = Gtk.Button(label=key, height_request=46)
            button.connect("clicked", self.keypress, key)
            if key == "→":
                button.add_css_class("suggested-action")
                button.set_tooltip_text(_tr('Continue'))
                self.next = button
            elif key == "⌫":
                button.set_tooltip_text(_tr('Delete the last digit'))
            pad.attach(button, i % 3, i // 3, 1, 1)
        self.reset = Gtk.Button(label=_tr('Start over'))
        self.reset.add_css_class("flat")
        self.reset.connect("clicked", self.restart)
        box.append(self.reset)
        self.refresh()
        self.window.present()
        GLib.idle_add(self.recover)

    def recover(self):
        try:
            if ask(b"STATUS") == b"DONE":
                self.quit()
        except OSError:
            self.message.set_text(_tr('The service is starting. Try again in a few seconds.'))
        return GLib.SOURCE_REMOVE

    def refresh(self):
        self.mask.set_text("●" * len(self.digits) or " ")
        self.next.set_sensitive(len(self.digits) >= 6)
        self.reset.set_visible(self.first is not None)

    def restart(self, *_):
        self.first = None
        self.digits = ""
        self.title.set_text(_tr('Create your PIN'))
        self.message.set_text(_tr('Use 6 to 12 digits to sign in to Daisy'))
        self.refresh()

    def keypress(self, _button, key):
        if key == "⌫":
            self.digits = self.digits[:-1]
        elif key != "→":
            if len(self.digits) < 12:
                self.digits += key
        elif self.first is None:
            self.first, self.digits = self.digits, ""
            self.title.set_text(_tr('Confirm your PIN'))
            self.message.set_text(_tr('Enter the same digits again'))
        elif self.digits != self.first:
            self.digits = ""
            self.message.set_text(_tr('The PINs differ. Confirm your PIN or start over.'))
        else:
            try:
                reply = ask(b"SET " + self.digits.encode("ascii"))
            except OSError:
                reply = b"ERROR"
            if reply == b"DONE":
                self.first, self.digits = None, ""
                self.quit()
                return
            self.restart()
            self.message.set_text(_tr('Could not save your PIN. Enter it again.'))
        self.refresh()


if __name__ == "__main__":
    raise SystemExit(FirstLogin().run(None))
