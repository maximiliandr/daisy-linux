# Daisy Linux RC2 r8 for the Xiaomi Mi A2 Lite

Daisy Linux is my personal experiment with Nura on the Xiaomi Mi A2 Lite (`daisy`). Stock Nura v26.06 for this model supports the front camera. This release adds the Sony IMX486 rear camera and Goodix fingerprint unlock, improves front-camera capture and reduces redraws in Phosh. The Daisy apps follow the desktop language and include English and Russian.

**RC2 r8** identifies the full image tested here. In the Daisy package version `1.0_rc2-r8`, RC2 means *release candidate 2* and r8 is the package revision.

I tested a clean install to internal storage on my 4 GB / 64 GB model with a Sony IMX486 rear camera, an OmniVision OV5675 front camera and a Goodix GF3258DN2 reader. The 32 GB models and other sensor combinations still need testing. [Photos from the test handset](README.md#photos-from-the-test-handset) · [Comparison with stock Nura v26.06](README.md#what-changes-from-stock-nura) · [Installation and recovery](INSTALL.md) · [Cameras and sensors on my Daisy](README.md#cameras-and-sensors-on-my-daisy)

I share this image as is, without warranty. If you try r8, I welcome successful test reports, bug reports and suggestions in this repository’s **Issues** tab. Please mention your phone’s RAM and storage sizes and what you tried.

## Changes from the official Daisy port

| Feature | Stock Nura v26.06 for Daisy | Daisy Linux r8 |
| --- | --- | --- |
| Main rear camera | ❌ Unsupported | ✅ 12 MP or 3 MP photos, autofocus, focus-area selection, denoising and video |
| Front camera | ✅ Basic capture | ✅ Full-frame 5 MP photos and fixed-focus video with sound |
| Fingerprint unlock | ❌ Unsupported | ✅ Enroll a finger and unlock Phosh |
| Kernel | Linux 7.0.9 | Linux 7.3.9 with Daisy board and driver changes |

## Cameras and desktop performance

Both cameras saved JPEGs and recorded **720p at 30 fps** with microphone audio. The clips played back on the phone. The rear camera also offers 4:3 and 1080p video modes and a 60 fps setting at 720p. Camera flash support is planned.

Daisy Camera uses a timer to keep test recordings short. In r8 it stops **720p and 1080p after 60 seconds** and **4:3 video after 120 seconds**. The timer can be raised or removed in the app. Longer recordings still need testing on the phone.

A separate **96 MiB** limit applies to the temporary video file when saving rear-camera **720p at 60 fps** or recovering an interrupted recording. Above that size, those operations can leave the clip without a playable MP4. Recovery also needs free storage for a second copy.

In a fixed GTK rendering test, the average time for one render call fell from **96 ms to 71 ms**. In a separate small animation, the median area reported for repaint fell from the whole buffer to **1.8%**. These measurements cover those two workloads. Daisy Lab also offers optional clock controls. Short hardware tests reached a 2.15 GHz CPU limit and GPU limits of 685 and 725 MHz, then restored the original settings. Sustained overclocking remains unverified.

## Phone connectivity

My phone recognized the SIM. Mobile data and Wi‑Fi worked in ordinary use, and I received text messages. I haven’t tested voice calls or systematically tested the modem and Wi‑Fi. Outgoing SMS is unverified.

## USB and charging

The USB network connection to my PC and SSH sessions over it have been stable in my tests so far. SSH is off by default on a fresh install.

I tried two USB cables, several wall chargers and a power bank. The phone seemed to draw less current than expected from the chargers and the power bank. So far it has charged consistently only from my PC. I plan to test this again to find out why.

## How fingerprint unlock works

The implementation runs **locally in Linux, without a Trusted Execution Environment (TEE)**. A kernel driver reads the sensor over SPI. During enrollment, the app guides you through 30 touches and a separate confirmation touch. A userspace matcher compares fingerprint features and the unlock service uses the enabled profiles for the local Phosh session. Normal finger placement was reliable on the test phone. Edge-only contact was less consistent.

The sensor interface and enrollment data have restricted Linux permissions. Someone with root access can still read or alter biometric data or the unlock service. Choose your own PIN on first boot. It remains available for screen unlock and is required for administrator access. The clean image starts with an empty fingerprint database. Help exploring TEE-based fingerprint matching for a future release is welcome.

## Kernel and security updates · 15 December 2026

For this chip, the Nura v26.06 package was **7.0.9-r0** and the Nura development repository listed **7.1.3-r2**. Daisy combines the MSM8953 hardware tree with **7.3.9**, the upstream stable release of 14 December. The build carries forward the camera interface, USB networking, charging and GPU changes. It includes camera and fingerprint modules rebuilt for this kernel. The newer camera control interface already handles suspend and resume through Linux runtime power management. [Nura v26.06 package index](https://mirrors.aliyun.com/postmarketOS/v26.06/aarch64/) · [Nura development package](https://pkgs.nura.eco/package/main/postmarketos/aarch64/linux-postmarketos-qcom-msm8953) · [Linux 7.3.9 changes](https://cdn.kernel.org/pub/linux/kernel/v7.x/ChangeLog-7.3.9)

The new stable base includes fixes for [TCP/IPv4 (CVE-2026-98432)](https://ubuntu.com/security/CVE-2026-98432) and [the NFS server (CVE-2026-99362)](https://ubuntu.com/security/CVE-2026-99362) that were missing from the 7.0.9 baseline. The image includes OpenSSL libraries 3.5.10, SQLite 3.54.1 and FFmpeg 8.1.4. The release check compared the r8 inventory with Alpine v3.24’s published fixes in `main` and `community`. For all 176 source packages with matching advisory entries, the installed versions met the listed fixed versions. That check covers published Alpine fixes as of the date above. Nura-specific code, firmware and Daisy’s own changes have separate security coverage. [Alpine security database](https://secdb.alpinelinux.org/v3.24/)

## Download and install

RC2 r8 is distributed as a full system image for a clean install. **Flashing the image replaces the contents of `userdata`, including files and settings from a previous installation.** On Windows or Linux, download the ready-to-flash `daisy-phosh-7.3.9-rc2-r8-bilingual.sparse.img`, the loader `lk2nd-daisy-36m.img` and their two `.sha256` files from **Assets**. Android SDK Platform-Tools supplies `fastboot` for flashing and `adb` for backups in recovery.

- [**Already using lk2nd?**](INSTALL.md#start-with-an-existing-lk2nd) Compare the installed loader with the release file. If they match, keep it and flash only `userdata`.
- [**Coming from factory Android?**](INSTALL.md#start-with-factory-android) Back up personal files before unlocking. The guide covers locked and unlocked phones, a one-time boot from RAM and installing the loader after the desktop opens. The full route from stock Android and the return to stock are still untested.

## Open-source implementation

I developed these Daisy-specific changes with OpenAI Codex and tested the image on a physical Mi A2 Lite. The source archive includes the Daisy apps, drivers, patches and build recipes. You can build individual components without assembling the full image. Start with `camera/` for the camera app and its libcamera changes, and `kernel/imx486/` for both complete rear driver variants. The register tables are included in the C files, with their origin in Xiaomi’s stock firmware documented in `kernel/imx486/README.md`. The Goodix driver, userspace matcher and profile generator are under `fingerprint/`. The generator takes a matching vendor firmware segment as a local build input.

The desktop changes are under `gtk/` and `phoc/`. See `BUILDING.md` for upstream revisions and required binary inputs, `VERIFICATION.md` for build and handset tests, and `system/packages.lock.tsv` for the package versions in the image.
