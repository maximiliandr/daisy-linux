# Xiaomi Mi A2 Lite (`daisy`) on Nura · Daisy Linux RC2 r8

Daisy Linux brings the rear camera and fingerprint reader of the **Xiaomi Mi A2 Lite** into [Nura](https://nura.eco/) (formerly postmarketOS). It boots from internal storage into Phosh, a Linux desktop designed for touch. You can take photos with either camera, record a clip with sound, play it back, and enroll a finger to unlock the phone. The Daisy apps follow the desktop language and include English and Russian.

The comparison below describes the standard Nura **v26.06** setup we started with on our 4 GB / 64 GB handset. The owner also tested the clean r8 installation on that phone. Installations with different camera or fingerprint sensors, and the 32 GB variants, still need device tests. [Photos from the test handset](README.md#photos-from-the-test-handset)

## Stock Nura and Daisy Linux on the Mi A2 Lite

| Feature | Stock Nura on our handset | Daisy Linux RC2 r8 |
| --- | --- | --- |
| Rear camera · Sony IMX486 | The rear sensor was unavailable in the camera app. | Autofocus, 12 MP and faster 3 MP stills, photo and video denoising, and selectable video modes. |
| Front camera · OmniVision OV5675 | Linux already had an OV5675 driver. | Corrected the sensor’s board configuration and adapted the capture path for full-frame 5 MP stills and fixed-focus video. Switch cameras in the same app. |
| Phosh desktop | On this phone the stock interface felt sluggish in everyday use. | GTK can redraw just the changed part of a window and uses a cheaper shader for common gradients. Phoc coalesces frame callbacks for hidden windows and avoids redundant panel animations. |
| Fingerprint reader · Goodix GF3258DN2 | There was no working enrollment or screen unlock for this reader. | Enroll and manage fingers in the Fingerprints app, unlock Phosh, and get a message and a short vibration after a rejected read. |
| Kernel for Snapdragon 625 (MSM8953) | Nura v26.06 ships `7.0.9-r0`. | Linux stable **7.3.9**, with MSM8953 board support and Daisy’s device patches. |

## Cameras and desktop performance

The rear camera offers a focus-area control, 4:3, 720p and 1080p video settings, and a 60 fps option at 720p. On the test handset, both cameras saved JPEGs and recorded **720p at 30 fps** with microphone audio. The clips played back on the phone. HD clips currently stop at 60 seconds and 4:3 clips at 120 seconds. **LED flash is a future task.**

In a fixed GTK rendering test, the average time for one render call fell from **96 ms to 71 ms**. In a separate small animation, the median area reported for repaint fell from the whole buffer to **1.8%**. These measurements cover those two workloads. Daisy Lab also offers optional clock controls. Short hardware tests reached a 2.15 GHz CPU limit and GPU limits of 685 and 725 MHz, then restored the original settings. Sustained overclocking remains unverified.

## How fingerprint unlock works

The implementation runs **locally in Linux, without a Trusted Execution Environment (TEE)**. A kernel driver reads the sensor over SPI. During enrollment, the app guides you through 30 touches and a separate confirmation touch. A userspace matcher compares fingerprint features and the unlock service uses the enabled profiles for the local Phosh session. Normal finger placement was reliable on the test phone. Edge-only contact was less consistent.

The sensor interface and enrollment data have restricted Linux permissions. Someone with root access can still read or alter biometric data or the unlock service. Choose your own PIN on first boot. It remains available for screen unlock and is required for administrator access. The clean image starts with an empty fingerprint database and SSH disabled.

## Kernel and security updates · 15 December 2026

For this chip, the Nura v26.06 package was **7.0.9-r0** and the Nura development repository listed **7.1.3-r2**. Daisy combines the MSM8953 hardware tree with **7.3.9**, the upstream stable release of 14 December. We ported the camera interface, USB networking, charging and GPU changes and rebuilt the camera and fingerprint modules for the new kernel. The newer camera control interface already handles suspend and resume through Linux runtime power management. [Nura v26.06 package index](https://mirrors.aliyun.com/postmarketOS/v26.06/aarch64/) · [Nura development package](https://pkgs.nura.eco/package/main/postmarketos/aarch64/linux-postmarketos-qcom-msm8953) · [Linux 7.3.9 changes](https://cdn.kernel.org/pub/linux/kernel/v7.x/ChangeLog-7.3.9)

The new stable base includes fixes for [TCP/IPv4 (CVE-2026-98432)](https://ubuntu.com/security/CVE-2026-98432) and [the NFS server (CVE-2026-99362)](https://ubuntu.com/security/CVE-2026-99362) that were missing from our 7.0.9 baseline. The image includes OpenSSL libraries 3.5.10, SQLite 3.54.1 and FFmpeg 8.1.4. We checked the r8 inventory against Alpine v3.24’s published fixes in `main` and `community`. For all 176 source packages with matching advisory entries, the installed versions met the listed fixed versions. That check covers published Alpine fixes as of the date above. Nura-specific code, firmware and Daisy’s own changes have separate security coverage. [Alpine security database](https://secdb.alpinelinux.org/v3.24/)

## Download and install

**A clean install erases the phone’s user data.** The tested starting point is an unlocked Mi A2 Lite with the project’s 36 MiB lk2nd bootloader already installed in slot A. During normal boot, lk2nd may briefly display the board name and loader version before the Nura splash. The installation leaves the handset's Xiaomi splash partition in place. Installation directly from factory Android remains unverified.

1. Open **Source code (zip)** under **Assets** and read `INSTALL.md` for the bootloader, backup and recovery steps.
2. Download `daisy-phosh-7.3.9-rc2-r8-bilingual.img.gz` and its matching `.sha256` file. This is the compressed image for the `userdata` partition. From the download directory on Linux, verify it with the command below.

   ```sh
   sha256sum -c daisy-phosh-7.3.9-rc2-r8-bilingual.img.gz.sha256
   ```

3. Follow the sparse conversion and flashing steps in `INSTALL.md`. The guide calls the downloaded file `daisy.img.gz`. On first boot, choose a PIN on the phone.

## Open-source implementation

The source archive includes the Daisy apps, drivers, patches and build recipes. Start with `camera/` for the camera app and its libcamera changes, and `kernel/imx486/` for both complete rear driver variants. The register tables are included in the C files, with their origin in Xiaomi’s stock firmware documented in `kernel/imx486/README.md`. The Goodix driver, userspace matcher and profile generator are under `fingerprint/`. The generator takes a matching vendor firmware segment as a local build input.

The desktop changes are under `gtk/` and `phoc/`. See `BUILDING.md` for upstream revisions and required binary inputs, `VERIFICATION.md` for build and handset tests, and `system/packages.lock.tsv` for the package versions in the image.
