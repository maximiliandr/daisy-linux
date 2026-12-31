# Daisy Linux R9-rc6 apps and desktop changes

This directory contains the user interface changes for Xiaomi Mi A2 Lite. The 40 text files under [overlay](overlay/) match the installed paths and contents in `daisy-phosh-7.3.11-r9-rc6.sparse.img` (SHA-256 `c7b98bebe4232cabb2f119e6211dbccb080ecfefbe60206b9df90559098beb4c`). [The manifest](overlay-modes.tsv) gives the permissions and SHA-256 of each file. Restore the listed modes when staging as root in the image. Preserve line endings.

Build against the [Daisy source baseline](https://github.com/maximiliandr/daisy-linux/tree/f4eba61cf06f2d9899e1a0431823daa59aab5cf5) with the R9 kernel, modules and packaging changes. The overlay supplies selected files. It relies on the remaining system services, packages, device rules and module build steps. Copying it to a running R8 installation can break hardware access or login.

## Compass

[Daisy Compass](overlay/usr/lib/daisy-compass/) reads the AK09918 and LSM6DSL through two local services. The field reader checks the board, orientation, scale and driver. The gyro reader and setup code are under [the gyro directory](overlay/usr/local/lib/daisy-compass/gyro/). Build the matching IIO modules and include the system units in the image. The application uses GTK 3, PyGObject and the desktop D-Bus session.

Run `python3 make_guide.py` in [compass](compass/) with NumPy and Pillow. Place the generated `motion-frames.zip` beside `motion_guide.py` with mode 0644. It contains 531 projected model frames. The reference file has SHA-256 `9bcf844ce20ee3ee27ea3fd8301e626abe300aa26087201dfa577f6279766923`. Compression and rendering libraries can affect byte identity. Calibrate each handset separately.

## Microphone

[The installed application and selector](overlay/usr/libexec/daisy-microphone/) include the restart notice, the speech guide and the final checks for Linux 7.3.11. The selector is the complete Python program, with calibration and routing logic included. The desktop entry and system authorization policy are part of the overlay. Lower mic is the default. A profile change takes effect after a restart.

For the optional EANS pair, use [the patch and header](microphone/kernel/) with the matching QCOM `qdsp6/q6adm.c` and `apq8016_sbc.c` sources. Keep the stock modules available. The selector checks both pairs and the initramfs. Recompute those bindings if rebuilding changes the outputs. The phone supplies its own compatible factory data. No firmware or calibration data is included here.

## Fingerprint and translations

[The changed files](overlay/usr/local/lib/daisy-map-plus/) include the enrollment message, worker, session check and driver bindings. The session check accepts the packaged shell and the verified Daisy shell. It still requires an unlocked local session. Retain the fingerprint backend, first-login services and other helpers from the base tree.

For review, [session.patch](fingerprint/session.patch) applies in the base tree’s `system/files/usr/local/lib/daisy-map-plus/` directory, followed by [messages.patch](fingerprint/messages.patch) at the repository root. The overlay and [Russian catalog source](po/ru.po) already include both changes where applicable. Compile the latter with `msgfmt --check` to `/usr/share/locale/ru/LC_MESSAGES/daisy.mo` in the staged system.

## Phosh and power

Obtain [Phosh 0.55.0](https://sources.phosh.mobi/releases/phosh/phosh-0.55.0.tar.xz) and place the tarball in [phosh](phosh/). Use the package dependencies listed in APKBUILD. In an isolated Alpine AArch64 build environment, run the following from that directory with an empty work directory.

```sh
work=$(mktemp -d)
sh phosh-rebuild.sh prepare "$work"
sh phosh-rebuild.sh compile "$work" 2
sh phosh-rebuild.sh strip "$work"
```

The script checks the tarball and patches, applies the distribution changes and adds LED state refresh on resume. The result is `$work/phosh-daisy`. The target is `/usr/libexec/daisy/phosh`, mode 0755. Keep the packaged Phosh binary in place. The launcher and fingerprint session check both bind the local shell to SHA-256 `69b3789f6d194931338fe50cb8d57810d401994982e786b680d6eccb8d891836`. Review both together when rebuilding.

Apply [the idle timer patch](power/rearm-on-resume.patch) to GNOME Settings Daemon 50.1 and rebuild the power plugin for the target. [Build input hashes](power/build-inputs.json) identify the reference dependencies. The user service expects `/usr/libexec/daisy/gsd-power`, mode 0755. The reference binary has SHA-256 `ba0044de6febf157b716b18cfec59aebf577a956b8ae26c0e19ab5c235931f35`. Regenerate the GLib schema cache after staging the wallpaper override.

No module, compiled shell, package archive, personal profile, fingerprint or sensor recording is included here. The checks above describe source correspondence. A full rebuild still needs the external source archives, toolchains, packaging and image assembly.
