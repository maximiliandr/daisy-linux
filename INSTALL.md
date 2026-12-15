# Install and recover on the reference Daisy

This procedure was used to install r8 on the development handset, an unlocked Xiaomi Mi A2 Lite in **OEM fastboot, slot A**, with the verified 36 MiB lk2nd and a full backup of its boot partition. A factory-Android phone, a different slot or another sensor configuration needs a separate bring-up.

## Before writing

Use the serial shown for the intended phone in `fastboot devices`. From OEM fastboot, check the following values. Replace `$SERIAL` with that device's serial on each command.

```sh
fastboot -s "$SERIAL" getvar product
fastboot -s "$SERIAL" getvar unlocked
fastboot -s "$SERIAL" getvar current-slot
fastboot -s "$SERIAL" getvar partition-size:boot_a
fastboot -s "$SERIAL" getvar partition-size:userdata
```

The reference returned `daisy`, `yes`, `a`, a 64 MiB boot partition and a userdata size of `0xcc37fbe00`. Confirm that you can return to OEM fastboot using the phone's physical buttons before continuing. Save personal data and a full off-device copy of this phone's current `boot_a` and `userdata` from a trusted recovery environment. Record their sizes and SHA-256 and read them back to verify. You need sufficient free host storage for the existing userdata partition. **Flashing the Linux userdata image replaces the contents of userdata, including existing Android or Linux user data.**

## Prepare the release files

Verify the release checksums, decompress the userdata image and convert it to Android sparse format. These steps run on the host. For a build from this repository's image script the filenames are as follows.

```sh
gzip -t daisy.img.gz
gzip -dc daisy.img.gz > daisy.img
sha256sum -c SHA256SUMS
img2simg daisy.img daisy.sparse.img
simg2img daisy.sparse.img daisy.roundtrip.img
cmp daisy.img daisy.roundtrip.img
```

The separate release files `lk2nd-daisy-36m.img` and `lk2nd-daisy-36m.img.sha256` contain the second-stage loader and its checksum. Verify the download with `sha256sum -c lk2nd-daisy-36m.img.sha256`. The loader starts after Xiaomi's bootloader. The stock 32 MiB layout places the device tree inside the memory required by this kernel. The Daisy build moves it to 36 MiB. [Build recipe and reference checksum](BUILDING.md)

The loader file is 348,176 bytes. On the reference phone the full boot slot retained data following this prefix. The earlier saved **full boot_a** image is the recovery image. Writing a short loader image directly to the whole slot can discard that tail.

## Reference installation

On the reference Daisy, flash the verified sparse image to `userdata` from **Xiaomi OEM fastboot**. Wait for fastboot to report success for every chunk and return successfully.

```sh
fastboot -s "$SERIAL" -S 64M flash userdata daisy.sparse.img
```

* **Daisy with the verified 36 MiB loader already installed in slot A (r7 to r8).** Run `fastboot -s "$SERIAL" reboot` and wait for the first-boot PIN screen.
* **Reference Daisy upgrading from the older lk2nd.** Temporarily boot the matching loader with `fastboot -s "$SERIAL" boot lk2nd-daisy-36m.img`. Complete first login and reach the desktop before changing persistent boot data. The project replaced only the prefix in its saved full `boot_a`, verified that every following byte matched the backup, and compared the full on-device readback after writing. The saved slot and its digest are handset-specific. Other starting layouts require separate verification.

## Recovery and first boot

On a normal boot, lk2nd may briefly show the board name and loader version before the Nura splash. The 36 MiB loader uses the upstream screen behaviour. The lab's optional scrolling boot log required a separate build with `DEBUG_FBCON=1`. The r8 build omits that option, and its Linux boot entry uses `quiet splash` and `loglevel=2`. Installing the userdata image leaves the phone's separate Xiaomi `splash` partition in place.

If a RAM boot fails, return to OEM fastboot. If only userdata was written, restore this phone's saved userdata in its original format. If the persistent loader was also changed, restore its **entire original boot_a**. Verify the readback from recovery and reboot. Keep the saved partition bytes and their digests until personal data and the previous system have been checked. The project has verified saving the old boot slot and the upgraded slot readback. A complete return to factory Android remains untested.

On a clean Linux install the owner chooses a PIN on the phone. SSH is initially disabled. Check login, both cameras with pictures and video playback, fingerprint enrollment, accepted and rejected unlocks, PIN fallback, and a reboot before relying on a new image. Re-run those checks for each hardware variant.
