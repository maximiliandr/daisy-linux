# One contact from the Daisy Goodix reader

This is a **service component** for the GF3258DN2 configuration of the Xiaomi
Mi A2 Lite. It acquires one image for the [SIGFM worker](../sigfm/README.md).
Only a trusted service may start it. The caller must enforce authorisation,
local active session and display policy, check these conditions throughout,
cancel on any change and discard late or incomplete results. The component
does not identify the user or unlock a session. It provides no wake trigger.

## Requirements

* Linux on the tested Daisy board profile, including the
  [pinctrl change](../../kernel/board/daisy-combined.dts) releasing GPIO16–19,
  QUP5 available to the driver and no other SPI clients. The device tree
  alone is insufficient.
* The `daisy_goodix_live` module must already be loaded. This source accepts
  the reference build `e7a35ed34b58020e390dd463689473d2053fbfba` and the
  local rebuild `141b9dac6ff6d8e01a3dfecd75bd1ed069704128`. Their `.text`,
  `.init.text` and `.exit.text` sections matched. This check does not
  establish runtime equivalence. Review any new build in both this helper
  and the [camera guard](../../system/files/opt/daisy-photo-app-v1/session.py). The module,
  its register configuration and firmware are outside this directory.
  The kernel exposes
  `/dev/daisy-goodix` as a root-owned 0600 misc character device. Its exclusive
  file lifetime owns the hardware, including cancellation on close. It must
  implement DGF1 v1, capture `0x4701`, cancel `0x4702`, poll and a 10616-byte
  little-endian packet with stop and CRC confirmation. A stock Android
  fingerprint device is incompatible.
* Python 3.10+ with ctypes, a C++17 compiler and OpenCV 4 with SIFT, core,
  features2d, imgproc and their dependencies including flann on this board.
  The runtime also uses procfs, sysfs and systemd.
  Camera activity must resolve to `inactive` and the camera and sensor
  services must share the same `/run/daisy-rear-id-ram-boot.lock`.

## Build and check

From `fingerprint/sensor` run the following as a normal user.

~~~sh
make check
~~~

The test uses synthetic texture, generated wire packets and simulated
system calls. It exercises the native stability routine locally. It
does not validate the sensor, session policy or timings on a handset.
The caller can override `OPENCV_CFLAGS` or `OPENCV_LIBS` when building.

For packaging install `capture.py` and `stability.so` together under
`/usr/local/lib/daisy-fingerprints/sensor`, root-owned with no write access
for others. Let the [system unit](../../system/files/usr/lib/systemd/system/daisy-goodix.service)
create the root-owned runtime directory with mode 0711. The client must
be able to reach the socket by its exact path. Only an isolated reader
without a client can use the fallback directory mode 0700.

The only runtime files created by the reader are lock files. Keep the same inodes while
any participating service is active. The helper acquires `sensor.lock`
inside that directory, then the shared camera lock, both nonblocking.
Each release cancels pending acquisition, closes the device and checks
that the temporary SPI controller and clients are gone before unlocking.

## Private process interface

Start `/usr/bin/python3 -I -B /usr/local/lib/daisy-fingerprints/sensor/capture.py`
with no argument for ordinary captures or with `--lock` for a single
screen-lock attempt. Use a minimal trusted environment, a private process,
null stdin and separate anonymous pipes for stdout and stderr.
Consume both concurrently. Never direct image data into logs or files.

* Standard error reports `free`, `place`, `hold` and `lift` on separate lines.
  Keep the reader clear until `place`. The helper waits 0.7 seconds after
  `free`, discards one warm-up frame and takes the median of three empty
  frames for this invocation. In manual mode a noisy background batch can
  be replaced twice before the prompt. A stationary obstruction cannot reliably be
  distinguished from a clear reader by temporal stability alone.
* Manual mode waits for two consecutive contact scans before `hold`.
  An isolated approach spike resets the descriptor history. The first
  scan counts towards stability. Two consecutive adjacent pairs must score at least eight at
  zero degrees and at least 140 ms must have passed. These checks measure
  consistency within a contact. The coverage and directional checks apply
  to the last frame. After `lift` two successive scans must confirm release
  through low contrast or a drop in mean absolute signal from the preceding
  four scans. This lets a residual outline fade after the lift. The time
  budget alone never counts as release. For ordinary registration, a stable but partial or blurred contact
  also gets the lift cue. Only after confirmed release can the initial search
  retry a quality failure. With `--lock` there is one background batch,
  `hold` starts with the first contact scan, and the helper proceeds
  directly to shutdown after `lift`. The parent must allow just
  one request per power-button wake. Both modes require a clear sensor
  for calibration before `place`.
* Only accept exit status zero **and** exactly 4836 bytes from stdout at
  EOF. The image is 78 × 62, row-major unsigned 8-bit, without a header.
  Failures may report `busy`, `timeout`, `unstable`, `sensor`, `partial` or
  `blur`. Discard all output on error. Use SIGTERM for cancellation and
  reap the child. The capture budget is 15 seconds, with a 3.2-second
  poll budget per packet. Allow 18 seconds in the parent and handle hung
  kernel calls separately. Synchronous hardware operations can delay close.

No background or image is written to storage. Core dumps are disabled.
Python and OpenCV can retain temporary copies in process memory until
exit, so this is not a secure erasure guarantee.

## Origin and scope

This 2026-12-13 adaptation uses the Daisy live backend and QUICK stream
contact logic under [LGPL-2.1-or-later](../../LICENSES/LGPL-2.1.txt).
The public [matcher](../sigfm/README.md) supplies the descriptor and
geometric comparison implementation and its original credits. The module
interface follows the Daisy Linux syscall ABI. The wire layout was
characterised during earlier analysis of the factory trusted application.
This implementation unpacks groups of four 12-bit samples, retains 64 of
88 rows per column, subtracts a fresh empty-reader background, trims one
pixel per edge and maps the 2nd to 98th percentiles to display range.
No vendor executable, disassembly, firmware or register tables are included.
The fresh calibration and use of the public matcher for the stability
check differ from the original deployment and need live qualification.
