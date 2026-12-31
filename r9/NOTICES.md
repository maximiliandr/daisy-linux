# R9 firmware and factory data

This inventory covers the tested **Daisy Linux R9-rc6** disk image. It distinguishes installed firmware, settings compiled into Linux drivers and calibration read from the handset. The links below identify the inputs. The [project license map](../LICENSE.md), [earlier component notices](../NOTICES.md) and individual file notices still apply.

## Qualcomm firmware inherited from Nura

The same 47 paths and SHA-256 digests were verified in the [original Nura v26.06 Phosh image for MSM8953](https://images.nura.eco/bpo/v26.06/qcom-msm8953/phosh/20261106-0658/20261106-0658-nura-v26.06-phosh-qcom-msm8953.img.xz), R8 rootfs1 and R9-rc6. The Nura archive is dated `20261106-0658`. Its compressed SHA-256 is `715668b40b0f9ba1294dd3ee3ae7df19874b8998bd7fd8ee5899dba497df8fa9`.

| Installed package and file list | Contents under `/usr/lib/firmware/` |
| --- | --- |
| [firmware-qcom-msm8953 4-r0](firmware-qcom-msm8953.tsv) | 44 files. There are 18 pairs of GPU files for different device variants, three Motorola WLAN NV tables, two ath10k QCA9379 files, two files under `qca/` and one Lenovo TAS5728M file. The latter is unrelated to Daisy microphone processing. |
| [firmware-qcom-adreno-a530 20260110-r1](firmware-qcom-adreno-a530.tsv) | Three files under `qcom/`, named `a530_pfp.fw`, `a530_pm4.fw` and `a530v3_gpmu.fw2`. All three also match linux-firmware tag `20260110`. |

The [Nura MSM8953 recipe](https://gitlab.nura.eco/nura/pmaports/-/blob/5c69b0b1e690f44f3f231700180f4253c3e4b64b/device/community/firmware-qcom-msm8953/APKBUILD) collects several sources. Its [Daisy GPU input](https://github.com/alikates/firmware-xiaomi-daisy/tree/9ae200b57743088f83a6f2b02a6b7ce4596a77d6) concerns the `a506_zap.b02` and `a506_zap.mdt` pair under `qcom/msm8953/xiaomi/daisy/`. Package membership alone does not show which files Daisy uses at runtime.

For the three Adreno files see [WHENCE](https://gitlab.com/kernel-firmware/linux-firmware/-/blob/20260110/WHENCE), [LICENSE.qcom](https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware.git/+/refs/tags/20260110/LICENSE.qcom) and [qcom/NOTICE.txt](https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware.git/+/refs/tags/20260110/qcom/NOTICE.txt). The [APK inventory](packages.lock.tsv) reports `-dirty` for both package commits and labels the MSM8953 package `proprietary`. The Adreno references do not establish redistribution terms for the separate 44-file package.

## Camera tables compiled into drivers

The two rear sensor drivers use register programs from Xiaomi's Mi A2 Lite Android 10 image `V11.0.21.0.QDLMIXM`. The factory archive was `daisy_global_images_V11.0.21.0.QDLMIXM_20210630.0000.00_10.0_5cab9352ea.tgz`, SHA-256 `6a8398a0d14b74674b8b3439e6cba521658fad7e025d1caa0d93fde4d8c91007`. The three libraries below are from `/vendor/lib/`.

| Factory library | SHA-256 |
| --- | --- |
| `libmmcamera_sakura_imx486_ofilm.so` | `1390a6996c34411c9cb3d44995f7829d0a394c21a4a1deee066090544969d15c` |
| `libmmcamera_sakura_s5k5e8_ofilm.so` | `6e00d02aad31d81ef0ae39339afbefe426b473650f185ed04166580e7a4a0da1` |
| `libmmcamera_sakura_s5k5e8_sunny.so` | `280142f1137967a11e4a248e33491feb8c3bd1eaa3c399e223984d03eeacf064` |

- **Main rear IMX486.** The [register map](../kernel/imx486/README.md) lists all five tables. `dual-mode.ko` contains the two initialization sequences, full resolution, preview and 60 fps. `baseline.ko` uses the initialization sequences and preview. The sensor's 60 fps table does not enable 1080p60 recording.
- **Secondary rear S5K5E8.** `daisy_depth.ko` contains four sequences common to the Ofilm and Sunny libraries. Their byte offsets and entry counts are `0x5e04` (39), `0x41ef8` (60 for 1296 × 972), `0x2490` (3) and `0x27a0` (1). Neither rear driver loads these Android libraries at runtime.
- **Front OV5675.** The two 150-entry mode tables and six MIPI entries in `ov5675.ko` match Linux 7.3.11, `drivers/media/i2c/ov5675.c`. The ISP uses separate settings.
- **Hardware image processing.** The [VFE driver](camera/components/isp/kernel/daisy_camera_vfe.c) uses 24 tuning points and two 65-point gamma curves. These match the build's `tone.h`. Its source notes identify QDLMIXM IMX486 Ofilm and OV5675 tuning with a local rear blue adjustment. Front and secondary rear processing share the OV curve. The original tuning library names and hashes have not been independently verified.

## Goodix fingerprint profiles

Two 268-byte GF3258DN2 hardware configuration blocks are compiled into the R9-rc6 modules. They come from `modem/image/goodixfp.b03` in Xiaomi Daisy Oreo `V9.6.11.0.ODLMIFF`, identified by this [archived firmware revision](https://github.com/ROM-Dump/xiaomi_daisy_sprout_dump/blob/189bf3077fd6df00f226c1eef757e9156b824d04/README.md). The segment is 705,676 bytes, SHA-256 `ec9eaca66d5c8a2bc75698e515859be318ba7655f3774b7e6289a84e7f8fc2c9`.

| Use | Segment offset | Module | Build input check |
| --- | --- | --- | --- |
| IMAGE capture | `0x3b398` | `daisy_goodix_live.ko` | [Capture generator](../fingerprint/driver/profile.py) |
| FDT-down contact detection | `0x3af78` | `daisy_goodix_contact.ko` | [Wake generator](../fingerprint/driver-wake/profile.py) |

Both blocks were checked in the image. They configure the sensor. The drivers apply per-sensor calibration in memory. Users enroll their own fingerprints after installation. The [source instructions](../fingerprint/driver/README.md) keep the original segment, generated headers and compiled modules outside the source tree. The disk image contains the compiled profile bytes, so the source license alone does not settle the terms for those bytes.

## Upper microphone with EANS

The image supplies [the profile selector](apps/overlay/usr/libexec/daisy-microphone/select-profile) and alternate `q6adm.ko` and `snd-soc-apq8016-sbc.ko` Linux modules. When the user selects EANS, the selector looks under the mounted `vendor_a` or `vendor_b` partition for `etc/acdbdata/MTP/MTP_Handset_cal.acdb`. It accepts a single matching calibration file of 345,396 bytes with SHA-256 `52d4635f4e068b2e3d8c0c33a99ee4d106b4537d2541399d6087123ad5778518`.

The selector generates `/usr/lib/firmware/daisy-mic-r8/top-eans-v1.bin` on that handset. This 256-byte packet configures gain, high-pass filtering and EANS at 48 kHz with the multiband compressor disabled. Its SHA-256 is `adf3f2fbd669b722f71a0d514c4fc3a7d170746d5335475d635eca416ce29ae9`. Neither the ACDB database nor the generated packet ships in the clean system image. The lower microphone remains the default.

## Scope

The [installed module checksums](external/installed.sha256) cover all 14 external modules. The [portable recipe](external/README.md) covers ten. The two Goodix profiles, VFE tuning header and secondary camera tables require separate inputs. See [build status](../BUILDING.md) for the remaining limitations and [release notes](../RELEASE.md) for contributor credits.
