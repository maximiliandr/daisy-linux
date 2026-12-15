# Daisy haptic motor on Linux 7.3.9

The Xiaomi Mi A2 Lite device tree encodes the four brake amplitudes as big-endian cells. The four values on the test phone are 3, 3, 0 and 0. Reading the first four bytes reversed the effective braking profile from register value `0x0f` to `0xc0`. The [driver patch](0001-pmi8998-brake-and-magnitude.patch) handles both the cell format and the older four-byte Qualcomm format, validates each step and reads back the brake register at probe. It scales the 8-bit rumble strength over 255 steps so that a full-strength request stays within the configured maximum.

With LLVM 22.1.3 on the path, run `bash build.sh /path/to/rc1/out /path/to/new-module-build` against the configured Daisy RC1 kernel output including its Module.symvers. The module uses the in-tree source from that kernel. Its device alias matches the PMI8998-compatible haptics node on Daisy. The test device reported `brake pattern 0x0f verified` when the patched driver bound to the PMIC.
