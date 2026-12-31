# Building and reviewing R9-rc6

The R9 files are grouped under `r9/`. The base revision is [f4eba61](https://github.com/maximiliandr/daisy-linux/tree/f4eba61cf06f2d9899e1a0431823daa59aab5cf5). Keep a Git checkout containing that revision. The kernel preparation reads a configuration option from it. The [previous build instructions](https://github.com/maximiliandr/daisy-linux/blob/f4eba61cf06f2d9899e1a0431823daa59aab5cf5/BUILDING.md), `system/payload.json`, `system/packages.lock.tsv` and `tools/check-source.py` describe the earlier base. The [R9 package list](r9/packages.lock.tsv) was read from this candidate’s installed APK database.

## What can be checked locally?

From the repository root on Linux with Python 3.11 or later, GNU gettext, Bash, Make and a C++ compiler available, run the following checks.

```sh
python3 -I -B tools/check-source.py
make -C camera check-preview
python3 -I -B r9/check_source.py
```

The first two commands check the inherited source payload and preview logic. The R9 check validates the candidate package list, the text overlay, Python syntax, local documentation links and checksums. See [verification](VERIFICATION.md) for the separate check against the six downloads.

## Component map

| Component | Inputs and procedure |
|---|---|
| Kernel, configuration, device trees and in-tree modules | [Linux 7.3.11](r9/kernel/README.md). The kernel suffix `rc1` is independent of the image revision `rc6`. |
| External modules | [Module inputs](r9/external/README.md). Check the device tree, kernel release, dependency graph and the hashes used by each launcher before packaging. |
| Camera and ISP | [Camera source selection](r9/camera/README.md). Includes the mode changes, focus logic, capture helpers and service references. The secondary sensor requires additional inputs. |
| Applications, translations, shell and power | [Application overlay](r9/apps/README.md). Apply the recorded modes in the staging root. A replacement Phosh must also match the two launch checks. |
| Console and compositor | [Console files and Phoc transformation](r9/desktop/README.md). The Phoc recipe takes the exact rc5 executable as input. |
| Bootloader | [lk2nd sources and recipe](bootloader/). Use the matching 36 MiB layout. |

## Reproduction status

This is a component source set. A clean, independent build of the complete disk image from this checkout remains unverified. In particular, assembling the module set, obtaining the original third-party inputs, regenerating the boot filesystem and initramfs, applying the package overrides and producing the final partitioned image are separate steps. The release retained the earlier device tree binaries. An equivalent device tree can still differ byte for byte.

Do not copy an installed phone or its enrollment data into a public image. The release needs a clean first login, no user keys, no personal Wi-Fi or audio profiles and no lab login. Check the [component notices](r9/NOTICES.md) and the [test boundaries](VERIFICATION.md) before distributing a build.
