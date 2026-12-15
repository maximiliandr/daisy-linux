# Install Daisy Linux r8 on a Xiaomi Mi A2 Lite

This is a clean install to internal storage. **Installing r8 erases the files, accounts and settings in `userdata`. Unlocking a factory phone also erases Android user data.** Copy anything you want to keep to another device and check that you can open it there before you begin.

| What is on the phone now? | Which instructions apply? |
| --- | --- |
| Daisy Linux or Nura with lk2nd | [Start with an existing lk2nd](#start-with-an-existing-lk2nd). The r7 → r8 install was tested on a 4 GB / 64 GB Daisy with the project's 36 MiB loader in slot A. |
| Factory Android, locked or already unlocked | [Start with factory Android](#start-with-factory-android). This route combines the Daisy unlock procedure with upstream lk2nd instructions. An end-to-end install from factory Android and a return to stock still need a handset test. |

Both routes use a Linux PC and the same release files. The commands below cover the reference layout in slot A. If the active slot is B, the handset has 32 GB of storage or the partitions differ from the values below, stop before unlocking or writing. Those configurations have not been verified. [Handset test results](VERIFICATION.md)

## Prepare the files on the PC

On Ubuntu, the host packages are `fastboot`, `adb`, `android-sdk-libsparse-utils`, `gzip`, `coreutils` and `diffutils`. Use a Linux terminal. Allow 12 GB for the image conversion, plus separate space for phone backups. From the GitHub release's **Assets**, download these four files into a new directory and open a terminal there.

- `daisy-phosh-7.3.9-rc2-r8-bilingual.img.gz` and `daisy-phosh-7.3.9-rc2-r8-bilingual.img.gz.sha256` contain the compressed system image and its checksum.
- `lk2nd-daisy-36m.img` and `lk2nd-daisy-36m.img.sha256` contain the second-stage loader and its checksum. Linux 7.3.9 needs its 36 MiB kernel layout. The stock lk2nd 22.0 layout overlaps the kernel at 32 MiB. [Loader build](BUILDING.md)

Run these commands in order. Continue only if each succeeds, the checksum checks print `OK` and the final comparison exits without output.

```sh
sha256sum -c daisy-phosh-7.3.9-rc2-r8-bilingual.img.gz.sha256
sha256sum -c lk2nd-daisy-36m.img.sha256
gzip -dc daisy-phosh-7.3.9-rc2-r8-bilingual.img.gz > daisy.img
printf '%s  %s\n' 6f7dc915be6bf592907edb51ebd28330e1ed7e14b98908b0ac00a2d1a536a683 daisy.img | sha256sum -c -
img2simg daisy.img daisy.sparse.img
simg2img daisy.sparse.img daisy.roundtrip.img
cmp daisy.img daisy.roundtrip.img
```

## Identify the phone in Xiaomi fastboot

Power off the phone. Remove any bootable microSD card so the first-boot check uses internal storage. Hold **Volume Down** while powering on, starting with the button already pressed. Look for Xiaomi's **FASTBOOT** screen. A menu identifying itself as **lk2nd** is the second-stage bootloader's own fastboot interface. All `fastboot` commands in this guide run at the **Xiaomi** screen. [Daisy button sequence](https://twrp.me/xiaomi/xiaomimia2lite.html) · [lk2nd boot modes](https://github.com/msm8916-mainline/lk2nd/blob/22.0/README.md#usage)

Connect only the intended phone and run `fastboot devices`. Copy its serial from the first column into the assignment below. Use the same terminal for the remaining commands. Recheck the device and active slot whenever you return to Xiaomi fastboot.

```sh
SERIAL='replace-with-your-fastboot-serial'
fastboot -s "$SERIAL" getvar product
fastboot -s "$SERIAL" getvar current-slot
fastboot -s "$SERIAL" getvar partition-size:boot_a
fastboot -s "$SERIAL" getvar partition-size:userdata
fastboot -s "$SERIAL" getvar unlocked
```

The reference returned `daisy`, slot `a`, a 64 MiB `boot_a` (`0x4000000`) and `userdata` of `0xcc37fbe00` bytes. A locked Android phone may report `unlocked: no` at this stage. An unexpected or unreadable value is a reason to stop before any write. Follow the branch for your phone next.

## Start with an existing lk2nd

1. [Prepare the files on the PC](#prepare-the-files-on-the-pc), [identify the phone in Xiaomi fastboot](#identify-the-phone-in-xiaomi-fastboot) and confirm `unlocked: yes`. [Save the current partitions](#save-the-current-partitions) before replacing the installed system.
2. On the PC, compare the start of **your own full slot backup** with the verified release loader. Run `cmp -n 348176 boot_a.before.img lk2nd-daisy-36m.img`. A successful, silent comparison identifies the required loader. The version number `22.0` alone is insufficient. If either file cannot be read, stop here.
3. [Write r8 to internal storage](#write-r8-to-internal-storage). If the prefix matched, run `fastboot -s "$SERIAL" reboot` from Xiaomi fastboot, then [check the first boot](#check-the-first-boot). This route leaves the boot slot as it is.
4. If the backup was verified and `cmp` reported differing bytes, [boot once from RAM](#boot-once-from-ram). After a successful login, use [Update an existing lk2nd](#update-an-existing-lk2nd) to keep the new loader across reboots.

## Start with factory Android

1. In Android, export personal files and app-specific backups while you can still unlock the screen. Keep a matching factory fastboot firmware package for the **Mi A2 Lite (daisy)** and record the installed Android build. Encrypted data from before a bootloader unlock cannot be recovered by the steps below.
2. [Prepare the release files](#prepare-the-files-on-the-pc) and [check the device in Xiaomi fastboot](#identify-the-phone-in-xiaomi-fastboot). If it already reports `unlocked: yes`, skip to step 4.
3. For a locked Daisy, return to Android, enable Developer options by tapping **Build number** seven times, then turn on **OEM unlocking**. Return to Xiaomi fastboot. **The following command authorizes a factory reset**. Run `fastboot -s "$SERIAL" oem unlock` only after verifying your personal backup. Follow any confirmation prompt on the phone, allow the reset to finish, then re-enter Xiaomi fastboot and confirm `unlocked: yes` and slot `a`. If unlocking is unavailable or refused, stop here. [Daisy-specific unlock procedure](https://github.com/pawelik001/daisy_xda_megathread/blob/master/README.md) · [Android unlock and data reset](https://source.android.com/docs/core/architecture/bootloader/locking_unlocking)
4. [Save the current partitions](#save-the-current-partitions), including the **original Android boot image**. [Write r8 to internal storage](#write-r8-to-internal-storage), then [boot once from RAM](#boot-once-from-ram). Android's boot slot is still intact at this checkpoint, but its user data has already been replaced.
5. Only after reaching the r8 desktop from internal storage, return to Xiaomi fastboot and recheck the device, unlock status and slot A. For a **first install over a confirmed factory Android boot slot**, the upstream method writes the second-stage loader to the active boot partition. On the slot A layout covered here, run `fastboot -s "$SERIAL" flash boot_a lk2nd-daisy-36m.img`. Wait for success, then run `fastboot -s "$SERIAL" reboot`. Verify that r8 starts again without a RAM boot command. Keep the saved Android slot for recovery. [Upstream loader installation](https://github.com/msm8916-mainline/lk2nd/blob/22.0/README.md#installation) · [Nura's Daisy bootloader notes](https://nura.eco/edge/2024/01/03/xiaomi-daisy-touchscreen/)

## Save the current partitions

Use a trusted recovery for **daisy** with root ADB access. For example, on an unlocked phone the Daisy TWRP instructions describe temporarily booting a model-specific recovery with `fastboot -s "$SERIAL" boot <recovery.img>`. Replace the placeholder with your verified recovery file. Keep the partitions read-only and unmount Data and internal storage before copying. A temporary recovery may be unable to decrypt Android files, which is why the personal export comes first. [TWRP for Daisy](https://twrp.me/xiaomi/xiaomimia2lite.html)

In the same Linux terminal, run `adb devices`, identify the phone again and set `RECOVERY_SERIAL` to the serial **shown in recovery**. Save the raw partitions to a private directory on the PC. The full userdata copy on the reference handset needs about 55 GB. These examples use the by-name links in Android recovery. Confirm they exist and compare their byte sizes with the Xiaomi fastboot results.

```sh
RECOVERY_SERIAL='replace-with-your-recovery-serial'
adb -s "$RECOVERY_SERIAL" shell id
adb -s "$RECOVERY_SERIAL" shell 'cd /dev/block/bootdevice/by-name && ls -l boot_a userdata'
adb -s "$RECOVERY_SERIAL" shell 'blockdev --getsize64 /dev/block/bootdevice/by-name/boot_a'
adb -s "$RECOVERY_SERIAL" shell 'blockdev --getsize64 /dev/block/bootdevice/by-name/userdata'
adb -s "$RECOVERY_SERIAL" exec-out cat /dev/block/bootdevice/by-name/boot_a > boot_a.before.img
adb -s "$RECOVERY_SERIAL" exec-out cat /dev/block/bootdevice/by-name/userdata > userdata.before.img
wc -c boot_a.before.img userdata.before.img
sha256sum boot_a.before.img userdata.before.img > before.sha256
adb -s "$RECOVERY_SERIAL" shell 'cd /dev/block/bootdevice/by-name && sha256sum boot_a userdata'
cat before.sha256
```

The shell must report root (`uid=0`). Check both PC file sizes and match both PC digests to their device digests, in the same order. Keep the files on the PC with enough space on a filesystem that supports large files. Return to Xiaomi fastboot and recheck the phone. Keep private backups out of public release directories.

## Write r8 to internal storage

**This is the step that overwrites `userdata` for both routes.** From Xiaomi fastboot on the verified unlocked handset, run the following command and wait for every chunk to succeed. The reference installation wrote 33 chunks. On failure, stay in fastboot and keep the original boot slot intact.

```sh
fastboot -s "$SERIAL" -S 64M flash userdata daisy.sparse.img
```

Continue with the reboot or RAM-boot step in the branch you chose.

## Boot once from RAM

From Xiaomi fastboot, run `fastboot -s "$SERIAL" boot lk2nd-daisy-36m.img`. This runs the loader for one boot. Leave the bootable microSD out, choose a PIN on the phone and confirm that the r8 desktop opens. If boot stalls, return to Xiaomi fastboot and use [Recovery](#recovery). Make a permanent change only after a successful RAM boot.

## Update an existing lk2nd

The reference phone had other data after lk2nd in its 64 MiB boot slot. Flashing a short image directly over an **existing lk2nd** slot can lose those bytes. After the RAM test, prepare a full replacement on the PC using this phone's verified backup. Keep the original file for recovery.

```sh
sha256sum -c before.sha256
cp boot_a.before.img boot_a.r8.img
dd if=lk2nd-daisy-36m.img of=boot_a.r8.img conv=notrunc status=none
cmp -n 348176 lk2nd-daisy-36m.img boot_a.r8.img
cmp -i 348176 boot_a.before.img boot_a.r8.img
wc -c boot_a.r8.img
```

Both comparisons must succeed and the resulting file must be 67,108,864 bytes. In Xiaomi fastboot recheck the device, unlock status and slot A, then run `fastboot -s "$SERIAL" flash boot_a boot_a.r8.img`. After success, temporarily boot recovery again and compute the SHA-256 of the entire on-device `boot_a`. Compare it with `sha256sum boot_a.r8.img` on the PC. Reboot normally only when they match. On the development phone the full slot readback matched and the saved tail was intact. [Verification](VERIFICATION.md)

## Check the first boot

A clean r8 installation opens the PIN setup screen. Choose the PIN on the phone. A normal reboot after setup should return to the lock screen and accept that PIN. SSH starts disabled. Check pictures and video from both cameras, playback, fingerprint enrollment, accepted and rejected unlocks, and PIN fallback.

During normal startup, lk2nd can briefly show the board name and loader version before the Nura splash. The r8 loader omits the optional scrolling framebuffer log, and Linux starts with `quiet splash` and `loglevel=2`. The installation leaves Xiaomi's separate splash partition in place.

## Recovery

If a RAM boot failed, power off and use **Volume Down + Power** to return to Xiaomi fastboot. If only `userdata` was changed, restore it from this phone's original raw backup in a trusted recovery with Data unmounted. If the loader was written too, restore the **entire original** `boot_a.before.img` to slot A. Check both raw partition sizes and SHA-256 against `before.sha256` after restoring and before rebooting.

On 11 November 2026 this handset moved from Android to the stock Nura v26.06 Phosh build using Xiaomi fastboot. The system was written to `userdata` and lk2nd 22.0-r0 to `boot_a`. The owner reached the desktop and used the touchscreen. The later r8 test began with Linux already installed in slot A.

For a factory Android phone, the raw copies restore the state **at backup time**, which may be after the unlock reset. If a stock reinstall is needed, use the factory package matching this exact Daisy and restore your personal export after Android boots. Keep the bootloader unlocked while custom partitions are installed. The project verified the original boot backup and the full upgraded slot readback on its Linux handset. A complete stock Android restore has not been tested.
