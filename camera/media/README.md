# Camera media helpers

The camera launches `media.py` for opening a saved picture or video and for a fallback MP4 recovery operation. The camera can compile without these files. Their runtime paths reflect the test phone's postmarketOS layout. The scripts do not install themselves.

| Source in the release tree | Expected location on the test phone |
| --- | --- |
| [media.py](../../system/files/opt/daisy-photo-app-v1/media.py) | `/opt/daisy-photo-app-v1/media.py` |
| [video.py](../../system/files/usr/lib/daisy-video/video.py) | `/usr/lib/daisy-video/video.py` |
| [controls.lua](../../system/files/usr/lib/daisy-video/controls.lua) | Next to `video.py` |

The camera uses the unprivileged user account with UID 10000 and the album `/home/user/DCIM/Daisy`. This is a fixed system layout. A different account requires coordinated changes in both the camera and its helpers. Do not run these helpers as root.

## Dependencies

* Linux, Python 3 and a graphical session on Wayland.
* JPEG viewing uses the session D-Bus service of GNOME Loupe if it is the default JPEG application. The built-in fallback uses PyGObject, GTK 4 with `Gtk.ContentFit`, GdkPixbuf and GLib. Loupe integration also uses Gio and GioUnix.
* Opening an MP4 launches mpv with Lua support, Wayland and OpenGL ES. The player decodes video in software and renders with the GPU. Its touch controls use the mpv Lua modules `mp` and `mp.assdraw`. The DejaVu Sans font supplies the labels. Launching the player without a file opens an optional library screen using PyGObject, GTK 3 and Pango.
* The fallback recovery path requires FFmpeg and ffprobe at their usual paths under `/usr/bin`, procfs and a filesystem supporting hard links.

The camera passes only a finalized filename to the viewer. For recovery it supplies `--salvage` and the target MP4 basename. The helper looks for the corresponding hidden partial file, checks the stream and tries to remux a playable prefix. It refuses to overwrite a final recording and leaves the partial source in place. A recovered clip can still be shorter than the original.

Use only your own trusted camera recordings. Desktop entries and installation recipes are under the system directory.
