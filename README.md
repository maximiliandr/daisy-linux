# Daisy Linux for Xiaomi Mi A2 Lite

A community build of Nura (formerly postmarketOS) for the Xiaomi Mi A2 Lite (`daisy`). It brings the 12 MP rear camera and Goodix fingerprint reader to Linux, improves the front camera and makes the Phosh desktop smoother on the Snapdragon 625. RC2 r8 boots from internal storage and includes English and Russian interfaces.

| On our 4 GB / 64 GB Mi A2 Lite | What changes from stock Nura v26.06 |
| --- | --- |
| Rear camera | Daisy Camera supports the Sony IMX486 with autofocus, 12 MP and 3 MP photos, denoising and video with microphone audio. |
| Front camera | A board configuration fix and changes to the capture path enable full-frame 5 MP photos and fixed-focus video with the existing OV5675 driver. Both cameras recorded 720p30 clips that played back on the phone. |
| Fingerprint unlock | Enroll a finger, enable it for Phosh unlock and receive a message and a short vibration after a rejected touch. Matching runs locally in Linux without a TEE. Root access can expose or alter enrollment data. |
| Desktop and clock controls | GTK and Phoc redraw less of the screen during small updates. Daisy Lab offers optional CPU and GPU limits. |
| Kernel | Linux 7.3.9 with Daisy patches replaces the stock MSM8953 kernel based on Linux 7.0.9. |

The tested phone has the 64 GB storage configuration and a Goodix GF3258DN2 reader. Xiaomi lists 3/32, 4/32 and 4/64 variants. Compatibility with the 32 GB units and with other camera or fingerprint modules still needs a device test. Video remains limited to 60 seconds in HD and 120 seconds in 4:3. [Xiaomi specifications](https://www.mi.com/it/mi-a2-lite/specs/)

[Full release notes and security update coverage](RELEASE.md) · [Installation and recovery](INSTALL.md)

## Photos from the test handset

| Daisy Camera | Fingerprint | Scanner |
| --- | --- | --- |
| <img src="docs/photos/rear-camera.jpg" width="300" alt="Daisy Camera showing the rear camera viewfinder and 12 MP photo mode"> | <img src="docs/photos/fingerprint-settings.jpg" width="300" alt="Fingerprint settings with one enrolled finger enabled for unlock"> | <img src="docs/photos/fingerprint-scanner.jpg" width="300" alt="Scanner showing a grayscale sensor frame above the Freeze frame control"> |
| Live preview from the IMX486, with the focus area visible. | An enrolled finger enabled for screen unlock. | Live view from the Goodix reader during a touch. Tap **Freeze frame** to inspect a single frame. |

| Phosh app drawer | Daisy Lab |
| --- | --- |
| <img src="docs/photos/phosh-apps.jpg" width="300" alt="Phosh app drawer with Daisy Camera, Daisy Video, Daisy Lab and Fingerprint"> | <img src="docs/photos/daisy-lab.jpg" width="300" alt="Daisy Lab with a 650 MHz GPU limit and 2.016 GHz CPU limit selected"> |
| The project apps alongside the standard Nura apps. | The standard CPU and GPU limits are selected. Higher limits are optional. |

## Find the sources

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
