# Adjustable rear torch for the Xiaomi Mi A2 Lite

This optional LED module targets the PMI8950 and the exact Daisy camera board and kernel family used by r8 and the R9 test build. It exposes `daisy:white:torch` to logind and Phosh. It leaves the published r8 build unchanged.

## Build and test

First complete the [development kernel build](../README.md#build). From the repository root, run

```sh
bash kernel/next/torch/build.sh out-next out-torch
```

Use a new output directory. The script needs a native C compiler, the kernel toolchain, `llvm-strip` and `modinfo`. It runs the host register model before building `out-torch/release.ko`. The host test checks all 100 level pairs, single-operation faults, unexpected initial values and external changes. It cannot measure emitted light.

The module, [systemd unit](daisy-lamp.service) and [udev rule](73-daisy-lamp.rules) are supplied as integration sources. The target unit expects the stripped file at `/usr/local/lib/daisy-lamp/daisy_lamp.ko`. It starts before the graphical session. The packaging step must verify the kernel and module set together. Keep exactly one driver in charge of the block. An existing flash child, another torch, an unexpected boot register state or an incompatible board must stop activation.

## What changes on Daisy

Phosh gets ten brightness levels. Zero switches the light off. Readback waits for the pending LED operation before returning a level. This prevents the tile from showing the previous value after the light goes out. The wait is specific to the LED work item and the task-context read path in the pinned kernel.

The original Xiaomi `torch_0` request of 120 mA on a 200 mA scale selects code 9. Levels 1 through 10 map to codes 0 through 9, nominally 12.5 through 125 mA. Level 10 retains the previous single-level module's setting. Only channel 0 is used. No strobe or second output is enabled. The module checks the active state every 50 ms while lit and switches off on suspend and shutdown. A fault blocks further enables. The optional bench timeout stays relative to the first enable even during adjustments.

[Rafał Opiłowski's PR #3](https://github.com/maximiliandr/daisy-linux/pull/3) identified the need to cycle the hardware enable when changing the current. On our unit, an in-place write changed the register readback while the measured light stayed at its initial level. This implementation keeps Daisy's single-owner driver and performs the verified off and on sequences under one lock for each change. The light can go out briefly during the transition.

## Device checks

On one Mi A2 Lite with a temporary module on the R9 test system, the rear camera measured ten distinct steps at a fixed 499 µs exposure and 1× gain. Mean green-channel values on an 8-bit scale rose from 55.5 at level 1 to 106.9 at level 5 and 137.3 at level 10. Reversing the sweep returned to 55.5. These are relative readings of the same scene. LED current and luminous flux were not measured.

The Phosh slider selected every level and recalled level 6 after switching off and on. The updated camera client requested continuous light, took a lit photo and turned the light off on changes to the front camera and on exit. Use a client that reads `max_brightness`. An older client may assume a binary interface.

## Source notes

The C sources are GPL-2.0-only. See the [license](../../../LICENSES/GPL-2.txt). The register sequence draws on the downstream [QPNP flash driver](https://github.com/xiaomi-msm8953-devs/android_kernel_xiaomi_msm8953/blob/dcaf331bd84a5faf23b8641ff195e4833a5c47bc/drivers/leds/leds-qpnp-flash.c) (The Linux Foundation, 2014–2018) and Kostiantyn Andriiuk's [Vince torch work](https://github.com/kotXio/postmarketos-xiaomi-vince/blob/53b64af082348b40484205192b319bd2096484c7/patches/kernel/0014-pmi8950-dual-color-torch.patch) (2026). The Daisy version uses a single output, its own board checks and the Xiaomi Daisy channel limit.
