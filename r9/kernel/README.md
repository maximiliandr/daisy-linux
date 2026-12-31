# Daisy R9 kernel source kit

This directory prepares Linux 7.3.11 for the Xiaomi Mi A2 Lite (daisy) and builds the arm64 kernel, 925 in-tree modules and two device trees. The internal kernel release is `7.3.11-msm8953-daisy-rc1`. R9-rc5 and R9-rc6 use the same kernel. The image revision and kernel suffix are independent.

## Build on Linux

Use an ordinary user account and a new output directory outside the Git working tree. Paths should have no spaces. Keep all files here in their original byte representation. The script runs locally without fetching anything or installing to a device.

- Use a Daisy Git clone containing `f4eba61cf06f2d9899e1a0431823daa59aab5cf5`. The recipe reads one public Kconfig option from that revision. It never modifies the checkout.
- Supply the original [Linux 7.3.11 source archive](https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.3.11.tar.xz) with SHA-256 `8113b22d40f3b971283e134e5c666b3ad7f3874d9c1e9bbc0356ca3ff6cfc65e`.
- Make Clang, LLD and LLVM utilities 22.1.3 available through PATH. The reference Clang revision is `e9846648fd6183ee6d8cbdb4502213fcf902a211`. The reference host used GCC 13.3 for preprocessing and dtc 1.7.0. Install the normal Linux kernel build dependencies including make, Git, Bash, GNU coreutils, tar, xz, gzip, bc, flex, bison, libelf and OpenSSL development headers. Compiler identification is part of the checked configuration.

```sh
bash build.sh --prepare-only /path/to/daisy-linux /path/to/linux-7.3.11.tar.xz out-check
JOBS=6 bash build.sh /path/to/daisy-linux /path/to/linux-7.3.11.tar.xz out-build
```

Each call requires a fresh directory. The preparation step applies all patches, builds both DTBs, reconstructs the final `.config` from `config-7.3.11.in` and the public PKCS#8 parser setting, runs olddefconfig and verifies the configuration and release. The full build adds `out/arch/arm64/boot/Image.gz`, `out/Module.symvers`, `out/System.map` and the modules. Compare their digests with the reference values below. Host toolchain differences can affect the output.

## Source map

`series` records the kernel patch order. The first patch contains the platform changes for MSM8953. Its original Git graph is described by `kernel/rc7/build.sh` in the Daisy base revision. The script combines base `c03c1a14507dfaf8b856c2608f9ac216021fc222`, stable `d88db0afbbce4f1e9d73fcd16ec4ed872b6a5bc5` and device `9e921a3c1eeba9c9826824c8aad6b288227c2682`. The expected merged tree is `27711c1cd0750559959a0ba1545a17f9f7cb78e3`. This kit includes the exact platform diff, so building does not require reconstructing that Git graph.

Skip `drivers/cpuidle/cpuidle-psci-domain.c` in that first patch only. `psci-7.3.11.patch` keeps the upstream OSI fix and the platform's forced-domain handling. Six existing Daisy fixes follow for SCM, charging, CSIPHY, CAMSS, USB and clock defaults. The fuel gauge patch corrects a timeout conversion. It leaves the temperature policy unchanged. The AK09918 scale and buffer fixes build on the magnetometer contribution in [PR 2](https://github.com/maximiliandr/daisy-linux/pull/2). The two wcn36xx patches address stale RX aggregation state and HT20 operation. `pmic.patch` corrects the AICL error path and includes the PMIC declaration.

`board-inputs.patch` is the board section of `kernel/next/inputs.patch` from the base revision. Apply `board.patch` after it. Use the standard tree as the default. The combined variant is optional and has different operating points.

## Reference checksums

These describe the recorded build. The new portable wrapper has not yet completed an independent clean build.

```text
61880518e3c7ae1453cb5509b577f5b443ecc2c197304e56a0c652bb32af49f1  out/arch/arm64/boot/Image.gz
17a1355d643330085994334cb41e6ce019345a8d0370f5b21476f74b3ee0d38c  out/.config
80a1eea0ee5ac9cdf795b70c57cb86a9d5c7ab27625b737732e56e87ae615e00  out/Module.symvers
5a5fabe96743dd70197c94ca298e26d2a6fa65b2cd6723e74c613c5e22fd5e47  out/System.map
3e73074941ea25ce02c6daacf5af9c9b21c8c9c9abd3cc2407e1b3aeb320f5d8  standard.dtb
ac66b9499a782bd03ca471beb2b9f641f4e1f2005eaee5bd1973000dd401e981  combined.dtb
```

The distributed image kept the previous device tree bytes after comparing both trees with `dtc -q -s -I dtb -O dts`. Its standard and combined SHA-256 values are `70d4c531f90d1158ee33087842f2d0ee2b0ba63418e018c1905cb059f39aeac9` and `b45e08b147f7d8233cece3a25f080da5b7c536285a5c0a93584c9934d0b3ad57` respectively. Recreating those exact bytes also requires the preceding DTB build.

## Scope and licensing

This kit covers the in-tree build. The 14 additional modules, initramfs, bootloader, binary firmware, userspace and filesystem packaging require separate sources and procedures. Keep external modules paired with the exact kernel, configuration and symbol versions. This recipe has no flashing step.

See `COPYING` and `LICENSES/` from Linux 7.3.11, the original source file notices, `board/LICENSE` for the board files, and the repository's license and notices. The build script is GPL-2.0-only. Preserve upstream authorship, SPDX identifiers and per-file license terms when redistributing patches.
