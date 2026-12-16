# Daisy Linux r8 verification

## Clean install on 16 December 2026

The owner tested the `rootfs1` image on a 4 GB / 64 GB Xiaomi Mi A2 Lite with the release 36 MiB lk2nd in slot A. Xiaomi fastboot completed all 33 writes to `userdata` in 269.492 seconds.

| Internal storage | First boot | After a normal reboot |
| --- | ---: | ---: |
| Space allocated to the root partition | 54,307,831,296 bytes | 54,307,831,296 bytes |
| Size of the ext4 filesystem | 54,307,827,712 bytes | 54,307,827,712 bytes |
| Available to the user | 47,610,720,256 bytes (44.34 GiB) | 47,605,104,640 bytes (44.34 GiB) |

The previous candidate left its ext4 filesystem at 2,675,965,952 bytes. The release packaging now records a full filesystem check after the last offline mount. First boot then expands ext4 to within one block of the partition boundary. A separate offline test with a 20 GiB `userdata` also passed. A physical 32 GB handset still needs testing.

The owner confirmed camera operation, fingerprint unlock, media playback and switching CPU/GPU frequency limits in Daisy Lab on this installation. The detailed recording tests below apply to r7.

A follow-up USB check on the running r8 handset matched all 1,203 installed package names and versions to the release inventory. The installed kernel file matched the reference SHA-256. Daisy Camera delivered advancing preview frames from the rear and front sensors in the same session and closed normally. Its conversion checks passed on the phone. mpv decoded both tracks of a synthetic two-second clip through end of file using null audio and video outputs. The fingerprint services were active. The owner performed the physical unlock test.

The owner saw a transient visual glitch when opening the notification shade. Phoc was using the FD506 renderer at 1080 × 2280 and 60 Hz. The logs showed rejected display updates. Five boot journals showed no GPU hang or desktop crash, and the timing did not establish the cause. The lock-screen wallpaper reappeared after reboot. The default wallpaper setting points to a missing file. [Select the installed wallpaper](INSTALL.md#lock-screen-wallpaper)

## Release image digests

Both downloads decode to the same raw image. Each download has a matching `.sha256` file in the release.

| File | Bytes | SHA-256 |
| --- | ---: | --- |
| Uncompressed raw image | 3,187,671,040 | `fec576869394373b2347ead366f1aad0d2506bfd0f50f103ee33bcc32155e97b` |
| `daisy-phosh-7.3.9-r8-rootfs1.img.gz` | 889,415,509 | `6939ed5aaef1b6dffb32921bdf45c8b2278d7e8b503934f1ce78580a36054231` |
| `daisy-phosh-7.3.9-r8-rootfs1.sparse.img` | 2,130,086,320 | `c4dc48736a51ca9ebaa0e426f55b952e0de46a8bccb3b1dd84443515130aef46` |

## Earlier r7 and r8 checks, 15 December 2026

The owner tested r7 on a physical Xiaomi Mi A2 Lite. The offline r8 checks used Linux build hosts, QEMU AArch64 and two disposable Phoc sessions. On 15 December 2026 the earlier r8 image was also installed on that handset from Xiaomi OEM fastboot on slot A. All 33 userdata writes succeeded in 277.831 seconds. After a normal reboot using the installed 36 MiB lk2nd, the Linux USB gadget returned on the same physical port and answered three consecutive pings over USB.

The owner confirmed that the first-login wizard appeared after the clean r8 boot. Later that evening, [photos of the handset](README.md#photos-from-the-test-handset) showed the rear camera viewfinder in 12 MP mode, a live Goodix sensor frame and one enrolled finger enabled for unlock. The owner also confirmed successful fingerprint unlock and that saved camera photos and videos were visible on r8. The detailed 720p30 recordings with audio from both cameras and the on-device playback check were performed on r7.

Earlier Linux hardware checks on this same phone registered a Goodix touchscreen and recorded IIO samples for `lsm6dsl_accel`, `lsm6dsl_gyro` and `ltrf216a`. Those readings identify the motion and ambient-light sensors. They predate r8. The auxiliary rear camera still lacks a handset chip-ID and capture result for r8.

Before that r8 install, the 36 MiB lk2nd had booted from RAM on the same handset. The persistent upgrade replaced the first 348,176 bytes of its existing slot A loader. The full 64 MiB readback matched the expected image and every byte after the replacement matched the original slot. First installation over factory Android and a full stock restore have not been tested.

| Component | Check | Result |
| --- | --- | --- |
| lk2nd 22.0 | Built from its pinned public tag archive with the 36 MiB kernel layout | All 348,176 bytes match the loader used on the phone. SHA-256 `fe25dae20a4a8d25da19d2d4470351828d1cd885e07d4483ae7090a1e23609b0`. |
| Linux 7.3.9 | Prepared the kernel from a clean Git clone. Rebuilt with LLVM 22.1.3, OpenSSL 3.5.10 and the same absolute source and output paths in a private mount namespace | The entire compressed kernel matched r7, SHA-256 `f37dfa8541c9b5b3e75c518799140cd16c640e9ed39f023ca62387a806f93502`. A separate full build produced matching standard and lab device trees and the same exported-symbol table. Different build paths/tool versions produced a different compressed kernel. |
| Camera and translation | Built the AArch64 application, ran the portable preview suite and ARM64 scalar/NEON comparison | 87 preview checks passed. NV12, area scaling, denoising, preview and display packing checks passed. The r8 launcher passes the session language to the unprivileged camera child. |
| Rear sensor | Checked all five register tables in the published C sources against the pinned stock library, then built both variants from their C files and Kbuild alone | The ordered writes and expected mode descriptors matched. Both variants matched the respective reference modules byte for byte in `.text` and `.rodata`. |
| External modules | Compiled capture and baseline IMX486, the link helper, Goodix capture and wake, and PMI8998 haptics against the r7 configured kernel | The first five modules matched the executable `.text` of their r7 counterparts. Goodix compilation used the previously generated local reference headers. These comparisons do not establish binary identity across every section. |
| libfprint 1.94.9 and helpers | Applied the Meson changes to the pinned upstream archive, built the backend and linked the reader and matcher with the resulting SIGFM objects | The complete files `fp-client`, `exact` and `stream` matched r7 by SHA-256. The rebuilt shared library matched r7 in `.text`, `.rodata` and `.data`. Its complete file digest differs. The image retains the original pinned library. |
| First-login UI | Bootstrapped a headless ARM64 Phoc greeter over two separate copies of the r8 root filesystem | In both tested locales the greeter showed the expected initial label, masked input, reported a mismatch, allowed a fresh entry and confirmed the PIN with the real local broker. |
| Installed image | Installed the signed local application and PIN packages into a copy of the clean RC2 base and verified the files and links | Source manifest contains 94 original app payload entries plus a staged translation catalog. The resulting package database contains 1,203 entries. NetSurf is absent. Both filesystems passed offline checks. |

## Earlier image digests

| File | SHA-256 |
| --- | --- |
| Hardware-tested r7, compressed userdata | `a7048fcda76fc21d5892f584e0144cfb83f0ec6cb2568f237b37edaac7b0b481` |
| Earlier r8 candidate, raw userdata, 3,187,671,040 bytes | `6f7dc915be6bf592907edb51ebd28330e1ed7e14b98908b0ac00a2d1a536a683` |
| Earlier r8 candidate, gzip, 889,413,452 bytes | `fd724b60e66837666999f8f1aa4e4249497319979bb44363853ae7f1debe12e6` |

The r8 packages were staged from a clean Git clone with the checked r7 binary inputs. The original verified kernel remains in that image. Build from the [source recipes](BUILDING.md) to review those boundaries. See [distribution notes](NOTICES.md) before sharing binaries.

On the mounted r8 root, libintl and Python gettext returned the expected rear-camera label in both tested locales. The camera supervisor manifest and all six fingerprint runtime file digests matched their installed files.

One kernel build warning concerns the charger driver. In `smbchg_handle_aicl_done`, the negative return value is stored in `ilim`, while the warning prints an uninitialized `ret`. The reference kernel and this binary reproduction both retain that diagnostic bug. The hardware reference remains frozen for comparison.
