# Daisy kernel for development

This opt-in build includes the AK09918 magnetometer. The [r8 release recipe](../../BUILDING.md) and published images are unchanged. Building this variant does not change the phone. Keep the selected DTB, modules and kernel together.

## Build

Use the graph, source archive and compiler from [Building the Daisy kernel](../../BUILDING.md#hardware-sources). In a clean checkout on Linux, choose a new output directory.

```sh
python3 -I -B kernel/next/build.py --prepare-only graph linux-7.3.9.tar.xz out-check
python3 -I -B kernel/next/build.py graph linux-7.3.9.tar.xz out-next
```

The first command stops after generating both DTBs, applying the kernel patches and resolving the configuration. The second also builds the kernel and modules. The helper prepares the additional inputs in a temporary directory. The existing recipe checks the source archive and merged tree before applying them. It leaves the checked-out r8 files untouched.

## What changed

[PR #2](https://github.com/maximiliandr/daisy-linux/pull/2) adds the AK09918 at address `0x0c` on `i2c-sensors`. Both supplies use the 1.8 V L6 rail. The sensor-to-display transform is `(Y, -X, Z)`. Linux exposes that matrix through IIO. Apply it once when converting raw sensor values to the display frame. The r8 configuration already selects the `ak8975` module through `AK09911`. The development configuration also requests it explicitly.

The additional [driver correction](ak09918-scale.patch) skips the AK09912 fuse-access sequence on the AK09918. The AK09918 has no documented factory adjustment bank at `0x60`. The [AKM electrical characteristics](https://files.waveshare.com/upload/c/cf/AKM-AK09918C.pdf#page=6) give a nominal sensitivity of 0.15 µT per count. The [register table and mode list](https://files.waveshare.com/upload/c/cf/AKM-AK09918C.pdf) describe the supported addresses and modes in section 11. The IIO scale in gauss per count is therefore `0.001500`.

## Verification on one Mi A2 Lite

On a running 7.3.9 r8 system, a temporary DT overlay with the same magnetometer properties automatically bound the stock driver. The device reported WIA bytes `48 0c`. The stock driver exposed `0.002244` G/count on all axes. A temporary build of the corrected driver exposed `0.001500` on all axes and supplied 15 sets of readings over three batches. The sensor entered runtime suspend after each batch and resumed for the next read. Both temporary modules were removed.

The standard and lab-clock DTBs build with the same existing phandles and camera links as the baseline. The extra sensor node is the only change to either device tree.

The built-in sensor self-test passed three times. The uncalibrated field magnitude at the original bench position was much larger than the Earth's field. This is evidence for sensor operation only. Check the magnetic environment and bias before using the readings for navigation.

A cold boot of the complete candidate, system sleep with the new sensor, physical axis orientation and absolute heading accuracy are still unverified. Raw X, Y and Z reads are separate conversions. A compass application also needs calibration and compensation for tilt and nearby magnetic sources.
