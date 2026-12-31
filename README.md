# Daisy Linux for Xiaomi Mi A2 Lite

Daisy Linux R9 is an experimental Nura v26.06 build for **Xiaomi Mi A2 Lite (daisy)**. It runs Phosh on Linux 7.3.11. The current candidate identifies itself as `Daisy Linux R9-rc6`. The reference phone has 4 GB of RAM, 64 GB of internal storage and slot A active.

[Release notes](RELEASE.md) · [Installation and recovery](INSTALL.md) · [What has been tested](VERIFICATION.md) · [Build and source status](BUILDING.md) · [Firmware and factory data](r9/NOTICES.md)

**A clean installation erases userdata.** Back up your files and check the recovery procedure first. Use the 36 MiB lk2nd layout documented in the installation guide. A compatible loader can stay in place.

## What changes from R8?

| Area | R8 | R9 |
|---|---|---|
| Camera | Software capture with rear autofocus and front camera support | Software capture remains the default. Optional ISP processing for the main rear and front cameras, plus experimental secondary rear support. Mode changes show progress. |
| Video and light | Front and rear recording | Sound enabled by default on first use, system microphone profiles, ten torch levels and a short light pulse for photos. 1080p60 remains disabled. |
| Navigation | No bundled Daisy Compass | Calibrated magnetic heading, tilt compensation and gyro smoothing. |
| Fingerprint | Local Goodix enrollment and unlock | Improved handoff after wake and clearer enrollment confirmation. Matching still runs in Linux outside a trusted execution environment. |
| Wireless | Earlier wcn36xx driver | Changes to receive aggregation and HT20 transmission. Wake by Magic Packet is experimental. |
| Desktop | GTK and Phoc redraw optimizations | Console uses Cairo to address corrupted text after switching windows. Other apps keep the desktop renderer. |
| Kernel and power | 7.3.9 | 7.3.11, rebuilt modules and a corrected fuel gauge release timeout. HS400 remains enabled. |

## How does it compare with stock Nura?

The reference is the **Nura v26.06 Daisy** baseline documented for [R8](https://github.com/maximiliandr/daisy-linux/blob/f4eba61cf06f2d9899e1a0431823daa59aab5cf5/README.md#what-changes-from-stock-nura). These are feature comparisons. They do not measure speed or battery life. Later Nura builds may differ.

| Component | Stock Nura v26.06 reference | Daisy Linux R9 |
|---|---|---|
| Main rear camera, Sony IMX486 | Unsupported in the recorded baseline | Photos, video, focus controls and optional ISP capture |
| Front camera, OmniVision OV5675 | Basic capture | Photos, fixed-focus video with sound and optional ISP capture |
| Goodix fingerprint reader | No Phosh fingerprint unlock in the recorded baseline | Enrollment and lock-screen matching on the tested sensor variant |
| Kernel | 7.0.9-r0 in the v26.06 package index checked on 31 December 2026 | 7.3.11-msm8953-daisy-rc1 with board-specific changes |

## First use

1. Set a new PIN on the phone. Register fingerprints again if needed. The PIN is also required for administration. Root access on this system can expose fingerprint data.
2. In **Daisy Camera**, start with the standard path. Try ISP in good light. Autofocus may hunt during video. For smoother portrait recording, try 720p30 or 720p60. See [the results for 1080p30](VERIFICATION.md#portrait-video-on-rc6).
3. In **Daisy Microphone**, try the upper microphone with EANS for speech. Restart the phone after changing the profile and check which profile is active.
4. For **Daisy Compass**, disconnect USB and follow the one-minute calibration away from large metal objects. Calibrate each handset separately.

Keep backups. One test phone has experienced storage timeouts at startup and after suspend. See [known issues](RELEASE.md#known-issues) before using USB OTG.

## Project

This is an independent project. I use OpenAI Codex to help develop and document changes and test them on my phone. Please report issues in this repository with the build identifier and steps to reproduce. Remove personal data, network identifiers, keys and biometric information.

[Component licenses](LICENSE.md) · [Source notices](NOTICES.md) · [Previous R8 documentation](https://github.com/maximiliandr/daisy-linux/tree/f4eba61cf06f2d9899e1a0431823daa59aab5cf5)
