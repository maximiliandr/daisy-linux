# R9 external modules

This supplement identifies all 14 external modules in the R9-rc6 system. The portable recipe can target **10 modules** using the public Git sources and the companion [kernel kit](../kernel/README.md). Four dependent builds are intentionally excluded pending source and redistribution review. No modules, firmware, camera tuning tables, microphone calibration packets, fingerprint profiles or recordings are included here.

## Audit

Use Python 3.10 or newer and a complete offline clone containing [Daisy Linux f4eba61](https://github.com/maximiliandr/daisy-linux/tree/f4eba61cf06f2d9899e1a0431823daa59aab5cf5). The script reads Git objects at that exact commit, independent of the current branch. Run from this directory.

```sh
sha256sum -c SHA256SUMS
python3 -I -B build.py audit /path/to/daisy-linux
python3 -I -B build.py audit /path/to/daisy-linux --kout /path/to/out-build/out
python3 -I -B build.py verify-root /path/to/extracted-system
```

`checkout.sha256` covers 21 original Git inputs plus four torch build files. `linux.sha256` pins the six files in the patched 7.3.11 source tree. `installed.sha256` lists the paths relative to an extracted system and SHA-256 values of all 14 stripped modules. Those digests were checked against files in the rc6 sparse image. `metadata.json` records expected module names and dependencies. Use an ordinary directory with regular files for the optional system comparison. No device access is required.

## Partial build

Complete the companion kernel build first. Use a non-root Linux user, Clang/LLVM 22.1.3 including llvm-nm and llvm-strip, Git, GNU make and GNU patch. Select fresh, separate output directories without spaces. The existing kernel output must have a source link, .config, release metadata and, for compilation, Module.symvers, vmlinux and both original audio modules.

```sh
python3 -I -B build.py prepare /path/to/daisy-linux --kout /path/to/out-build/out --output out-prepared
python3 -I -B build.py build /path/to/daisy-linux --kout /path/to/out-build/out --output out-modules
```

The build checks kernel identity, missing imports, matching audio exports, ELF metadata and release strings, then compares the ten stripped outputs with reference hashes. A hash mismatch fails the command and leaves outputs for comparison. The portable wrapper has not yet completed a clean independent build. It never loads modules, writes to a device or changes service manifests.

| Modules | Source and handling |
| --- | --- |
| baseline, dual-mode, dual-link-profile | `kernel/imx486/baseline`, `kernel/imx486` and `kernel/link-profile` at the pinned commit. Keep the two capture variants separate. |
| pmi8998-haptics | Patched Linux driver and `kernel/haptics/0001-pmi8998-brake-and-magnitude.patch`. Only this external module belongs in the installed extra directory for depmod. |
| industrialio-configfs, industrialio-sw-trigger, iio-trig-hrtimer | Build the matching Linux IIO sources as separate modules. |
| q6adm, snd-soc-apq8016-sbc | Apply `components/microphone/kernel/daisy-r8.patch` and include `daisy-pp.h`. These alternate modules require a separate matching calibration packet at runtime for upper-microphone EANS. The header checks its digest before use. |
| daisy_lamp | `kernel/next/torch` at the pinned revision. The recipe updates the exact release check in board.h. |
| daisy_goodix_live, daisy_goodix_contact | Inventory only. `fingerprint/driver` and `fingerprint/driver-wake` include profile generators. Required profile inputs and generated headers are excluded. |
| daisy_camera_vfe | Partial source. Apply quick-return, settle, then parallel-wb with recount. The tuning header tone.h is excluded. |
| daisy_depth | Partial source. The overlay uses dtc without symbol emission. Its expected DTB SHA-256 is `d74a0fea7c46bf48ad493dd33b7a22b4770842b3a57984cf48b530aaa3ccb07c`. Register tables and generated includes are excluded. |

The remaining 13 files are private to their respective system services and applications. A full system rebuild also needs the matching service launchers, camera release manifest, module paths and updated integrity pins. Preserve file-specific SPDX and copyright notices, the repository notices and Linux licensing documents in the companion kit. This supplement alone is incomplete for redistribution of the full system.
