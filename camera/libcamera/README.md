# Eight internal buffers for the libcamera simple pipeline

The Xiaomi Mi A2 Lite test camera uses a private build of libcamera 0.8.0. The [patch](libcamera-0.8.0-simple-eight-buffers.patch) changes one constant in `src/libcamera/pipeline/simple/simple.cpp` from four to eight. The existing source file carries `SPDX-License-Identifier: LGPL-2.1-or-later`.

The extra buffers feed the conversion path, including the software ISP used on the test phone. The maximum number of queued device requests stays at four. The sensor format and the H.264 encoder queues are unchanged. Any device using this pipeline in the patched library can incur higher memory use. Keep the system library unchanged.

## Check and apply

Start in this patch directory. Set `LIBCAMERA_SRC` to a separate writable libcamera 0.8.0 source tree. These commands require GNU patch and sha256sum. The first check pins the exact input file used on the development phone.

```sh
(
    set -eu
    change="$PWD/libcamera-0.8.0-simple-eight-buffers.patch"
    cd "${LIBCAMERA_SRC:?Set LIBCAMERA_SRC to the libcamera source tree}"
    file=src/libcamera/pipeline/simple/simple.cpp
    printf '%s  %s\n' c237d3ce229bda4f83d55490cdb2308a4ed9570943c618ac38f0c85cf4e2a5e5 "$file" | sha256sum -c -
    patch -p1 --dry-run --batch --forward --fuzz=0 < "$change"
    patch -p1 --batch --forward --fuzz=0 < "$change"
    printf '%s  %s\n' 75670ab3db912d45041f853375c27c751b7d4d0b044db67e2e029d4191cdb7aa "$file" | sha256sum -c -
)
```

For a compatible AArch64 build environment, the relevant Meson options were `-Dpipelines=simple -Dipas=softisp -Dsoftisp-gpu=disabled -Dudev=enabled` with `--buildtype=release`. Rebuild libcamera using the target system's toolchain and matching dependencies. This patch alone does not provide the phone's kernel drivers, sensor tuning or camera launcher.

## Rear sensor tuning

[daisy_imx486_capture.yaml](softisp/daisy_imx486_capture.yaml) is the SoftISP profile for the IMX486 on the test phone. The black level is fixed at 4096 in the 16-bit range, equivalent to 64 in RAW10. This addresses a purple cast in dark areas. The launch environment adds the parent of the `softisp` directory to the IPA configuration search path. The front OV5675 retains its original fallback. Do not select this profile for other sensors.

## Verification

The diff matches the two source files used for the four- and eight-buffer builds. Forward and reverse dry runs applied without offsets. Of the 75 libcamera object files compared across those builds, only `pipeline_simple_simple.cpp.o` changed. The patched library was used in the camera tests. The change has not been tested on other devices.
