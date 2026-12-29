# Daisy kernel for development

This opt-in build includes the AK09918 magnetometer and a fuel gauge timeout correction. The [r8 release recipe](../../BUILDING.md) and published images are unchanged. Building this variant does not change the phone. Keep the selected DTB, modules and kernel together.

## Build

Use the graph, source archive and compiler from [Building the Daisy kernel](../../BUILDING.md#hardware-sources). In a clean checkout on Linux, choose a new output directory.

```sh
python3 -I -B kernel/next/build.py --prepare-only graph linux-7.3.9.tar.xz out-check
python3 -I -B kernel/next/build.py graph linux-7.3.9.tar.xz out-next
```

The first command stops after generating both DTBs, applying the kernel patches and resolving the configuration. The second also builds the kernel and modules. The helper prepares the additional inputs in a temporary directory. The existing recipe checks the source archive and merged tree before applying them. It leaves the checked-out r8 files untouched.

## What changed

The [optional rear torch](torch/README.md) exposes ten brightness levels in Phosh. It builds separately after the kernel and its modules.

[PR #2](https://github.com/maximiliandr/daisy-linux/pull/2) adds the AK09918 at address `0x0c` on `i2c-sensors`. Both supplies use the 1.8 V L6 rail. The verified portrait convention has X to the right, Y toward the earpiece and Z out of the display. The [mount matrix](https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux.git/%2B/master/Documentation/devicetree/bindings/iio/mount-matrix.txt) maps the raw magnetic vector to `(-Y, X, Z)`. Linux exposes the matrix through IIO. Apply it once when converting raw sensor values to the display frame. The r8 configuration already selects the `ak8975` module through `AK09911`. The development configuration also requests it explicitly.

The additional [driver correction](ak09918-scale.patch) skips the AK09912 fuse-access sequence on the AK09918. The AK09918 has no documented factory adjustment bank at `0x60`. The [AKM electrical characteristics](https://files.waveshare.com/upload/c/cf/AKM-AK09918C.pdf#page=6) give a nominal sensitivity of 0.15 µT per count. The [register table and mode list](https://files.waveshare.com/upload/c/cf/AKM-AK09918C.pdf) describe the supported addresses and modes in section 11. The IIO scale in gauss per count is therefore `0.001500`.

## Fuel gauge

The [SRAM release fix](pmi8994-fg-timeout.patch) comes from [Rafał Opiłowski’s charging proposal](https://github.com/maximiliandr/daisy-linux/pull/1). The driver now interprets a timeout of 5000 milliseconds as five seconds on both acquisition and release. Successful reads can still wait for the controller to share its memory. A slow temperature reading alone does not indicate a timeout.

The charging temperature thresholds, current limits and shutdown policy remain unchanged. Testing this fix does not validate a different charging policy. Do not apply the same change twice.

## Magnetometer verification on one Mi A2 Lite

On a running 7.3.9 r8 system, a temporary DT overlay using the original PR orientation automatically bound the stock driver. The revised mount matrix below was tested in the display calculation and checked in both compiled device trees. It has yet to be tested through a boot of the revised DTB. The device reported WIA bytes `48 0c`. The stock driver exposed `0.002244` G/count on all axes. A temporary build of the corrected driver exposed `0.001500` on all axes and supplied 15 sets of readings over three batches. The sensor entered runtime suspend after each batch and resumed for the next read. Both temporary modules were removed.

The standard and lab-clock DTBs build with the same existing phandles and camera links as the baseline. The extra sensor node is the only change to either device tree.

The built-in sensor self-test passed three times. The uncalibrated field magnitude at the original bench position was much larger than the Earth's field. On this handset a 60-second rotation test produced two closely matching offset estimates. After offset correction the field was about 47 µT. Never reuse one handset’s offsets on another device.

A separate R8 test app used coherent magnetic samples from the sensor with the kernel driver unloaded. The original transform reversed north. With the earpiece raised, raw accelerometer Y was positive. Two sets of three rotations and a comparison with a second phone supported the revised direction. This was a qualitative check of magnetic north. It did not measure absolute accuracy. The accelerometer and gyroscope device tree properties are unchanged.

A [second patch](ak09918-buffer.patch) checks the AK09918 data-ready bit when using polling or the end-of-conversion GPIO. Buffered reads finish with ST2 and discard samples on overflow. Read the three axes as one buffered vector for a moving compass. Separate axis reads trigger separate conversions.

On the same handset, a temporary overlay with the revised matrix and both driver changes supplied two batches of 43 buffered vectors at about 10 Hz. The test application then received 156 vectors and used the gyroscope at 100 Hz. These checks used the running r8 kernel. No artificial overflow or timeout was injected. The heading comparison with another phone used the earlier test application.

A cold boot and a suspend/resume cycle with the integrated device tree remain unverified. Storage timing stays at the r8 settings. The lab application, calibration files and private recordings are outside this kernel change.
