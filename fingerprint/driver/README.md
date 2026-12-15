# Daisy Goodix capture module

This experimental ARM64 module implements single-frame acquisition on the
GF3258DN2 fitted to one Xiaomi Mi A2 Lite. It provides a root-only
`/dev/daisy-goodix` endpoint with exclusive ownership. A port needs a matching
board, kernel, sensor family, calibration format and trusted client. Other
Mi A2 Lite variants may use different readers.

The module does not enrol or compare fingerprints. It releases the controller
before suspend and invalidates the open session. Finger-triggered wake on the
development phone uses a **separate** contact detector. No wake profile,
authentication service, account configuration, private calibration or captured
image is included here.

## Required inputs

* Linux, Python 3, GNU Make and an ARM64 LLVM kernel toolchain.
* A matching prepared kernel source and build directory, including generated
  headers, configuration and `Module.symvers`. The reference kernel was
  `7.0.9-msm8953`. Its board tree leaves GPIOs 16–19 available, keeps both
  QUP5 functions disabled without children and provides the expected default
  and sleep pinctrl states. The module checks this layout before taking
  temporary ownership of SPI5. It requires the kernel's SPI QUP driver.
* An **already extracted local** `goodixfp.b03` file from a copy of the
  matching firmware that you are entitled to use. The reference build is
  Xiaomi Daisy Oreo `V9.6.11.0.ODLMIFF`. A different version, a complete
  partition image, an OTP dump or a raw fingerprint is not a suitable input.
  Without this exact segment the build stops. No network request is made.

## Build without installing

Start in this source directory. Use absolute environment variables for
`KERNEL_SRC`, `KERNEL_OUT` and `GOODIX_B03`. Keep the working directory
outside version control.

```sh
set -eu
umask 077
work=$(mktemp -d)
cp Makefile controller_lease.h daisy_goodix_abi.h daisy_goodix_live.c \
   live_protocol.h profile.py "$work/"
cd "$work"
python3 -I -B profile.py "$GOODIX_B03"
make -C "$KERNEL_SRC" O="$KERNEL_OUT" ARCH=arm64 LLVM=1 M="$work" -j2 modules
modinfo -F vermagic ./daisy_goodix_live.ko
llvm-readelf -n ./daisy_goodix_live.ko
```

The generator verifies the entire 705,676-byte input and then the 268-byte
IMAGE profile using independent SHA-256 checks in [profile.py](profile.py).
It creates `dn2_image_defaults.h` only in the working directory and refuses
to overwrite it. At acquisition time the driver validates sensor OTP and
adjusts one field in a memory copy. It never writes OTP or uploads firmware.

**Keep the segment, generated header, object files and built module private.**
The module contains the original profile bytes. The source licence does not
grant rights to redistribute the firmware or tables. The local generator
provides no alternate profile or fallback data.

## Interface and limits

[daisy_goodix_abi.h](daisy_goodix_abi.h) defines capture, cancellation and
the fixed 10,616-byte little-endian packet. The 10,564-byte wire payload is
packed sensor data with a CRC. It is not a grayscale image. A trusted reader
must check magic, version, request sequence, status, family, length, completion
flags and reserved bytes before decoding. Packet contents are sensitive.
Do not grant untrusted applications access to the device.

The capture loop limits polling and checks its deadline between transfers.
Cancellation cannot interrupt a blocked synchronous SPI transfer. This
preview includes no module loader or replacement for the phone's session
checks and camera coordination.

## Origin and verification

The Daisy project implemented the QUP5 controller lifetime, kernel interface
and capture logic. The protocol was reconstructed by studying the Goodix
trusted application in the [Daisy Oreo firmware release](https://github.com/ROM-Dump/xiaomi_daisy_sprout_dump/blob/189bf3077fd6df00f226c1eef757e9156b824d04/README.md)
and testing on the development handset. That reference identifies the
firmware version. It is not a licence for the vendor material. The numerical
references in `live_protocol.h` identify observations from that study.

The source is based on the Daisy live driver built on 2026-12-11. The
2026-12-13 source preparation moved the IMAGE profile to a local build step,
updated comments and removed a duplicate include. The AArch64 external-module
build under WSL used Clang 22.1.3 and kernel build ID
`12b281dae69f49dea70a0f1ce4c50a27789a0142`. All 64 imports resolved. The
rebuilt module's `.text`, `.init.text` and `.exit.text` sections matched
the development module with build ID `e7a35ed34b58020e390dd463689473d2053fbfba`.
The complete binary and build ID differed. The phone's existing services
check the exact build ID. The rebuilt module was not installed or tested
on the phone.

The kernel driver and the local generator are GPL-2.0-only. The shared
interface header retains `GPL-2.0 WITH Linux-syscall-note`, as described in
the [Linux licensing rules](https://docs.kernel.org/process/license-rules.html).
