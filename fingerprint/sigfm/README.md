# Daisy SIGFM scoring worker

This Linux program compares small grayscale images and writes one score per
reference and query orientation. It exposes the five-angle calculation used by
Daisy on the Xiaomi Mi A2 Lite. It has no device access, enrolment store, login
policy or unlock API. A score counts geometrically consistent feature pairs.
It does not estimate a probability of identity.

## Build and test

Use Linux with a C++17 compiler, POSIX threads, GNU Make, Bash and OpenCV 4
with SIFT in the features2d module. On Ubuntu 24.04 the build dependencies
include `build-essential`, `libopencv-core-dev`, `libopencv-imgproc-dev` and
`libopencv-features2d-dev`. Build in a scratch copy of this directory.

```sh
make -j2 check
```

The Makefile links only features2d, imgproc and core. Override
`OPENCV_CFLAGS` and `OPENCV_LIBS` for a different install prefix.
The AArch64 implementation uses NEON where available. To exercise scalar
distance arithmetic even on a NEON target, rebuild with
`make -B check CPPFLAGS=-DDAISY_SCALAR`.

The test generates rectangles and a blank control in memory. It checks the
worker output against direct calls for 3 references, 4 queries and 5 angles.
It also checks distances, tied nearest neighbours, translation, scale,
outliers, spatial coverage and invalid dimensions. No samples are downloaded
or saved. To see the synthetic scores, run

```sh
./synthetic --emit | ./exact
```

Development checks used Ubuntu 24.04 on x86-64 under WSL, GCC 13.3 and
OpenCV 4.6.0. In a separate local comparison, the earlier worker with a scalar
distance routine and this standalone build agreed on 620 synthetic scores and
on the output and exit status of seven malformed streams.

Under QEMU, the ARM64 build with NEON matched the reference ARM64 worker
on 620 scores with synthetic rectangles, shifts and noise, and on the
same seven invalid input cases. A heavier random-noise run reached the
reference worker's 12-second timeout in emulation. The 60 scores from
the included test also agreed across x86-64 and ARM64. The extended
comparison harness is outside this package. We have not run this standalone
build on Daisy. The tests measure consistency on synthetic inputs only.

## Worker protocol

Use a private pipe. The four unsigned header bytes hold the reference count
(1–40), query count (1–64), angle count (5) and profile (0). Each image is
78 columns by 62 rows, one byte per pixel, packed in row order with no padding.
The worker expects preprocessed images. It does not interpret sensor packets.

1. Write the header and all references. Read the ASCII line `READY`.
2. Write each query and read its ASCII result line. The first integer is the
   zero-based query index. Each reference then contributes five integers in
   the order 0°, −12°, +12°, −6°, +6°. References always use 0°.
3. Close the input after the final query. Treat any nonzero exit, timeout,
   missing line or incomplete result as a failed run.

Each stage has a 12-second process alarm. The input is processed in memory.
Real biometric images and features are sensitive. Keep them out of source
trees, logs, public test reports and shared pipes.

## Changes and origin

This is a standalone adaptation of [SIGFM in the Goodix libfprint fork](https://github.com/goodix-fp-linux-dev/libfprint/tree/7ebe0c809b4d1df3400e84299a4ec4acdea84590/libfprint/sigfm).
The upstream files `sigfm.cpp` and `img-info.hpp` credit Matthieu CHARETTE,
Natasha England-Elbro and Timur Mangliev. This package preserves their names
and licence notices. Contact details remain in the upstream files.

Daisy uses up to 240 corners, one SIFT descriptor per corner and query
orientation, and lossless conversion of each descriptor to 128 bytes.
It computes distances in both directions in one pass. Mutual matches are
checked for distance ratio, point separation and geometric agreement under
a similarity transform. Reference features are prepared once per invocation.

The 2026-12-13 extraction combines the active `simd.cpp` profile and
`exact.cpp` worker. It keeps the NEON distance routine, adds portable scalar
arithmetic, limits the interface to the active profile and removes unused
libfprint and experimental code. It builds independently of the libfprint
ABI. Vendor firmware and Goodix register profiles are outside this module.

| Source used for the adaptation | SHA-256 |
| --- | --- |
| Upstream sigfm.cpp | `95ba50258d68a145841e3f51c4f9927ed5ec518e86f09b1222d725281f56c9c5` |
| Upstream img-info.hpp | `ad2950b078e9c9ed723bcb5fd74eab85fa412d8c3c31c84b3e103289a1951374` |
| Daisy simd.cpp | `4e4ae758e4ce51cf6eba34befdd2f9f579cc1957e8806e8b321c561dcd537d67` |
| Daisy exact.cpp | `f8a1f349dbfc341f2d1615d08f6711bafd80f6833d958038f9f589f2293f28e1` |

This directory is distributed under [LGPL-2.1-or-later](../../LICENSES/LGPL-2.1.txt).
OpenCV is an external dependency.
