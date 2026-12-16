# Daisy Linux r8 for the Xiaomi Mi A2 Lite

This Nura image for the Xiaomi Mi A2 Lite (`daisy`) adds rear-camera capture and fingerprint unlock. [Compare r8 with stock Nura](README.md#what-changes-from-stock-nura) · [Test handset photos](README.md#photos-from-the-test-handset)

## Download and install

Download these four files from **Assets** for a clean install from Windows or Linux.

| File | Purpose |
| --- | --- |
| `daisy-phosh-7.3.9-r8-rootfs1.sparse.img` and its `.sha256` | System image for fastboot and its checksum |
| `lk2nd-daisy-36m.img` and its `.sha256` | Compatible second-stage loader and checksum |

The optional `.img.gz` download contains the same system as a gzip-compressed raw image. For the fastboot instructions, use the `.sparse.img` file.

**Flashing the system image erases `userdata`, including your files and settings.** The handset test started with lk2nd already installed in slot A. The full route from factory Android and the return to stock are still untested. [Install with an existing lk2nd](INSTALL.md#start-with-an-existing-lk2nd) · [Install from factory Android](INSTALL.md#start-with-factory-android)

## Handset checks and known issues

The `rootfs1` image expands its root filesystem on first boot. On the tested 4 GB / 64 GB handset, the filesystem reached **50.58 GiB**, with **44.34 GiB available** after both a clean install and a normal reboot. The owner tested camera capture, fingerprint unlock, playback and clock switching. The 32 GB handset still needs a hardware test. [Handset verification](VERIFICATION.md)

The lock screen can briefly lack a background, and a transient visual glitch was seen when opening the notification shade. [Lock-screen wallpaper setting](INSTALL.md#lock-screen-wallpaper)

## Desktop performance

In a fixed GTK rendering test, the average time for one render call fell from **96 ms to 71 ms**. In a separate small animation, the median area reported for repaint fell from the whole buffer to **1.8%**. These measurements cover those two workloads. Daisy Lab also offers optional clock controls. Short hardware tests reached a 2.15 GHz CPU limit and GPU limits of 685 and 725 MHz, then restored the original settings. Sustained overclocking remains unverified.

## Kernel and security updates · 15 December 2026

For this chip, the Nura v26.06 package was **7.0.9-r0** and the Nura development repository listed **7.1.3-r2**. Daisy combines the MSM8953 hardware tree with **7.3.9**, the upstream stable release of 14 December. The build carries forward the camera interface, USB networking, charging and GPU changes. It includes camera and fingerprint modules rebuilt for this kernel. The newer camera control interface already handles suspend and resume through Linux runtime power management. [Nura v26.06 package index](https://mirrors.aliyun.com/postmarketOS/v26.06/aarch64/) · [Nura development package](https://pkgs.nura.eco/package/main/postmarketos/aarch64/linux-postmarketos-qcom-msm8953) · [Linux 7.3.9 changes](https://cdn.kernel.org/pub/linux/kernel/v7.x/ChangeLog-7.3.9)

The new stable base includes fixes for [TCP/IPv4 (CVE-2026-98432)](https://ubuntu.com/security/CVE-2026-98432) and [the NFS server (CVE-2026-99362)](https://ubuntu.com/security/CVE-2026-99362) that were missing from the 7.0.9 baseline. The image includes OpenSSL libraries 3.5.10, SQLite 3.54.1 and FFmpeg 8.1.4. The release check compared the r8 inventory with Alpine v3.24’s published fixes in `main` and `community`. For all 176 source packages with matching advisory entries, the installed versions met the listed fixed versions. That check covers published Alpine fixes as of the date above. Nura-specific code, firmware and Daisy’s own changes have separate security coverage. [Alpine security database](https://secdb.alpinelinux.org/v3.24/)

The Daisy package version for this build is `1.0_rc2-r8` (release candidate 2, revision 8). [Full package inventory](system/packages.lock.tsv) · [Build and handset checks](VERIFICATION.md)
