# Daisy Linux for the Xiaomi Mi A2 Lite

Daisy Linux is my experimental build of Nura (formerly postmarketOS) for the Xiaomi Mi A2 Lite (`daisy`). On my 4 GB / 64 GB phone I tested the camera, fingerprint unlock, media playback and the CPU/GPU frequency controls in Daisy Lab. [Handset test results](VERIFICATION.md)

## What changes from stock Nura?

| Feature | Stock Nura v26.06 for Daisy | Daisy Linux r8 |
| --- | --- | --- |
| Main rear camera · Sony IMX486 | ❌ Unsupported | ✅ 12 MP and 3 MP photos, Ofilm autofocus, focus-area selection, denoising and video |
| Front camera · OmniVision OV5675 | ✅ Basic capture | ✅ Full-frame 5 MP photos and fixed-focus video with sound |
| Fingerprint reader · Goodix GF3258DN2 | ❌ Fingerprint unlock unsupported | ✅ Finger enrollment and Phosh unlock, with a short vibration and message on a rejected touch |
| Desktop rendering | Phosh with stock GTK and Phoc | GTK and Phoc limit how much of the screen is redrawn. [Measurements](RELEASE.md#desktop-performance) |
| Kernel | Linux 7.0.9 | Linux 7.3.9 with Daisy board and driver changes |

On r7, both cameras recorded 720p at 30 fps with microphone audio, and the clips played back on the phone. The rear camera also offers 4:3 video, 1080p and a 60 fps setting at 720p. [Nura device page](https://wiki.nura.eco/wiki/Xiaomi_Mi_A2_Lite_%28xiaomi-daisy%29) · [Recording limits](#why-does-video-recording-stop)

## How fingerprint unlock works

A kernel driver reads the Goodix sensor over SPI. To enroll a finger, make 30 touches and one confirmation touch. The unlock service compares new touches against enabled profiles. On my handset, normal finger placement worked reliably. Touching only the edge of the finger was less consistent.

Matching runs **locally in Linux, outside a Trusted Execution Environment (TEE)**. Linux permissions restrict access to the sensor and enrollment data, but a process with root access can read or change them. A clean install starts with no enrolled fingers. The PIN you choose at first boot also unlocks the screen and is required for administrator access. I’d welcome help adding TEE-based matching.

## Installing this build

The full image installs to internal storage and needs the Daisy 36 MiB build of lk2nd in the active boot slot. **Installation erases user data.** The guide covers Windows and Linux. [GitHub downloads](https://github.com/maximiliandr/daisy-linux/releases) · [Files to download](RELEASE.md#download-and-install) · [Already using lk2nd](INSTALL.md#start-with-an-existing-lk2nd) · [Starting from factory Android](INSTALL.md#start-with-factory-android)

I share this build as is, without warranty. Test reports and suggestions are welcome in **Issues**. Include the build, your phone’s RAM and storage sizes, what you tried and what happened.

To find your build number, open **Console** on the phone and run `apk list --installed daisy-full-test`. For r8 the package version is `1.0_rc2-r8`.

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

| Other hardware | Result on the test handset |
| --- | --- |
| Auxiliary rear camera | ❔ Xiaomi lists the Samsung S5K5E8. Its chip ID and image capture still need verification on this handset. |
| Rear LED | ❌ I plan to add flash for photos in Daisy Camera and a flashlight toggle in Phosh quick settings. |
| Touchscreen | ✅ Linux registered a Goodix touchscreen. The active device tree identifies it as GT917D. |
| Motion and ambient light | ✅ Earlier tests on this handset recorded accelerometer and gyroscope readings from the ST LSM6DSL and light readings from the Lite-On LTRF216A. |

The 32 GB models and phones with other camera or fingerprint sensors still need testing. [Xiaomi board description for the auxiliary camera](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/46a57878aa01f4e7bfc7ba0efd4a4ea02e7de557/arch/arm/boot/dts/qcom/msm8953-camera-sensor-qrd.dtsi#L144) · [Xiaomi specifications](https://www.mi.com/it/mi-a2-lite/specs/)

## Connectivity and charging on the test handset

| Feature | What I observed |
| --- | --- |
| USB networking and SSH | ✅ USB networking to my PC and SSH sessions over it have been stable so far. SSH is off by default. |
| SIM, mobile data, Wi-Fi and incoming SMS | 🟡 The phone recognized the SIM, connected over mobile data and Wi-Fi, and received text messages in ordinary use. |
| Voice calls and outgoing SMS | ❔ Untested. |
| Charging | ✅ The low charging current I saw earlier did not recur on r8 with a new 1 m Baseus Cafule Micro-USB cable. With the screen on, net battery current averaged about 970 mA on either wall charger and 759–865 mA across three power bank tests. |

## Why does video recording stop?

Daisy Camera r8 stops **720p and 1080p recordings after 60 seconds** and **4:3 recordings after 120 seconds**. These fixed limits keep test clips short. The settings screen shows the limit for the selected mode. Changing or disabling the timer requires editing the [camera source](camera/daisy_camera.cpp#L1424) and rebuilding Daisy Camera. Longer recordings still need testing on the phone.

The camera launcher also limits each file it writes to **96 MiB**. A recording that reaches this limit may end without a playable MP4, even if the phone has free storage. The rear-camera 720p60 finalization step and the recovery tool also check the size of the temporary file. Recovery needs free storage for a second copy. [Camera launcher](system/files/opt/daisy-photo-app-v1/supervisor.py#L130) · [Camera source](camera/daisy_camera.cpp) · [Recovery code](system/files/opt/daisy-photo-app-v1/media.py)

## Development and AI assistance

I worked with OpenAI Codex on the Daisy drivers, apps, builds and documentation, and tested the result on my phone. I maintain these changes independently. Nura prohibits submitting contributions created wholly or partly with generative AI and recommending these tools to solve problems in its community spaces. [Nura AI policy](https://docs.nura.eco/policies-and-processes/development/ai-policy.html)

## Find the sources

You can build individual components without assembling the system image. For example, Daisy Camera builds in an ARM64 development environment, and the IMX486 drivers build against the matching configured kernel.

| Area | Entry points |
| --- | --- |
| Kernel, board, clocks, camera modules and vibration | [Kernel recipe](kernel/rc7/build.sh), [DTS](kernel/board), [external module build](kernel/modules.sh), [haptics fix](kernel/haptics/README.md) |
| Bootloader | [lk2nd 22.0 build with the 36 MiB kernel layout](bootloader/build.sh) |
| Camera, media player and UI | [Camera](camera/README.md), [camera supervisor](system/files/opt/daisy-photo-app-v1), [player](system/files/usr/lib/daisy-video), [application payload](system/files) |
| Fingerprints and login | [Goodix capture](fingerprint/driver), [wake driver](fingerprint/driver-wake), [libfprint backend](fingerprint/libfprint), [matching code](fingerprint/native), [service](system/files/usr/lib/daisy-fingerprint), [PIN setup](first-login) |
| Desktop rendering | [GTK patches](gtk), [Phoc patches](phoc) |
| Image and packages | [Build instructions](BUILDING.md), [input manifest](system/payload.json), [installation and recovery](INSTALL.md) |

Both rear-camera drivers include the complete register programs. The driver notes identify Xiaomi's source firmware and explain how to verify each table. The Goodix profile generator uses a segment of the matching vendor firmware as a local build input. [Camera register tables](kernel/imx486/README.md) · [Build inputs](BUILDING.md) · [Component notices](NOTICES.md)

[Build and image verification](VERIFICATION.md)
