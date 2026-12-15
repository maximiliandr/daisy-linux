# Daisy Linux for the Xiaomi Mi A2 Lite

Daisy Linux is my personal experiment with Nura (formerly postmarketOS) on the Xiaomi Mi A2 Lite (`daisy`). On my phone, stock Nura booted to the Phosh desktop, but I couldn't use the rear camera or unlock the screen with the fingerprint reader. This project adds support for both.

You can take a 12 MP photo with autofocus, switch to the front camera, record video with sound and play it back on the phone. The build also includes desktop optimizations for the Snapdragon 625. The repository includes the apps, Linux drivers and build recipes for the image.

I distribute **RC2 r8** as a full system image. I tested it from internal storage on my 4 GB / 64 GB handset. It requires the Daisy build of **lk2nd 22.0** in the active boot slot. This second-stage loader reserves 36 MiB for the kernel in RAM. The system image installs to `userdata`. The loader is a separate release file, `lk2nd-daisy-36m.img`. [Release notes](RELEASE.md)

I share this build as is, without warranty. **Installing r8 erases user data.** If the phone already runs Linux, start with the [existing lk2nd guide](INSTALL.md#start-with-an-existing-lk2nd). If it still runs Android, see the [factory Android guide](INSTALL.md#start-with-factory-android). The factory route has yet to be tested end to end on a stock handset.

If you try it on your Mi A2 Lite, I’d like to hear what worked, what broke, or what you’d change. Open an issue in this repository’s **Issues** tab. Include the release you tested and your phone’s RAM and storage sizes. If something went wrong, describe what you did and what happened.

## Photos from the test handset

| Daisy Camera | Fingerprint | Scanner |
| --- | --- | --- |
| <img src="docs/photos/rear-camera.jpg" width="300" alt="Daisy Camera showing the rear camera viewfinder and 12 MP photo mode"> | <img src="docs/photos/fingerprint-settings.jpg" width="300" alt="Fingerprint settings with one enrolled finger enabled for unlock"> | <img src="docs/photos/fingerprint-scanner.jpg" width="300" alt="Scanner showing a grayscale sensor frame above the Freeze frame control"> |
| Rear camera in 12 MP photo mode. | One finger enrolled for screen unlock. | Live view from the Goodix reader during a touch. |

| Phosh app drawer | Daisy Lab |
| --- | --- |
| <img src="docs/photos/phosh-apps.jpg" width="300" alt="Phosh app drawer with Daisy Camera, Daisy Video, Daisy Lab and Fingerprint"> | <img src="docs/photos/daisy-lab.jpg" width="300" alt="Daisy Lab with a 650 MHz GPU limit and 2.016 GHz CPU limit selected"> |
| The project apps alongside the standard Nura apps. | The standard CPU and GPU limits are selected. Higher limits are optional. |

## Cameras and sensors on my Daisy

I built r8 for my 4 GB / 64 GB Mi A2 Lite. These are the parts I could identify on that phone.

| Component | Hardware and observations |
| --- | --- |
| Main rear camera | Sony IMX486, 12 MP, with an Ofilm autofocus actuator. Daisy Camera took photos and recorded video. |
| Front camera | OmniVision OV5675, 5 MP, fixed focus. Photo and video capture worked. |
| Auxiliary rear camera | Xiaomi lists the Samsung S5K5E8 for this position. I haven’t verified its chip ID on my phone or captured images from it in r8. [Xiaomi board description](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/46a57878aa01f4e7bfc7ba0efd4a4ea02e7de557/arch/arm/boot/dts/qcom/msm8953-camera-sensor-qrd.dtsi#L144) |
| Fingerprint reader | Goodix GF3258DN2. I enrolled a finger and used it to unlock Phosh. |
| Touchscreen | Linux registered a Goodix touchscreen. The active device tree identifies it as GT917D. |
| Motion and light | Earlier Linux tests on this handset recorded accelerometer and gyroscope readings from the ST LSM6DSL and light readings from the Lite‑On LTRF216A. |

## What changes from stock Nura?

| Feature | Stock Nura v26.06 on the test phone | Daisy Linux |
| --- | --- | --- |
| Rear camera | The camera app could not use the Sony IMX486. | 12 MP or 3 MP photos, autofocus, focus-area selection, denoising and video recording. |
| Front camera | Nura already included a driver for the OmniVision OV5675. | The corrected board configuration and capture code let Daisy Camera take full-frame 5 MP photos and record fixed-focus video. Both cameras recorded 720p at 30 fps with sound on the test phone. |
| Fingerprint reader | The Goodix GF3258DN2 had no working enrollment or screen unlock. | Enroll a finger in the Fingerprint app and touch the reader to unlock Phosh. A rejected touch gives a short vibration and a message. |
| Desktop | The interface felt sluggish in everyday use on my handset. | The GTK and Phoc changes reduce redraws. Daisy Lab also lets you select CPU and GPU clock limits. |
| Kernel | Linux 7.0.9 for MSM8953. | Linux 7.3.9 with the board and driver changes for this phone. |

**Fingerprint security.** Matching runs locally in Linux, outside a Trusted Execution Environment (TEE). A process with root access can read or change the enrollment data. You can always unlock with your PIN. I'd welcome help exploring TEE-based fingerprint matching for a future release.

**SIM, Wi-Fi and calls.** My phone recognized the SIM. Mobile data and Wi‑Fi worked in ordinary use, and I received text messages. I haven’t tested voice calls or systematically tested the modem and Wi‑Fi. Outgoing SMS is unverified.

**USB, SSH and charging.** The USB network connection to my PC and SSH sessions over it have been stable in my tests so far. SSH is off by default on a fresh install.

I tried two USB cables, several wall chargers and a power bank. The phone seemed to draw less current than expected from the chargers and the power bank. So far it has charged consistently only from my PC. I plan to test this again to find out why.

**Current limits.** HD video clips are limited to 60 seconds and 4:3 clips to 120 seconds. Camera flash support is still on the to-do list. The 32 GB models and phones with other camera or fingerprint sensors still need testing. [Xiaomi specifications](https://www.mi.com/it/mi-a2-lite/specs/)

## Development and AI assistance

I maintain Daisy Linux and test it on my own Mi A2 Lite. I worked with OpenAI Codex, an AI coding assistant, to write and debug the Daisy-specific drivers and apps, prepare builds and document the work. I tested camera capture, playback and fingerprint unlock on the phone and reported what worked and what needed fixing.

The Daisy-specific patches are maintained in this independent repository. Nura prohibits submitting contributions created wholly or partly with generative AI and recommending these tools to solve problems in its community spaces. [Nura AI policy](https://docs.nura.eco/policies-and-processes/development/ai-policy.html)

## Find the sources

You can build individual components without assembling the system image. For example, Daisy Camera builds in an ARM64 development environment, and the IMX486 drivers build against the matching configured kernel. The component guides below list their dependencies and how to check the result.

| Area | Entry points |
| --- | --- |
| Kernel, board, clocks, camera modules and vibration | [Kernel recipe](kernel/rc7/build.sh), [DTS](kernel/board), [external module build](kernel/modules.sh), [haptics fix](kernel/haptics/README.md) |
| Bootloader | [lk2nd 22.0 build with the 36 MiB kernel layout](bootloader/build.sh) |
| Camera, media player and UI | [Camera](camera/README.md), [camera supervisor](system/files/opt/daisy-photo-app-v1), [player](system/files/usr/lib/daisy-video), [application payload](system/files) |
| Fingerprints and login | [Goodix capture](fingerprint/driver), [wake driver](fingerprint/driver-wake), [libfprint backend](fingerprint/libfprint), [matching code](fingerprint/native), [service](system/files/usr/lib/daisy-fingerprint), [PIN setup](first-login) |
| Rendering and translations | [GTK patches](gtk), [Phoc patches](phoc), [Russian catalog](po/ru.po) |
| Image and packages | [Build instructions](BUILDING.md), [input manifest](system/payload.json), [installation and recovery](INSTALL.md) |

Both rear-camera drivers include the complete register programs. The driver notes identify Xiaomi's source firmware and explain how to verify each table. The build instructions list the binary inputs for the image. [Driver notes](kernel/imx486/README.md) · [Build instructions](BUILDING.md) · [Component notices](NOTICES.md)

[Build and image verification](VERIFICATION.md) · [Кратко по-русски](README.ru.md)
