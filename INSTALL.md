# Install Daisy Linux R9 on a Xiaomi Mi A2 Lite

This is a clean install to internal storage. **Installing R9 erases the files, accounts and settings in `userdata`. Unlocking a factory phone also erases Android user data.** Copy anything you want to keep to another device and check that you can open it there before you begin.

| What is on the phone now? | Which instructions apply? |
| --- | --- |
| Linux with lk2nd already installed | [Start with an existing lk2nd](#start-with-an-existing-lk2nd). Check whether the installed loader matches the 36 MiB release file before deciding whether to update it. |
| Factory Android, locked or already unlocked | [Start with factory Android](#start-with-factory-android). This route combines the Daisy unlock procedure with upstream lk2nd instructions. An end-to-end install from factory Android and a return to stock still need a handset test. |

You can run the commands for either route on Windows or Linux with Android SDK Platform-Tools. The reference handset was a 4 GB / 64 GB Daisy with slot A active. If the active slot is B, the handset has 32 GB of storage or the partitions differ from the values below, stop before unlocking or writing. Those configurations have not been verified. [Handset test results](VERIFICATION.md)

The reference installation used Xiaomi OEM fastboot, an existing 36 MiB lk2nd development build with logs, and a 64 MiB sparse transfer limit. Only `userdata` was written. The separate release loader has the same SHA-256 as the R8 release loader. Never replace a known compatible development loader just to silence its logs.

Use stable power, a charged phone and a reliable USB data connection. Keep the image on the internal drive of the host. Never disconnect during a write. Large chunks can take longer to acknowledge than others.

## Prepare the files on the PC

Use **Windows PowerShell** or a **Linux shell**. Install Google's Android SDK Platform-Tools for your operating system and add the extracted `platform-tools` directory to your PATH. On Windows, if you extracted `platform-tools` inside your working directory, run `$env:Path = (Resolve-Path .\platform-tools).Path + ';' + $env:Path` in that PowerShell window. Check that `fastboot --version` and `adb version` run. Fastboot writes the image in Xiaomi FASTBOOT mode. ADB reads backups in recovery. If Windows does not list the phone in one of these modes, check the USB driver for that mode in Device Manager. [Google Platform-Tools downloads](https://developer.android.com/tools/releases/platform-tools) · [Windows USB drivers](https://developer.android.com/studio/run/oem-usb)

Download these files from **Assets** into a new private working directory and open your terminal there. Keep the same working directory throughout the guide.

| Download | Purpose |
| --- | --- |
| `daisy-phosh-7.3.11-r9-rc6.sparse.img` and its `.sha256` | Ready for fastboot on either OS. This is the Android sparse image used in the handset test. The separate `.img.gz` download contains the compressed raw disk image. |
| `lk2nd-daisy-36m.img` and its `.sha256` | The second-stage loader with the 36 MiB kernel layout needed by this build. Stock lk2nd 22.0 places the device tree inside the new kernel’s RAM range. |

**Windows PowerShell** — verify both downloads.

```powershell
$ErrorActionPreference = 'Stop'
foreach ($file in 'daisy-phosh-7.3.11-r9-rc6.sparse.img', 'lk2nd-daisy-36m.img') {
    $expected = ((Get-Content -LiteralPath "$file.sha256" -TotalCount 1) -split '\s+')[0]
    if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $expected) {
        throw "SHA-256 mismatch for $file"
    }
    "OK  $file"
}
```

**Linux** — verify the same files.

```sh
sha256sum -c daisy-phosh-7.3.11-r9-rc6.sparse.img.sha256
sha256sum -c lk2nd-daisy-36m.img.sha256
```

Continue when both files report `OK`. The loader is 348,176 bytes and the sparse image is 2,032,332,496 bytes.

## Identify the phone in Xiaomi fastboot

Power off the phone. Remove any bootable microSD card so the first-boot check uses internal storage. Hold **Volume Down** while powering on, starting with the button already pressed. Look for Xiaomi's **FASTBOOT** screen. A menu identifying itself as **lk2nd** is the second-stage bootloader's own fastboot interface. All `fastboot` commands in this guide run at the **Xiaomi** screen. [Daisy button sequence](https://twrp.me/xiaomi/xiaomimia2lite.html) · [lk2nd boot modes](https://github.com/msm8916-mainline/lk2nd/blob/22.0/README.md#usage)

Connect only the intended phone and run `fastboot devices`. Copy the serial from the first column. In **PowerShell**, set `$SERIAL = 'your-fastboot-serial'`. In **Linux**, set `SERIAL='your-fastboot-serial'`. The following fastboot commands work in both shells. Recheck the device and active slot whenever you return to Xiaomi fastboot.

```text
fastboot -s "$SERIAL" getvar product
fastboot -s "$SERIAL" getvar current-slot
fastboot -s "$SERIAL" getvar partition-size:boot_a
fastboot -s "$SERIAL" getvar partition-size:userdata
fastboot -s "$SERIAL" getvar unlocked
fastboot -s "$SERIAL" getvar battery-soc-ok
fastboot -s "$SERIAL" getvar max-download-size
```

Check for `battery-soc-ok: yes` and a download limit of at least 67,108,864 bytes. The reference returned `daisy`, slot `a`, a 64 MiB `boot_a` (`0x4000000`) and `userdata` of `0xcc37fbe00` bytes. A locked Android phone may report `unlocked: no` at this stage. An unexpected or unreadable value is a reason to stop before any write. Follow the branch for your phone next.

## Start with an existing lk2nd

1. [Prepare the files on the PC](#prepare-the-files-on-the-pc), [identify the phone in Xiaomi fastboot](#identify-the-phone-in-xiaomi-fastboot) and confirm `unlocked: yes`. [Save the current partitions](#save-the-current-partitions) before replacing the installed system.
2. [Check the installed loader](#check-the-installed-loader) using the verified backup of this phone’s slot A. Two loaders can both say `22.0` and still have different kernel layouts.
3. [Write the system image](#write-r9-to-internal-storage). If the loader matched, run `fastboot -s "$SERIAL" reboot` and [check the first boot](#check-the-first-boot). This route writes only `userdata`.
4. If the loader differed, [boot once from RAM](#boot-once-from-ram). After a successful login, [update the existing lk2nd](#update-an-existing-lk2nd) so the next boot uses the compatible loader.

## Start with factory Android

1. In Android, export personal files and app-specific backups while you can still unlock the screen. Keep a matching factory fastboot firmware package for the **Mi A2 Lite (daisy)** and record the installed Android build. Encrypted data from before a bootloader unlock cannot be recovered by the steps below.
2. [Prepare the release files](#prepare-the-files-on-the-pc) and [check the device in Xiaomi fastboot](#identify-the-phone-in-xiaomi-fastboot). If it already reports `unlocked: yes`, skip to step 4.
3. For a locked Daisy, return to Android, enable Developer options by tapping **Build number** seven times, then turn on **OEM unlocking**. Return to Xiaomi fastboot. **The following command authorizes a factory reset**. Run `fastboot -s "$SERIAL" oem unlock` only after verifying your personal backup. Follow any confirmation prompt on the phone, allow the reset to finish, then re-enter Xiaomi fastboot and confirm `unlocked: yes` and slot `a`. If unlocking is unavailable or refused, stop here. [Daisy-specific unlock procedure](https://github.com/pawelik001/daisy_xda_megathread/blob/master/README.md) · [Android unlock and data reset](https://source.android.com/docs/core/architecture/bootloader/locking_unlocking)
4. [Save the current partitions](#save-the-current-partitions), including the **original Android boot image**. [Write R9 to internal storage](#write-r9-to-internal-storage), then [boot once from RAM](#boot-once-from-ram). Android's boot slot is still intact at this checkpoint, but its user data has already been replaced.
5. Only after reaching the R9 desktop from internal storage, return to Xiaomi fastboot and recheck the device, unlock status and slot A. For a **first install over a confirmed factory Android boot slot**, the upstream method writes the second-stage loader to the active boot partition. On the slot A layout covered here, run `fastboot -s "$SERIAL" flash boot_a lk2nd-daisy-36m.img`. Wait for success, then run `fastboot -s "$SERIAL" reboot`. Verify that R9 starts again without a RAM boot command. Keep the saved Android slot for recovery. [Upstream loader installation](https://github.com/msm8916-mainline/lk2nd/blob/22.0/README.md#installation) · [Nura's Daisy bootloader notes](https://nura.eco/edge/2024/01/03/xiaomi-daisy-touchscreen/)

## Save the current partitions

Use a trusted recovery for **daisy** with root ADB access. For example, on an unlocked phone the Daisy TWRP instructions describe temporarily booting a model-specific recovery with `fastboot -s "$SERIAL" boot <recovery.img>`. Replace the placeholder with your verified recovery file. Keep the partitions read-only and unmount Data and internal storage before copying. A temporary recovery may be unable to decrypt Android files, which is why the personal export comes first. [TWRP for Daisy](https://twrp.me/xiaomi/xiaomimia2lite.html)

Run `adb devices` in recovery. In **PowerShell**, set `$RECOVERY_SERIAL = 'your-recovery-serial'`. In **Linux**, set `RECOVERY_SERIAL='your-recovery-serial'`. Use the serial **shown in recovery**. Allow about 55 GB for the full userdata backup on this handset, plus room for the boot slot and downloads. Use a filesystem that supports large files, such as NTFS or ext4.

```text
adb -s "$RECOVERY_SERIAL" shell id
adb -s "$RECOVERY_SERIAL" shell 'cd /dev/block/bootdevice/by-name && ls -l boot_a userdata'
adb -s "$RECOVERY_SERIAL" shell 'blockdev --getsize64 /dev/block/bootdevice/by-name/boot_a'
adb -s "$RECOVERY_SERIAL" shell 'blockdev --getsize64 /dev/block/bootdevice/by-name/userdata'
```

Continue only when the recovery shell reports root (`uid=0`) and both sizes match the Xiaomi fastboot results. Use fresh backup filenames in the private working directory. Both commands below write to local files of the indicated names. If a backup with either name already exists, keep it and choose a new working directory before starting.

**Windows PowerShell** — use Windows' `cmd.exe` for the two binary transfers so the raw bytes reach the files intact, including on Windows PowerShell 5.1.

```powershell
$env:DAISY_RECOVERY_SERIAL = $RECOVERY_SERIAL
cmd.exe /d /c 'adb -s "%DAISY_RECOVERY_SERIAL%" exec-out cat /dev/block/bootdevice/by-name/boot_a > boot_a.before.img'
if ($LASTEXITCODE -ne 0) { throw 'Boot backup failed' }
cmd.exe /d /c 'adb -s "%DAISY_RECOVERY_SERIAL%" exec-out cat /dev/block/bootdevice/by-name/userdata > userdata.before.img'
if ($LASTEXITCODE -ne 0) { throw 'Userdata backup failed' }
Get-Item boot_a.before.img, userdata.before.img | Select-Object Name, Length
'boot_a.before.img', 'userdata.before.img' | ForEach-Object {
    '{0}  {1}' -f (Get-FileHash -LiteralPath $_ -Algorithm SHA256).Hash.ToLowerInvariant(), $_
} | Set-Content -Encoding ascii before.sha256
Get-Content before.sha256
```

**Linux**

```sh
adb -s "$RECOVERY_SERIAL" exec-out cat /dev/block/bootdevice/by-name/boot_a > boot_a.before.img
adb -s "$RECOVERY_SERIAL" exec-out cat /dev/block/bootdevice/by-name/userdata > userdata.before.img
wc -c boot_a.before.img userdata.before.img
sha256sum boot_a.before.img userdata.before.img > before.sha256
cat before.sha256
```

On either OS, compare the PC file sizes with the two device sizes above. Compare each digest in `before.sha256` with its corresponding device digest from this command.

```text
adb -s "$RECOVERY_SERIAL" shell 'cd /dev/block/bootdevice/by-name && sha256sum boot_a userdata'
```

Keep these private backups on the PC. Return to Xiaomi fastboot and recheck the phone only after sizes and hashes match.

## Check the installed loader

For a phone already running lk2nd, compare the first **348,176 bytes** of the verified 64 MiB `boot_a.before.img` with the release loader. A read error or unexpected size means the check failed.

**Windows PowerShell** — keep this function in the same terminal for the optional loader update.

```powershell
function Get-DaisyBootParts($path) {
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead((Resolve-Path -LiteralPath $path).Path))
    try {
        if ($reader.BaseStream.Length -ne 64MB) { throw 'Unexpected boot slot size' }
        $prefix = [IO.MemoryStream]::new($reader.ReadBytes(348176))
        try { $head = (Get-FileHash -InputStream $prefix -Algorithm SHA256).Hash }
        finally { $prefix.Dispose() }
        $tail = (Get-FileHash -InputStream $reader.BaseStream -Algorithm SHA256).Hash
        [pscustomobject]@{ Loader = $head; Tail = $tail }
    } finally { $reader.Dispose() }
}
$original = Get-DaisyBootParts 'boot_a.before.img'
$loaderHash = (Get-FileHash -LiteralPath 'lk2nd-daisy-36m.img' -Algorithm SHA256).Hash
$original.Loader -eq $loaderHash
```

`True` means the loader matches. `False` means it differs.

**Linux**

```sh
cmp -n 348176 boot_a.before.img lk2nd-daisy-36m.img
```

Exit status 0 means the loader matches, 1 means it differs, and a higher value means an error. Continue with the matching branch under [Start with an existing lk2nd](#start-with-an-existing-lk2nd).

## Write R9 to internal storage

**This is the step that overwrites `userdata` for both routes.** From Xiaomi fastboot on the verified unlocked handset, run the following command and wait for every chunk to succeed. The reference installation wrote 31 chunks using the 64 MiB transfer limit below. On failure, stay in fastboot and keep the original boot slot intact.

```text
fastboot -s "$SERIAL" -S 64M flash userdata daisy-phosh-7.3.11-r9-rc6.sparse.img
```

Continue with the reboot or RAM-boot step in the branch you chose.

## Boot once from RAM

From Xiaomi fastboot, run `fastboot -s "$SERIAL" boot lk2nd-daisy-36m.img`. This runs the loader for one boot. Leave the bootable microSD out, choose a PIN on the phone and confirm that the R9 desktop opens. If boot stalls, return to Xiaomi fastboot and use [Recovery](#recovery). Make a permanent change only after a successful RAM boot.

## Update an existing lk2nd

The reference phone had other data after lk2nd in its 64 MiB boot slot. Flashing a short image directly over an **existing lk2nd** slot can lose those bytes. After the RAM test, prepare a full replacement on the PC using this phone's verified backup. Keep the original file for recovery.

**Windows PowerShell** — use the verified backup and the function from [Check the installed loader](#check-the-installed-loader).

```powershell
$savedHash = ((Get-Content before.sha256 -TotalCount 1) -split '\s+')[0]
if ((Get-FileHash boot_a.before.img -Algorithm SHA256).Hash -ne $savedHash) { throw 'Boot backup changed' }
$loader = [IO.File]::ReadAllBytes((Resolve-Path lk2nd-daisy-36m.img).Path)
$replacement = Join-Path (Get-Location).Path 'boot_a.r9.img'
[IO.File]::Copy((Resolve-Path boot_a.before.img).Path, $replacement, $false)
$stream = [IO.File]::OpenWrite($replacement)
try { $stream.Write($loader, 0, $loader.Length) } finally { $stream.Dispose() }
$patched = Get-DaisyBootParts $replacement
if ($patched.Loader -ne $loaderHash -or $patched.Tail -ne $original.Tail) { throw 'Boot slot comparison failed' }
Get-FileHash -LiteralPath $replacement -Algorithm SHA256
```

**Linux**

```sh
sha256sum -c before.sha256
test ! -e boot_a.r9.img && test ! -L boot_a.r9.img || exit 1
cp boot_a.before.img boot_a.r9.img || exit 1
dd if=lk2nd-daisy-36m.img of=boot_a.r9.img conv=notrunc status=none
cmp -n 348176 lk2nd-daisy-36m.img boot_a.r9.img
cmp -i 348176 boot_a.before.img boot_a.r9.img
wc -c boot_a.r9.img
sha256sum boot_a.r9.img
```

Continue only after the new loader prefix and original tail both verify and the file is 67,108,864 bytes. In Xiaomi fastboot recheck the device, unlock status and slot A, then run `fastboot -s "$SERIAL" flash boot_a boot_a.r9.img`. After success, temporarily boot recovery again and compute the SHA-256 of the entire on-device `boot_a`. Compare it with the PC digest printed above. Reboot normally only when they match. The R8 loader test verified a complete slot readback and the saved tail. The R9-rc6 installation kept the existing compatible logging variant in place. [Verification](VERIFICATION.md)

## Check the first boot

A clean R9 installation opens the PIN setup screen. Choose the PIN on the phone. A normal reboot after setup should return to the lock screen and accept that PIN. SSH starts disabled. Check pictures and video from both cameras, playback, fingerprint enrollment, accepted and rejected unlocks, and PIN fallback.

During normal startup, lk2nd can briefly show the board name and loader version before the Nura splash. The separate R9 release loader omits the optional scrolling framebuffer log, and Linux starts with `quiet splash` and `loglevel=2`. The installation leaves Xiaomi's separate splash partition in place.

Open **Console** from the app grid. Run `cat /etc/daisy-build` and check for `Daisy Linux R9-rc6`. Run `uname -r` and check for `7.3.11-msm8953-daisy-rc1`. Use `df -h /` to inspect the expanded root filesystem. Switch to Settings, return to Console and check that existing text is still readable and the cursor responds to typing. The desktop account is `user`.

## Lock-screen wallpaper

If the lock-screen background is missing, open **Console** as `user` and select the wallpaper that ships with the image. This setting applies only to that user's lock screen.

```sh
gsettings set org.gnome.desktop.screensaver picture-uri 'file:///usr/share/wallpapers/postmarketos/contents/images/2000x2000.png'
```

## Recovery

If a RAM boot failed, power off and use **Volume Down + Power** to return to Xiaomi fastboot. If only `userdata` was changed, restore it from this phone's original raw backup in a trusted recovery with Data unmounted. If the loader was written too, restore the **entire original** `boot_a.before.img` to slot A. Check both raw partition sizes and SHA-256 against `before.sha256` after restoring and before rebooting.

On 11 November 2026 this handset moved from Android to the stock Nura v26.06 Phosh build using Xiaomi fastboot. The system was written to `userdata` and lk2nd 22.0-r0 to `boot_a`. The owner reached the desktop and used the touchscreen. The later R8 and R9 tests began with a working Linux installation and an existing loader in slot A.

For a factory Android phone, the raw copies restore the state **at backup time**, which may be after the unlock reset. If a stock reinstall is needed, use the factory package matching this exact Daisy and restore your personal export after Android boots. Keep the bootloader unlocked while custom partitions are installed. The earlier loader test verified the original boot backup and a full upgraded slot readback. A complete stock Android restore has not been tested.
