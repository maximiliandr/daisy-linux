# Source notes for this development snapshot

See the [license for each component](LICENSE.md). Existing source notices remain in effect.

## Components with recorded license information

| Component | Origin and scope |
| --- | --- |
| [USB networking](kernel/usb/README.md) | Daisy change of 30 November 2026 to Linux `drivers/usb/gadget/function/u_ether.c`. The upstream `GPL-2.0+` notice means GPL version 2 or later. Preserve its author and copyright notices. |
| [GTK 4.22.4](gtk/README.md) | Daisy gradient specialization and a GDK damage check matching upstream GTK 4.22.5. Retain the GTK source notices. LGPL-2.1-or-later. |
| [Desktop settings](desktop/README.md) | Daisy session, stylesheet and launcher changes. No distribution profile or application package is included. GPL-2.0-or-later. |
| [Daisy Fingerprints](fingerprint/app/README.md) | Original Daisy GTK 3 client, scanner presentation filters, adapter and artificial test inputs. The icon is a drawing. No recordings or account data are included. GPL-2.0-or-later. |
| [Phoc](phoc/README.md) | Daisy source changes through 13 December 2026 against Phoc 0.55.1. Six files specify GPL version 3 or later. The upstream `.reuse/dep5` also permits MIT for `src/output.c` and `src/output.h`. The patches use the GPL version 3 or later option. The GPL text comes from the same Phoc release. |
| [Camera](camera/daisy_camera.cpp) | The source carries `GPL-2.0-only`. On 13 December 2026 the project reformatted the file and extracted [pace.inc](camera/preview/pace.inc) from the same translation unit. Keep that provenance with the fragment. |
| [libcamera patch](camera/libcamera/README.md) | The affected `src/libcamera/pipeline/simple/simple.cpp` in libcamera 0.8.0 carries `LGPL-2.1-or-later`. The change increases the internal buffer count to eight. The included 2.1 text leaves the later-version option intact. |
| [Daisy Lab](daisy-lab/README.md) | Project GPU selector and combined CPU/GPU panel developed in November 2026. December adaptation adds risk confirmation, tighter power checks, GPU monitoring and tests. The active local session requires administrator authentication. GPL-2.0-or-later. |
| [MSM GPU policy](kernel/clocks/README.md) | Project changes from 28 November 2026 to three Linux MSM DRM files. Upstream copyright 2013 Red Hat, author Rob Clark. Retain the original GPL-2.0-only notices. |
| [Board and optional lab clocks](kernel/board/README.md) | Adapted from the Daisy DTS by Alejandro Tafalla and the MSM8953 DTSI by The Linux Foundation, both from 2022. The project recreated the settings of the combined lab tree on 13 December 2026. Preserve the [BSD-3-Clause notices](kernel/board/LICENSE). External kernel includes retain their own terms. |
| [Camera launcher and service](camera/service/README.md) | Project work through 13 December 2026. Includes the launcher, icon, unit, access rule, checks derived from our autofocus experiments, rewritten supervisor and tests. GPL-2.0-or-later. External utilities, system services and camera SDK are separate dependencies. |
| [Linux patches](kernel/README.md) | Diffs against `msm8953-mainline/linux` at `5be94b504b80d032481b90d533ee350ee13850f2`. SCM, SMB charger and the clock controller carry `GPL-2.0-only`. CCI and both CAMSS files use the older `GPL-2.0` spelling for version 2 only. The original notices in the target files stay in place. |
| [Link profile](kernel/link-profile/daisy_imx486_link_profile.c) | The external module source carries `GPL-2.0-only`. Its source notice is separate from the module loader's license string. |
| [IMX486 drivers](kernel/imx486/README.md) | Based on the GPL-2.0 V4L2 driver in sdm660-mainline for the Mi A2. Daisy changes through 13 December 2026 include board checks, power handling, controls, modes and actuator support. Original names and Intel attribution retained, contact addresses omitted. See below for the register data. |
| [Registration, screen unlock and feedback](fingerprint/service/README.md) | Daisy service and policy for the local graphical account. Developed for this project, GPL-2.0-or-later. |
| [Goodix live driver](fingerprint/driver/README.md) | Daisy SPI and capture code, GPL-2.0-only. The shared UAPI header carries the Linux syscall exception. A local generator requires the matching Goodix firmware segment. |
| [Reader and stability worker](fingerprint/sensor/README.md) | Daisy live and QUICK processing adapted for the standalone SIGFM header on 13 December 2026. LGPL-2.1-or-later. |
| [SIGFM scoring](fingerprint/sigfm/README.md) | Based on the Goodix libfprint fork. Copyright 2022 Matthieu CHARETTE, Natasha England-Elbro and Timur Mangliev. Daisy's 13 December 2026 adaptation includes a fixed set of query angles, byte descriptors, NEON and scalar distance calculations, geometric checks and synthetic tests. The [13 December 2026 service patch](fingerprint/service/0002-threshold.patch) adds early stopping at 12 verified pairs. LGPL-2.1-or-later. OpenCV is a separate dependency. |
| [Media helpers](camera/media/README.md) | The project viewer, launcher and Lua controls use GPL-2.0-or-later. They invoke external programs and APIs. Their license does not apply to Loupe, mpv or FFmpeg. |
| [SoftISP profile](camera/libcamera/softisp/daisy_imx486_capture.yaml) | Based on libcamera 0.8.0, `src/ipa/softisp/data/uncalibrated.yaml` (CC0-1.0). The project fixed the black level and added a sensor-specific comment. |
| [Kernel defconfig](kernel/daisy_defconfig) | Generated with Linux 7.0.9 savedefconfig from the working build. The precise distribution input revision remains unverified. |

## Distribution boundaries

The Goodix IMAGE profile is derived locally from the exact Xiaomi firmware segment documented in the [driver instructions](fingerprint/driver/README.md). The segment, generated header, built module and separate wake profile are excluded. Verify applicable permissions before distributing any of those items.

* Keep original attributions. Confirm change notices and dates in the files selected for distribution. Treat a future distribution of compiled binaries, libraries or a system image as a separate review.
* Both IMX486 drivers include ordered register values recovered from Xiaomi's Daisy factory image `V11.0.21.0.QDLMIXM`, file `/vendor/lib/libmmcamera_sakura_imx486_ofilm.so`. The library is excluded. The [driver documentation](kernel/imx486/README.md) records the source digest, byte offsets and comparison with open drivers. Separate redistribution terms for the ordered data have not been verified. The [link helper](kernel/README.md) configures the endpoint.

The operating system, toolchain, proprietary firmware, full kernel tree, camera SDK and personal test data are outside this source snapshot.

## Коротко по-русски

Оба варианта [драйвера IMX486](kernel/imx486/README.md) основаны на открытом драйвере Mi A2. Параметры разводки сверяли с описанием платы Xiaomi. Из файла `/vendor/lib/libmmcamera_sakura_imx486_ofilm.so` заводской прошивки Mi A2 Lite `V11.0.21.0.QDLMIXM` извлекли адреса регистров, значения и порядок записи. Они включены в исходники. Драйверы MediaTek использовали для последующего сравнения. Библиотека Xiaomi для сборки не нужна и в комплект не входит. Условия распространения самих таблиц отдельно не подтверждены.

В [SIGFM](fingerprint/sigfm/README.md) включён алгоритм сравнения с тестами на искусственных изображениях. Добавлен [единый клиент](fingerprint/app/README.md). В комплекте нет снимков отпечатков, шаблонов, настроек учётных записей и заводского профиля Goodix. [Новая служба](fingerprint/service/README.md) формирует профиль владельца с нуля на устройстве.
