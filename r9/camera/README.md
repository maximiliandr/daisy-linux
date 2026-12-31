# Daisy Camera · R9-rc6 source selection

Xiaomi Mi A2 Lite (`daisy`), Linux `7.3.11-msm8953-daisy-rc1`. This selection covers the camera client, the main image signal processor (ISP) path, the focus policy and rear light. It includes source for review and host tests. It contains no firmware, application binaries, calibration records or installation tools.

## How a frame reaches the screen

The [client](components/camera/daisy_camera.cpp) starts in the standard camera mode. Selecting an ISP profile asks the [supervisor](components/isp/supervisor.py.in) to hand the camera to the selected pipeline. The [backend](components/isp/isp_backend.py) checks the kernel and camera subsystem before use. The [VFE module](components/isp/kernel/daisy_camera_vfe.c) produces NV12 frames. The [bridge](components/isp/isp_bridge.py) passes frame slots and metadata to the client. [Still capture](components/camera/isp_capture.inc) converts a selected frame for JPEG. Startup and switching can take several seconds.

| Mode | Source | Capture option |
|---|---|---|
| 40, 41 | Main rear, front | Standard path |
| 42, 43 | Main rear, front | ISP 720p30 video |
| 44, 45 | Main rear | ISP 1080p30, 720p60 video |
| 47 | Secondary rear | Experimental ISP path, separate module required |

**1080p60 remains disabled** after a lockup during capture and encoding. For a dark scene, try the standard mode or improve the lighting. The secondary sensor requires board-specific inputs outside this selection.

## Focus and light

- The main rear autofocus uses ISP sharpness measurements and contrast search. [Visibility checks](components/isp/kernel/visibility.h) reject dim, clipped and low-detail areas. After brief darkness, the same unmoved lens position can qualify again if scene, exposure and peak checks agree. A changed scene requires a search. Successful locks reset the consecutive failure counter.
- [Search timing](components/isp/kernel/r8_focus.h) uses six frames per step at 30 fps or ten at 60 fps. The first eligible measurement follows a 120 ms settling guard after lens movement. Up to three additional frames are allowed before aborting a step. White balance can progress during metering. These are algorithm settings, not measured focus times or phase-detection autofocus.
- [Shutter policy](components/camera/isp_link.hpp) evaluates incoming frames for up to 2.9 seconds of waiting. A saved JPEG alone does not establish a focus lock. The client expands the 720p staging pool to 18 frames at 30 fps and 32 at 60 fps while keeping the 1080p allocation at 12. Release builds leave `DAISY_LAB_CAMERA_AUTOMATION` undefined.
- [Rear light](components/torch/daisy_lamp.c) offers off and ten torch settings. The 120 mA request maps to code 9, nominally 125 mA. This is a register setting, not a current measurement. The camera uses torch illumination for photos. See [sequence and attribution](components/torch/sequence.h) for the downstream QPNP and vince work. Keep the original copyright and SPDX notices.

## Reuse and verification

The files under `components/` already contain the changes. The optional [unified diff](rc4-to-rc6.patch) is relative to the matching rc4 component sources. It combines the shutter, wait, buffer, release-command, reacquisition, settling and white-balance changes with kernel bindings. The last change to the host-only stream fixture supplies the preceding poll timestamp for the timing guard. The fixture is outside the installed payload.

The [Makefile](components/camera/Makefile) uses C++20, libcamera 0.8, SDL2, SDL2_ttf, libjpeg, gettext and D-Bus. For the cross-build, [build-camera.sh](components/build-camera.sh) takes the camera source directory, a matching AArch64 musl sysroot, the matching libcamera SDK and a new output directory. It expects Clang, LLD, LLVM tools and the GCC 15.2.0 C++ headers. The kernel modules require the matching configured MSM8953 kernel tree, symbol versions and CAMSS private headers.

Host checks available on Linux include `make -C components/camera check-preview check-light` and `python3 -I -B components/isp/test_bridge.py`. They exercise local logic only. The full image also requires the baseline sensor drivers, camera service, media tools, matching manifests, external depth module and device-tree inputs.

The [expanded supervisor](reference/supervisor.py) and [service bindings](reference/70-daisy-isp.conf) are reference text for this specific build. Their hashes, both Python ISP helpers and the lamp service match the 7.3.11 packaging records. Rebuild the bindings when a dependency changes. The release ISP directory identifier was `f71172916fc85719acae61df2a0aabdcea9e7fbb64f406e2d1fcf2a05a885965`. The camera executable SHA-256 was `b07aa5fb391842677af42c8fd84b33968a8d05e6fdf72bcf7d98f9a6dae93d8d`.

**Handset evidence comes from rc5.** Four short recordings in modes 42–45 decoded with AAC audio and 867 total video frames. The app reported zero dropped or duplicated frames and zero new focus decisions during those recordings. Two dark main-camera stills lacked a confirmed lock. A torch-assisted shot recorded a lock. The rc6 filesystem comparison reported no replacement of these camera files. Refocusing during video, gallery return and rendering with the changed compositor need their own rc6 checks. This source selection was assembled without running the camera or rebuilding its binaries.
