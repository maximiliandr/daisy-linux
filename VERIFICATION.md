# R9-rc6 verification

**31 December 2026 · Xiaomi Mi A2 Lite (daisy) · 4 GB / 64 GB · slot A.** This report distinguishes results on a handset from checks on files. The build identifier in the filesystem is `Daisy Linux R9-rc6`.

## On the reference handset

The unlocked Xiaomi bootloader acknowledged 31 transfers to `userdata` and a reboot. USB networking responded after restart. An initial connection to TCP port 22 was refused, consistent with SSH being off by default. The test retained the existing 36 MiB lk2nd development loader with logging in slot A. The release loader below matches the separate R8 loader by SHA-256.

The owner completed first login and a manual check. The screen dimmed during fingerprint enrollment. After the manual check, USB-only lab access and automatic login were configured on the test handset. The following results come from that installation. The downloadable image has none of those lab settings.

- The handset reported `Daisy Linux R9-rc6`. The six rc6-specific files and 160 checks of inherited components matched the reference. The running kernel and its configuration matched. The expanded ext4 filesystem was writable. No eMMC error counters or ext4 errors were observed during the checks. The earlier suspend issue remains open.
- Console had the Cairo renderer selected. Phoc and Phosh retained OpenGL. The boot log contained an early Goodix touchscreen read error and two failed requests for `a530_pm4.fw`. Touch input and the compositor were active. No GPU hang was observed during these checks.
- The AK09918 sensor identity, scale and mount matrix matched. The app interfaces supplied 21 magnetic field samples at 10 Hz, 21 acceleration samples and 201 gyro samples at about 100 Hz. This checks the data path. Absolute heading accuracy needs a separate calibration and a reference.
- The default microphone supplied 87,093 samples without clipping in a short capture. The torch driver acknowledged levels 1 and 5 and returned to off. These results do not measure speech quality or light output.

## Portrait video on rc6

The tests used the installed app on a real phone. Each completed MP4 below decoded through the end of its H.264 video and AAC audio. The repeated frame count is included in the output total.

| Rear ISP mode | Output frames | Dropped before encoding | Repeated in output |
|---|---:|---:|---:|
| 1080p30, first run | 166 | 65 | 63 |
| 1080p30, second completed run | 170 | 4 | 4 |
| 1080p30, same session as the next row | 170 | 2 | 2 |
| 720p30 | 160 | 0 | 0 |
| 720p30, earlier run | 154 | 0 | 0 |
| 720p60 | 325 | 0 | 0 |

In the paired test, output positions 13 and 14 (zero-based) repeated position 12. The image lasted 100 ms from 0.400 to 0.500 s. The camera reported no capture gaps during these completed runs. The 1080p writer ran short of free buffers while feeding the encoder. The cause of the variable throughput is still under investigation. An interrupted mode switch did not produce a clip and is excluded. For the first 1080p30 and first 720p30 runs, only the test reports remain. The results cover short clips on one phone.

### Focus and frame timing

The owner observed focus hunting in video. The app samples the commanded lens position and a count of completed autofocus decisions. A scan may move the lens and then abort without changing that count. The observations below span the first recording status through the saved-file status, including finalization. They do not show the exact moment of each lens movement.

| Rear ISP run | Lens command, start → end | New completed focus decisions | Repeated frames |
|---|---|---:|---:|
| 1080p30, first | 278 → 278 | 0 | 63 |
| 1080p30, second | 393 → 278 | 1 | 4 |
| 1080p30, paired | 262 → 393 | 0 | 2 |
| 720p30, paired | 393 → 393 | 0 | 0 |
| 720p60 | 262 → 328 | 1 | 0 |

In the paired 1080p30 clip the recorder spent about 500.5 ms writing the first three fresh frames to the encoder input. The drop counter already read two by the third write. At 30 fps, the 12 input buffers cover about 400 ms of frames. At 720p30 the first three writes took about 386.8 ms and the app had 18 buffers. This explains why startup buffering is worth testing. The two runs do not isolate the effects of resolution, rotation or autofocus. Per-frame timing was unavailable for the run with 63 repeats.

## Downloads

| File | Bytes | SHA-256 |
|---|---:|---|
| `daisy-phosh-7.3.11-r9-rc6.sparse.img` | 2,032,332,496 | `c7b98bebe4232cabb2f119e6211dbccb080ecfefbe60206b9df90559098beb4c` |
| `daisy-phosh-7.3.11-r9-rc6.img.gz` | 806,731,689 | `2c35a3677d59626a5065fee3c91e035c345c9a7187d3d4117de736ce1e849784` |
| `lk2nd-daisy-36m.img` | 348,176 | `fe25dae20a4a8d25da19d2d4470351828d1cd885e07d4483ae7090a1e23609b0` |

Download all three files and their matching `.sha256` files into one directory to run the complete [offline check](r9/verify_assets.py). It requires Python 3.11 or later and does not contact a device or write an image.

```sh
python3 -I -B r9/verify_assets.py /path/to/downloads
```

The two system images expanded to the same 3,187,671,040 bytes, compared directly. SHA-256 of the uncompressed image is `890ac64a007bc3a3487d716d17dfb7910d23cfa0f57b6fa4f18676933b3fde7b`. These checks detect mismatched downloads. Verify the source of the files and the checksums as well.

## Filesystem and packages

- The build checks matched 82 modules in the initramfs against the boot inputs and counted 925 in-tree modules and 14 external modules. The kernel release string is `7.3.11-msm8953-daisy-rc1`. Ext4 growth checks passed on offline targets of 21,474,836,480 and 54,819,536,384 bytes. The smaller target does not establish support on a 32 GB handset.
- The [inventory](r9/packages.lock.tsv) contains 1,203 installed APK packages. The 31 December check matched the installed versions of 1,198 packages against four signed package indexes. Four local Daisy packages and the custom kernel differ from the indexed package set. The upgrade simulation proposed no upgrades.
- The Alpine security database check matched 177 of 654 package origins to entries and performed 929 version comparisons. No checked version fell below the corresponding fixed version. This covers only the available entries and version data. It cannot establish the security of custom code, firmware or local file overrides.
- The [Phoc transformation](r9/desktop/README.md) reproduced the exact rc6 executable from the rc5 file. The installed version in the package database is unchanged.

## Further tests

For independent verification, follow [Installation and recovery](INSTALL.md). Switch from Console to Settings and back, inspect text and cursor motion, and check microphone selection after reboot, torch state after sleep and PIN fallback. Further rc6 coverage should include extended video in both orientations, the front camera and the separate quiet loader. Keep USB OTG disconnected during sleep checks. The 32 GB variant, slot B, direct installation of R9 from stock Android and restoration to stock have no R9 hardware results here.

See [earlier R8 tests](https://github.com/maximiliandr/daisy-linux/blob/f4eba61cf06f2d9899e1a0431823daa59aab5cf5/VERIFICATION.md) and [R9 known issues](RELEASE.md#known-issues).
