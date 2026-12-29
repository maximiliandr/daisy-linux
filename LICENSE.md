# Daisy source licenses

The original contributions of the Daisy project are offered as open source.
Unless a more specific notice below or in the file applies, you may use,
modify and redistribute those contributions under the
[GNU General Public License, version 2](LICENSES/GPL-2.txt) or any later
version published by the Free Software Foundation (`GPL-2.0-or-later`).
They are provided without warranty, to the extent permitted by law.

| Files | Terms |
| --- | --- |
| Camera application, its Makefile, preview controller and C++ tests | `GPL-2.0-only` |
| [Daisy Lab panel, controls, policy, icon and tests](system/files/usr/local/bin/daisy-lab) | `GPL-2.0-or-later` |
| [MSM GPU startup policy patch](kernel/rc7/clocks) | `GPL-2.0-only` |
| [PMI8950 torch module, register sequence, build script and C test](kernel/next/torch/README.md#source-notes) | `GPL-2.0-only` |
| [Board files, build tool and board documentation](kernel/board/daisy-combined.dts) | [BSD-3-Clause](kernel/board/LICENSE) |
| [Camera launch service, icon, policy and tests](system/files/opt/daisy-photo-app-v1) | `GPL-2.0-or-later` |
| Python viewer, video launcher and Lua playback controls | `GPL-2.0-or-later` |
| Linux base and camera patches, link helper, IMX486 driver code and their build files | `GPL-2.0-only`. See [source notes](NOTICES.md) for the sensor data. |
| [SIGFM scoring and tests](fingerprint/sigfm/README.md) and [matcher integration](system/files/usr/lib/daisy-fingerprint/matcher) | [GNU Lesser General Public License, version 2.1](LICENSES/LGPL-2.1.txt) or later (`LGPL-2.1-or-later`) |
| [USB networking patch](kernel/rc7/usb) | `GPL-2.0-or-later` |
| [Registration and lock-screen service, feedback, policy and tests](system/files/usr/lib/daisy-fingerprint) | `GPL-2.0-or-later` |
| [Goodix live driver and local generator](fingerprint/driver/README.md) | `GPL-2.0-only`. The user-space interface header includes the [Linux syscall exception](LICENSES/Linux-syscall-note). No vendor data is licensed here. |
| [Sensor acquisition and stability worker](fingerprint/sensor/README.md) | `LGPL-2.1-or-later` |
| [Fingerprint panel, viewer adapter, icon and tests](system/files/usr/local/lib/daisy-map-plus) | `GPL-2.0-or-later` |
| [Desktop settings and launcher fragments](system/files/etc) | `GPL-2.0-or-later` |
| [GTK rendering patches](gtk/README.md) | [GNU Lesser General Public License, version 2.1](LICENSES/LGPL-2.1.txt) or later (`LGPL-2.1-or-later`) |
| [Phoc compositor patches](phoc/README.md) | [GNU General Public License, version 3](LICENSES/GPL-3.txt) or later (`GPL-3.0-or-later`) |
| libcamera simple pipeline patch | [GNU Lesser General Public License, version 2.1](LICENSES/LGPL-2.1.txt) or later (`LGPL-2.1-or-later`) |
| SoftISP tuning file and Daisy's contributions to it | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) |
| Other original documentation and repository settings | `GPL-2.0-or-later` |

The kernel defconfig is generated from an existing Linux configuration.
The project offers any original changes to it under `GPL-2.0-only`.
Existing rights and notices in upstream material remain in effect.
The license documents themselves retain their own terms.

The [source notes](NOTICES.md) document the factory origin of the register sequences included in both IMX486 drivers, the Goodix profile input, and third-party firmware. Existing third-party terms remain in effect.
