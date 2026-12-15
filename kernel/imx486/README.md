# Daisy IMX486 rear camera

These two Linux V4L2 drivers target the Sony IMX486 with the Ofilm actuator
on the reference Xiaomi Mi A2 Lite. Generate the sensor table includes at build time from the pinned local Android sensor library. The Linux drivers use the resulting data at runtime.

| Source | Role on the development phone | Link frequencies in device-tree order |
| --- | --- | --- |
| [0.9, capture](daisy_imx486_capture.c) | Preview, stills, video and focus while the camera is open | 252, 498, 288 MHz |
| [0.3, baseline](baseline/daisy_imx486_capture.c) | Single preview mode restored after the session | 252 MHz |

Both builds produce `daisy_imx486_capture.ko`. Keep them in separate directories.
Only one can be bound at a time. The [link helper and session sequence](../../BUILDING.md)
describe the endpoint transition. The service on the phone checks specific
build IDs. These sources alone do not install or switch the modules.

## Build and verify

Use a disposable copy of this directory and the reference Linux source tree
with its matching kernel output and `Module.symvers`. The [kernel notes](../../BUILDING.md)
identify the revision and configuration. Export absolute paths in `KERNEL_SRC`
and `KERNEL_OUT`. From this directory run

```sh
set -eu
python3 -B prepare.py "$IMX486_LIBRARY"
python3 -I -B check_modes.py --stock "$IMX486_LIBRARY"
for path in "$PWD" "$PWD/baseline"
do
    make -C "${KERNEL_SRC:?}" O="${KERNEL_OUT:?}" ARCH=arm64 LLVM=1 M="$path" -j2 modules
    modinfo -F version "$path/daisy_imx486_capture.ko"
done
```

The [offline check](check_modes.py) uses Python 3 and the standard library.
It checks both drivers' ordered register writes against pinned hashes and
verifies the three capture descriptors against the programmed dimensions,
line and frame lengths, PLL values and exposure defaults. It never opens a
device. An optional `--stock /path/to/libmmcamera_sakura_imx486_ofilm.so`
argument compares the rows to the specific local file below without loading it.

On 13 December 2026 both modules built for AArch64 against 7.0.9-msm8953.
For each version, the machine code, read-only data in `.rodata` and imported
symbols matched the corresponding development module. Debug data, module
metadata, symbol tables and build IDs differed. The rebuilt modules have
not been loaded on the phone.

## What came from where

* **Driver code.** Daisy lab adapted the [Mi A2 IMX486 driver](https://github.com/sdm660-mainline/linux/blob/a8353824cfea0f2ff4b92cf9ba2a3274dd97f13d/drivers/media/i2c/imx486.c)
  by Gianluca Boiano, with IMX376 and IMX258 ancestry. The Intel notice,
  GPL-2.0 identifier and author names remain. Contact addresses were omitted.
  The Daisy changes cover board validation, power ownership, error cleanup,
  runtime PM, live exposure and gain, mode selection and focus. This snapshot
  of 13 December 2026 keeps the two development versions independent.
* **Board wiring.** Xiaomi's [Daisy Android 10 device tree](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/46a57878aa01f4e7bfc7ba0efd4a4ea02e7de557/arch/arm/boot/dts/qcom/msm8953-camera-sensor-qrd.dtsi)
  served as a hardware reference. The Linux drivers check the Daisy node,
  CCI bus, clock, GPIO and shared regulator arrangement. The custom Linux
  board description and the Android device tree differ.
* **Register values and order.** The source was Xiaomi's Mi A2 Lite factory
  image `V11.0.21.0.QDLMIXM` from the archive
  `daisy_global_images_V11.0.21.0.QDLMIXM_20210630.0000.00_10.0_5cab9352ea.tgz`.
  The input file was `/vendor/lib/libmmcamera_sakura_imx486_ofilm.so`
  (580376 bytes, SHA-256
  `1390a6996c34411c9cb3d44995f7829d0a394c21a4a1deee066090544969d15c`).
  We read the data in this ARM ELF file and converted the register pairs to
  Linux CCI writes. The project does not ship the library or its executable
  code. We have not verified separate redistribution terms for the ordered
  sensor tables. See [source notices](../../NOTICES.md).
* **Lens.** The focus limits 262–524 come from the reference Ofilm module's
  calibration. The default 393 is the midpoint. The 0.9 driver uses the
  lab's actuator initialization, positioning and parking path at address
  `0x0c`. Validate the actuator, travel limits, power rails and wiring on
  other modules before use. The sensor ID alone cannot establish compatibility.

| Capture array | Byte offset in that file | Writes | Purpose |
| --- | ---: | ---: | --- |
| `daisy_initialization_0` | `0x5e04` | 59 | Common initialization |
| `daisy_initialization_1` | `0x9e14` | 1 | Orientation register |
| `daisy_mode_12mp` | `0x3dee8` | 54 | 4032 × 3016, 30 fps |
| `daisy_mode_preview` | `0x45f08` | 54 | 2016 × 1508, 30 fps |
| `daisy_mode_60fps` | `0x49f18` | 54 | 2016 × 1508, 60 fps |

Each row occupies eight bytes in the file. The address and value fields
are 16-bit little-endian integers, followed by a zero 32-bit delay. The
sensor receives the value as a single byte. The baseline uses the same
two initialization blocks and calls its preview block `daisy_mode_2`.
A stream starts with the two common blocks followed by one mode. The rates
above refer to sensor timing. Output frame rate depends on the rest of the
camera pipeline.

## What matches other IMX486 drivers

The [Mi A2 camera proposal](https://github.com/sdm660-mainline/linux/pull/267) targets the Snapdragon 660
phone called jasmine. Its [driver commit](https://github.com/sdm660-mainline/linux/commit/f3636196ddcc154fb541e8b807edddd10351a931) credits MediaTek's
imx486mipiraw driver for the sensor settings. The [source used for comparison](https://github.com/sdm660-mainline/linux/blob/a8353824cfea0f2ff4b92cf9ba2a3274dd97f13d/drivers/media/i2c/imx486.c)
has two 30 fps modes. Its links run at 252 MHz for 2016 × 1508 and 492 MHz
for 4032 × 3016. The corresponding Daisy links run at 252 and 498 MHz.
Daisy also has a 288 MHz mode for 2016 × 1508 at about 60 fps.

Xiaomi published MediaTek's GPLv2 sensor code in the [cactus-p-oss](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/94e20d0312d431415d88278e83384962cdda4936/drivers/misc/mediatek/imgsensor/src/common/v1/imx486_mipi_raw/imx486mipiraw_Sensor.c)
and [begonia-p-oss](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/03ffbf50810a1229d637809cfe803663d2548c09/drivers/misc/mediatek/imgsensor/src/common/v1/imx486_mipi_raw/imx486mipiraw_Sensor.c) branches. The six literal register arrays
compared in these two revisions agree. Inclusion in a shared source tree
alone does not identify the camera fitted to a particular phone.

| Daisy reference mode | Compared setting | Equal bytes vs Mi A2 | Equal bytes vs MediaTek |
| --- | --- | ---: | ---: |
| Preview, 2016 × 1508 | Same size, 30 fps | 51/54 | 51/54 |
| Photo, 4032 × 3016 | Same size, 30 fps | 43/54 | 43/54 |
| Fast video, 2016 × 1508 | Same size, **30 fps** | 43/54 | 43/54 |

Each denominator counts the 54 addresses in one Daisy mode array. A match
requires the same address and value. For Mi A2 we included the mode's separate
PLL list and split 16-bit writes into two bytes, most significant byte first.
The count ignores ordering, additional addresses on the other side, common
initialization and later control writes. For full resolution one of the
54 addresses is absent from both comparison sets.

The last row measures differences from 30 fps. Neither comparison supplies
the exact Daisy fast mode. MediaTek's dedicated high-speed array targets
1280 × 720 at the sensor and matches 33/54 bytes. Daisy instead converts
a larger sensor image to 720p. None of the alternative settings were
tested on the phone.

The MediaTek tables were compared after the Daisy data had been recovered
from the factory file. The comparison does not establish a license for
the Daisy register sequences.
