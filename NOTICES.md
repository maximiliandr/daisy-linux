# Source notes for this development snapshot

See the [license for each component](LICENSE.md). Existing source notices remain in effect.

## Components with recorded license information

| Component | Origin and scope |
| --- | --- |
| [USB networking](kernel/rc7/usb) | Daisy change of 30 November 2026 to Linux `drivers/usb/gadget/function/u_ether.c`. The upstream `GPL-2.0+` notice means GPL version 2 or later. Preserve its author and copyright notices. |
| [GTK 4.22.4](gtk/README.md) | Daisy gradient specialization and a GDK damage check matching upstream GTK 4.22.5. Retain the GTK source notices. LGPL-2.1-or-later. |
| [Desktop settings](system/files/etc) | Daisy session, stylesheet and launcher changes. The installed text payload is in the system tree. GPL-2.0-or-later. |
| [Daisy Fingerprints](system/files/usr/local/lib/daisy-map-plus) | Original Daisy GTK 3 client, scanner presentation filters, adapter and artificial test inputs. The icon is a drawing. No recordings or account data are included. GPL-2.0-or-later. |
| [Phoc](phoc/README.md) | Daisy source changes through 13 December 2026 against Phoc 0.55.1. Six files specify GPL version 3 or later. The upstream `.reuse/dep5` also permits MIT for `src/output.c` and `src/output.h`. The patches use the GPL version 3 or later option. The GPL text comes from the same Phoc release. |
| [Camera](camera/daisy_camera.cpp) | The source carries `GPL-2.0-only`. On 13 December 2026 the project reformatted the file and extracted [pace.inc](camera/preview/pace.inc) from the same translation unit. Keep that provenance with the fragment. |
| [libcamera patch](camera/libcamera/README.md) | The affected `src/libcamera/pipeline/simple/simple.cpp` in libcamera 0.8.0 carries `LGPL-2.1-or-later`. The change increases the internal buffer count to eight. The included 2.1 text leaves the later-version option intact. |
| [Daisy Lab](system/files/usr/local/bin/daisy-lab) | Project GPU selector and combined CPU/GPU panel developed in November 2026. December adaptation adds risk confirmation, tighter power checks, GPU monitoring and tests. The active local session requires administrator authentication. GPL-2.0-or-later. |
| [MSM GPU policy](kernel/rc7/clocks) | Project changes from 28 November 2026 to three Linux MSM DRM files. Upstream copyright 2013 Red Hat, author Rob Clark. Retain the original GPL-2.0-only notices. |
| [Board and optional lab clocks](kernel/board/daisy-combined.dts) | Adapted from the Daisy DTS by Alejandro Tafalla and the MSM8953 DTSI by The Linux Foundation, both from 2022. The project recreated the settings of the combined lab tree on 13 December 2026. Preserve the [BSD-3-Clause notices](kernel/board/LICENSE). External kernel includes retain their own terms. |
| [Camera launcher and service](system/files/opt/daisy-photo-app-v1) | Project work through 13 December 2026. Includes the launcher, icon, unit, access rule, checks derived from our autofocus experiments, rewritten supervisor and tests. GPL-2.0-or-later. External utilities, system services and camera SDK are separate dependencies. |
| [Linux patches](BUILDING.md) | Original Daisy changes were ported to the pinned Linux 7.3.9 and MSM8953 merged tree. SCM, SMB charger and the clock controller carry `GPL-2.0-only`. CCI and both CAMSS files use the older `GPL-2.0` spelling for version 2 only. The original notices in the target files stay in place. |
| [Link profile](kernel/link-profile/daisy_imx486_link_profile.c) | The external module source carries `GPL-2.0-only`. Its source notice is separate from the module loader's license string. |
| [IMX486 drivers](kernel/imx486/README.md) | Based on the GPL-2.0 V4L2 driver in sdm660-mainline for the Mi A2. Daisy changes through 13 December 2026 include board checks, power handling, controls, modes and actuator support. Original names and Intel attribution retained, contact addresses omitted. See below for the register data. |
| [Registration, screen unlock and feedback](system/files/usr/lib/daisy-fingerprint) | Daisy service and policy for the local graphical account. Developed for this project, GPL-2.0-or-later. |
| [Goodix live driver](fingerprint/driver/README.md) | Daisy SPI and capture code, GPL-2.0-only. The shared UAPI header carries the Linux syscall exception. A local generator requires the matching Goodix firmware segment. |
| [Reader and stability worker](fingerprint/sensor/README.md) | Daisy live and QUICK processing adapted for the standalone SIGFM header on 13 December 2026. LGPL-2.1-or-later. |
| [SIGFM scoring](fingerprint/sigfm/README.md) | Based on the Goodix libfprint fork. Copyright 2022 Matthieu CHARETTE, Natasha England-Elbro and Timur Mangliev. Daisy's 13 December 2026 adaptation includes a fixed set of query angles, byte descriptors, NEON and scalar distance calculations, geometric checks and synthetic tests. The [matcher integration](system/files/usr/lib/daisy-fingerprint/matcher) includes early stopping at 12 verified pairs. LGPL-2.1-or-later. OpenCV is a separate dependency. |
| [Media helpers](camera/media/README.md) | The project viewer, launcher and Lua controls use GPL-2.0-or-later. They invoke external programs and APIs. Their license does not apply to Loupe, mpv or FFmpeg. |
| [SoftISP profile](camera/libcamera/softisp/daisy_imx486_capture.yaml) | Based on libcamera 0.8.0, `src/ipa/softisp/data/uncalibrated.yaml` (CC0-1.0). The project fixed the black level and added a sensor-specific comment. |
| [Kernel defconfig](kernel/daisy_defconfig) | The 7.0.9 baseline configuration is expanded against Linux 7.3.9 by the pinned RC2 recipe. |


## Distribution boundaries

The publicly available [lk2nd 22.0 sources](https://github.com/msm8916-mainline/lk2nd/tree/22.0) retain the licenses and notices of their individual components. The project includes a build recipe and the 36 MiB layout adjustment. Before distributing a compiled bootloader, assemble the applicable license and source notices for the binary.

The IMX486 drivers reconstruct five ordered register sequences from the local factory sensor library. The Goodix capture and wake drivers derive their corresponding profiles from the matching local firmware segment. The input firmware and generated includes are excluded from this source tree. The resulting kernel modules contain the derived data. No separate grant for redistributing those data or a system image containing them has been established. [IMX486 provenance](kernel/imx486/README.md) · [Goodix capture](fingerprint/driver/README.md) · [Goodix wake generator](fingerprint/driver-wake/profile.py)

The complete disk image also includes third-party distribution packages and firmware. The [package inventory](system/packages.lock.tsv) records versions, upstream origins, licenses and source commits reported by APK. A package field alone does not establish redistribution permission. Before placing binaries on GitHub Releases, review the actual payloads, corresponding sources, attribution and notices for the selected artifacts. Keep device backups, media, account credentials and enrollment data out of release assets.

The r8 APK database attributes 44 files to `firmware-qcom-msm8953 4-r0`, marked proprietary. Its recipe collects files for multiple devices, including a Daisy GPU input at revision `9ae200b57743088f83a6f2b02a6b7ce4596a77d6`. The package file list contains no license document. Another three files belong to `firmware-qcom-adreno-a530 20260110-r1`. Its recipe uses linux-firmware, which identifies Adreno files and their applicable notices in WHENCE. Review the matching archive and specific notice files for each binary being offered. [Nura package recipe](https://gitlab.nura.eco/nura/pmaports/-/blob/5c69b0b1e690f44f3f231700180f4253c3e4b64b/device/community/firmware-qcom-msm8953/APKBUILD) · [Upstream firmware inventory](https://gitlab.com/kernel-firmware/linux-firmware/-/blob/20260110/WHENCE)
