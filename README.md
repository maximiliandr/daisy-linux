# Daisy Linux for the Xiaomi Mi A2 Lite

Daisy Linux is my personal experiment with Nura (formerly postmarketOS) on the Xiaomi Mi A2 Lite (`daisy`). Stock Nura v26.06 for this model supports the front camera. This build adds support for the Sony IMX486 rear camera and Goodix fingerprint unlock, improves front-camera capture and reduces the work needed to redraw the Phosh desktop.

## What changes from stock Nura?

| Feature | Stock Nura v26.06 for Daisy | Daisy Linux r8 |
| --- | --- | --- |
| Main rear camera · Sony IMX486 | ❌ Unsupported | ✅ 12 MP and 3 MP photos, autofocus, focus-area selection, denoising and video |
| Front camera · OmniVision OV5675 | ✅ Basic capture | ✅ Full-frame 5 MP photos and fixed-focus video with sound |
| Fingerprint reader · Goodix GF3258DN2 | ❌ Fingerprint unlock unsupported | ✅ Finger enrollment and Phosh unlock, with a short vibration and message on a rejected touch |
| Desktop rendering | Phosh with stock GTK and Phoc | Fewer redraws. In a fixed GTK test, a render call averaged 71 ms, down from 96 ms |
| Kernel | Linux 7.0.9 | Linux 7.3.9 with Daisy board and driver changes |

On stock Nura, the camera stack exposed only the OV5675 and the fingerprint service listed no reader. On Daisy Linux, both cameras recorded 720p at 30 fps with microphone audio, and the clips played back on the phone. [Nura device page](https://wiki.nura.eco/wiki/Xiaomi_Mi_A2_Lite_%28xiaomi-daisy%29) · [Release notes and rendering measurements](RELEASE.md)

**Fingerprint security.** Matching runs locally in Linux, outside a Trusted Execution Environment (TEE). A process with root access can read or change the enrollment data. You can always unlock with your PIN. I'd welcome help exploring TEE-based fingerprint matching for a future release.

## Installing this build

**RC2 r8** is the full system image I tested on my 4 GB / 64 GB handset. The label comes from the Daisy package version `1.0_rc2-r8`. RC2 means *release candidate 2* and r8 is its package revision. The system image installs to `userdata`. The active boot slot needs the Daisy build of **lk2nd 22.0**, which reserves 36 MiB for the kernel in RAM. The loader is a separate release file, `lk2nd-daisy-36m.img`.

I share this build as is, without warranty. **Installing r8 erases user data.** The guide covers Windows PowerShell and Linux. Both use Android SDK Platform-Tools to flash the ready-made sparse image. If the phone already runs Linux, start with the [existing lk2nd guide](INSTALL.md#start-with-an-existing-lk2nd). If it still runs Android, see the [factory Android guide](INSTALL.md#start-with-factory-android). The factory route has yet to be tested end to end on a stock handset.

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

| Component | Hardware | What has been checked on the 4 GB / 64 GB handset |
| --- | --- | --- |
| Main rear camera | Sony IMX486 · 12 MP · Ofilm autofocus actuator | ✅ Photos, autofocus and video |
| Front camera | OmniVision OV5675 · 5 MP · fixed focus | ✅ Photos and video |
| Auxiliary rear camera | Samsung S5K5E8 in Xiaomi’s board description | ❔ Chip ID and capture unverified on this handset |
| Camera flash | Rear LED | ❌ Unsupported in Daisy Camera r8. Support is planned |
| Fingerprint reader | Goodix GF3258DN2 | ✅ Enrollment and screen unlock |
| Touchscreen | Goodix GT917D in the active device tree | ✅ Linux registered the Goodix touchscreen |
| Accelerometer and gyroscope | ST LSM6DSL | ✅ Readings verified on this phone before r8 |
| Ambient light | Lite-On LTRF216A | ✅ Readings verified on this phone before r8 |

The 32 GB models and phones with other camera or fingerprint sensors still need testing. [Xiaomi board description for the auxiliary camera](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/46a57878aa01f4e7bfc7ba0efd4a4ea02e7de557/arch/arm/boot/dts/qcom/msm8953-camera-sensor-qrd.dtsi#L144) · [Xiaomi specifications](https://www.mi.com/it/mi-a2-lite/specs/)

## Connectivity and charging on the test handset

| Feature | Status | What I observed |
| --- | --- | --- |
| USB networking and SSH | ✅ Tested | The USB connection to my PC and SSH sessions over it have been stable so far. SSH is off by default on a fresh install. |
| SIM, mobile data, Wi-Fi and incoming SMS | 🟡 Limited testing | The phone recognized the SIM, connected over mobile data and Wi-Fi, and received text messages. |
| Voice calls and outgoing SMS | ❔ Untested | I haven’t tried making or receiving calls, or sending a text. |
| Charging | 🟡 Partial | Charging was consistent from my PC. The phone seemed to draw less current than expected from other sources. |

I tried two USB cables, several wall chargers and a power bank. I plan to repeat the charging tests to find the cause.

## Why does video recording stop?

Daisy Camera uses a timer to keep test recordings short. In r8 it stops **720p and 1080p after 60 seconds** and **4:3 video after 120 seconds**. The timer can be raised or removed in the app. Longer recordings still need testing on the phone.

A separate **96 MiB** limit applies to the temporary video file when saving rear-camera **720p at 60 fps** or recovering an interrupted recording. Above that size, those operations can leave the clip without a playable MP4. Recovery also needs free storage for a second copy. [Camera source](camera/daisy_camera.cpp) · [Recovery code](system/files/opt/daisy-photo-app-v1/media.py)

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
