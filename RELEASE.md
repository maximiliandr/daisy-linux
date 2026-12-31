# Daisy Linux R9-rc6 for the Xiaomi Mi A2 Lite

An experimental Nura build with Phosh and Linux 7.3.11 for the **Mi A2 Lite (`daisy`) only**. This release candidate builds on [R8 rootfs1](https://github.com/maximiliandr/daisy-linux/releases/tag/r8).

**A clean install erases `userdata`, including your files, accounts, PIN and settings.** Unlocking the Android bootloader also erases user data. Make a backup on another device and verify it before proceeding.

[Install and recover](INSTALL.md) · [R8 and Nura comparison](README.md) · [Test results and hashes](VERIFICATION.md)

## Download and install

For a clean install on Windows or Linux, download **four files** from **Assets**. Keep each checksum in the same folder as its image.

| Download | Purpose |
| --- | --- |
| `daisy-phosh-7.3.11-r9-rc6.sparse.img` and `daisy-phosh-7.3.11-r9-rc6.sparse.img.sha256` | System image for Xiaomi fastboot. Write it only to `userdata`. |
| `lk2nd-daisy-36m.img` and `lk2nd-daisy-36m.img.sha256` | Bootloader with the required 36 MiB kernel layout. This file matches the R8 release loader. |

The optional `.img.gz` download contains the same system as a compressed raw image. You can skip it and its checksum. For fastboot, use the `.sparse.img` file.

**Choose the guide that matches your phone.** Both guides cover backups, checksum verification and first boot. Installing R9 erases `userdata`, even when upgrading from R8.

- **[Install with an existing lk2nd](INSTALL.md#start-with-an-existing-lk2nd)** — If you already run R8 or another Linux build, check your loader first. With a verified compatible loader, flash only `userdata` and reboot.
- **[Install from factory Android](INSTALL.md#start-with-factory-android)** — Back up your Android data before unlocking. Follow the guide to save the original boot partition, write the system and test lk2nd from RAM before installing the loader. The full transition from stock Android to R9 and a return to stock still need hardware testing.

We tested a 4 GB / 64 GB Mi A2 Lite with an unlocked bootloader, slot A active and a compatible loader already installed. The 32 GB model and slot B remain unverified. Stock lk2nd’s 32 MiB layout overlaps this kernel in memory. Check the actual loader as described in the guide. Its version number alone is insufficient. Do not substitute the `lk2nd.img` inside the system image.

On first boot, set a PIN and register your fingerprints again. Run `cat /etc/daisy-build` in Console to check for `Daisy Linux R9-rc6`.

## Changes since R8

- **Camera and torch.** Daisy Camera opens in software mode. Hardware image processing (ISP) is optional for the main and front cameras and experimental for the secondary rear camera. Switching can take several seconds. Try standard mode in low light. Video starts with sound enabled unless you mute it. Quick Settings offers ten torch levels. The photo light is a short torch pulse.
- **Microphone.** The lower microphone remains the default. For speech, try **Upper mic + EANS** in Daisy Microphone. Apply the change, restart the phone and check the active profile. The selection also applies to Daisy Camera. Experimental noise reduction depends on compatible factory data.
- **Compass and unlock.** Daisy Compass combines the AK09918 magnetometer with tilt and gyro readings. Disconnect USB and follow the one-minute calibration away from metal. The arrow indicates magnetic north. Fingerprint handling after wake and enrollment confirmation have also changed.
- **Network and desktop.** Wi-Fi changes cover receive aggregation and HT20 transmission. Experimental Magic Packet wake lets devices on the local network wake the phone on supported connections. It can increase battery use or fail during long standby. The screen stays locked. GNOME Console uses Cairo to address text corruption after window switches. The rest of the desktop keeps OpenGL.
- **Power and updates.** The fuel gauge now waits up to five seconds for SRAM release. Battery reads can still pause. The full temperature policy proposed in PR #1 was not adopted. R9 updates musl, SQLite, Firefox ESR and APK. Keep the kernel and its matching modules together.

## Known issues

**Back up regularly.** One test handset showed intermittent eMMC timeouts during boot and resume, including a write failure after suspend with USB OTG attached. The cause is unresolved. HS400 remains enabled. Avoid suspend with OTG attached. If storage becomes read-only, stop writes and preserve the kernel log if possible.

**Rear camera video can briefly lose focus.** Autofocus can hunt during recording, making the subject look sharp, then blurry, then sharp again. It may be possible to reduce this by changing when the camera starts a new focus search. This build does not include that change.

**Portrait 1080p30 can stutter in ISP mode.** The recorder can run out of free buffers and repeat the previous frame. Three short tests had 63, 4 and 2 repeated frames. In one clip, the image held for 100 ms during a pan. All three files decoded successfully. We have not established a link between focus changes and these repeats.

For smoother portrait video, try **720p30 or 720p60**. Neither mode repeated frames in our short tests. Changes to buffering or frame rotation may help 1080p30 in a future build. We have not verified a fix. **1080p60 remains disabled** after a capture and encoding lockup.

The screen may dim while you enroll a fingerprint. The default timeout is unchanged in this build. In the balanced profile, run `gsettings set org.gnome.settings-daemon.plugins.power idle-dim false` from Console to turn off early dimming for your account. The normal screen lock remains enabled.

## Firmware and factory data

The 47 firmware files in the two Qualcomm packages match both the original Nura v26.06 Phosh image and R8 byte for byte. The MSM8953 package supplies firmware for several devices, including Daisy. The separate Adreno package comes from linux-firmware. Camera and fingerprint modules contain settings derived from Xiaomi factory releases. The optional EANS microphone profile is generated on the phone from compatible factory calibration data.

See [file lists, source revisions and embedded tables](r9/NOTICES.md) for details.

## Verification and credits

The reference phone acknowledged all 31 userdata writes in Xiaomi fastboot and returned to USB networking. Its existing 36 MiB development loader with logging stayed in slot A. The supplied quiet loader has the same hash as the separate R8 release loader.

The sparse and gzip images were checked against the same 3,187,671,040-byte system image. Filesystem expansion passed offline checks at two sizes. For issue reports, include the build, memory size, power source, USB role and steps to reproduce. Remove personal data from logs.

Thanks to [Rafał Opiłowski](https://github.com/rafalopilowski1) for the merged [AK09918 board support](https://github.com/maximiliandr/daisy-linux/pull/2), the [fuel gauge timeout correction](https://github.com/maximiliandr/daisy-linux/pull/1) and the [torch brightness proposal](https://github.com/maximiliandr/daisy-linux/pull/3). R9 incorporates the timeout fix separately and uses Daisy’s own adjustable torch driver.
