# Daisy Linux for Xiaomi Mi A2 Lite

A Phosh system for the Xiaomi Mi A2 Lite (`daisy`), based on Nura/postmarketOS. RC2 r8 adds an English interface and a Russian translation. The bilingual image booted from internal storage on the reference handset and answered over USB. The table records the owner's application tests on r7.

| What ran on the reference phone with r7 | Result |
| --- | --- |
| First login and unlock | The owner reached the desktop, enrolled a finger and unlocked with normal finger placement. Edge contact was less reliable. |
| Rear IMX486 and front OV5675 | Both sensors produced photos and 720p30 H.264 video. Short recordings contained AAC audio with the microphone enabled. The owner confirmed playback. |
| Fingerprint feedback | The rejection handler submitted a lock-screen message and produced a short vibration. The owner felt the pulse. |
| Clock controls | CPU reached 2,150,400 kHz. GPU selections read back as 685 and 725 MHz. Both returned to their original limits. Long-term stability at elevated clocks remains unmeasured. |

The tested phone has the 64 GB storage configuration and a Goodix GF3258DN2 reader. Xiaomi lists 3/32, 4/32 and 4/64 variants. Compatibility with the 32 GB units and with other camera or fingerprint modules still needs a device test. Video remains limited to 60 seconds in HD and 120 seconds in 4:3. [Xiaomi specifications](https://www.mi.com/it/mi-a2-lite/specs/)

## Find the sources

| Area | Entry points |
| --- | --- |
| Kernel, board, clocks, camera modules and vibration | [Kernel recipe](kernel/rc7/build.sh), [DTS](kernel/board), [external module build](kernel/modules.sh), [haptics fix](kernel/haptics/README.md) |
| Bootloader | [lk2nd 22.0 build with the 36 MiB kernel layout](bootloader/build.sh) |
| Camera, media player and UI | [Camera](camera/README.md), [camera supervisor](system/files/opt/daisy-photo-app-v1), [player](system/files/usr/lib/daisy-video), [application payload](system/files) |
| Fingerprints and login | [Goodix capture](fingerprint/driver), [wake driver](fingerprint/driver-wake), [libfprint backend](fingerprint/libfprint), [matching code](fingerprint/native), [service](system/files/usr/lib/daisy-fingerprint), [PIN setup](first-login) |
| Rendering and translations | [GTK patches](gtk), [Phoc patches](phoc), [Russian catalog](po/ru.po) |
| Image and packages | [Build instructions](BUILDING.md), [input manifest](system/payload.json), [installation and recovery](INSTALL.md) |

Both rear-camera drivers include the complete register programs. The [driver notes](kernel/imx486/README.md) identify Xiaomi's source firmware and explain how to verify each table. The [build instructions](BUILDING.md) list the binary inputs for the image, and the [component notices](NOTICES.md) identify their origins. The r7 image remains the reference for on-device comparisons.

[Build and image verification](VERIFICATION.md) · [Кратко по-русски](README.ru.md)
