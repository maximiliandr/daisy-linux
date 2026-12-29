# Build the Daisy release candidate

For the optional build with the AK09918 compass and corrected IIO scale, see [Daisy kernel for development](kernel/next/README.md). The instructions below reproduce the release configuration.

Use an ordinary Linux filesystem for the checkout and all build outputs. The kernel and bootloader can be cross-compiled on an x86-64 Linux host. The full camera and userspace require an AArch64 environment, either native or a disposable Alpine 3.24 AArch64 root with QEMU user emulation. Run the commands from the root of a clean Git clone. Each output directory must be new.

## Hardware sources

Install Git with `merge-tree --merge-base`, GNU Make, LLVM/LLD 22.1.3, DTC 1.7.0 and the normal Linux Kbuild host prerequisites. The recipe checks the stable archive SHA-256, three Git revisions and the merged tree before applying Daisy's changes.

```sh
git init graph
git -C graph remote add stable https://github.com/gregkh/linux.git
git -C graph remote add board https://github.com/msm8953-mainline/linux.git
git -C graph fetch --depth=1 --no-tags stable refs/tags/v7.3:refs/tags/v7.3 refs/tags/v7.3.9:refs/tags/v7.3.9
git -C graph fetch --depth=1 --no-tags board 9e921a3c1eeba9c9826824c8aad6b288227c2682
curl -fLO https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.3.9.tar.xz
bash kernel/rc7/build.sh graph linux-7.3.9.tar.xz kernel build-kernel
bash kernel/rc7/stage-kernel.sh build-kernel kernel-package
```

The reference Kbuild host uses **OpenSSL 3.5.10** on PATH. OpenSSL 3.0 changes the generated config by omitting `CONFIG_OPENSSL_SUPPORTS_ML_DSA`. Linux embeds its config in the image. Compare the reference configuration SHA-256 `6fec95fe7a6686b7486e7c0244f3289f6385ead0213a6a187ed23879659139a7` and exported-symbol table `b62156b0bef06637de31c2aee0f63284f0b8a50901acfb581e39faddfa24b3cc` when reproducing r7.

The reference compressed kernel also depends on the absolute source and output paths used at compile time. To compare with an existing build that retains debug objects, read `DW_AT_comp_dir` from its `init/main.o` and the source path from its `init/.main.o.cmd`. In a disposable mount namespace expose the prepared source and a fresh output directory at those paths, then run `olddefconfig` and `Image.gz` with the ARCH, LLVM and KBUILD variables in the recipe. That control reproduced the [r7 kernel digest](VERIFICATION.md). Ordinary builds can use arbitrary directories.

The release string is `7.3.9-msm8953-daisy-rc1`. Standard and lab-clock DTBs are generated separately. The camera supervisor checks module identities at runtime. Changing the kernel or modules requires rebuilding the matched set and verifying it on the phone.

Both IMX486 drivers build with the register programs in their C sources. The build checks their order and timing. For the Goodix modules supply the local segment from `V9.6.11.0.ODLMIFF` and the generator checks its digest. See the [sensor table provenance](kernel/imx486/README.md) and [Goodix profile instructions](fingerprint/driver/README.md).

```sh
bash kernel/modules.sh build-kernel/out "$GOODIX_B03" build-external
```

For the second-stage bootloader, put GNU Arm Embedded GCC 13.2.1 (`arm-none-eabi-gcc`) on PATH and install make, dtc, gzip, cpio, Python and the normal lk2nd host build tools. Use the tag archive with its original compressed bytes.

```sh
curl -fL https://github.com/msm8916-mainline/lk2nd/archive/refs/tags/22.0.tar.gz -o lk2nd-22.0.tar.gz
bash bootloader/build.sh lk2nd-22.0.tar.gz build-lk2nd
echo 'fe25dae20a4a8d25da19d2d4470351828d1cd885e07d4483ae7090a1e23609b0  build-lk2nd/lk2nd-daisy-36m.img' | sha256sum -c -
```

## Userspace

Build the [camera application](camera/README.md) against libcamera 0.8.0, SDL2, SDL2_ttf, libjpeg-turbo and gettext libintl. Compile the [app translations](po/) with GNU gettext. The portable preview test also runs on x86.

```sh
make -C camera check-preview
msgfmt --check po/ru.po -o /dev/null
# On AArch64, using the matching SDK:
make -C camera LIBCAMERA_PREFIX=/sdk check
```

The camera package uses two libcamera 0.8.0 builds for the simple pipeline and SoftISP. The second includes the [eight-buffer patch](camera/libcamera/README.md). Both use Meson release mode, libdir `lib`, `-Dpipelines=simple -Dipas=softisp -Dsoftisp-gpu=disabled -Dcam=enabled -Dgstreamer=disabled`. The [GTK 4.22.4](gtk/README.md) and [Phoc 0.55.1](phoc/README.md) subdirectories document the graphics changes. The fingerprint backend targets libfprint 1.94.9 and links the Daisy SIGFM code and OpenCV.

## Build the libfprint backend

The following commands prepare libfprint 1.94.9 and build its Daisy backend in the AArch64 development environment. The build needs Meson, Ninja, a C/C++ toolchain, OpenCV development headers and the upstream libfprint build dependencies. The release archive is distributed by [Debian](https://packages.debian.org/source/trixie/arm64/libfprint).

```sh
curl -fLO https://deb.debian.org/debian/pool/main/libf/libfprint/libfprint_1.94.9.orig.tar.xz
mkdir fprint-workspace
sh fingerprint/libfprint/prepare.sh libfprint_1.94.9.orig.tar.xz fprint-workspace/work
(cd fprint-workspace && meson setup build work --buildtype=release -Ddrivers=daisy_goodix_live \
    -Dintrospection=false -Ddoc=false -Dinstalled-tests=false -Dudev_rules=disabled \
    -Dudev_hwdb=disabled -Dgtk-examples=false -Dc_args=-mcpu=cortex-a53 -Dcpp_args=-mcpu=cortex-a53)
ninja -C fprint-workspace/build libfprint/libfprint-2.so.2.0.0
export PKG_CONFIG_PATH="$PWD/fprint-workspace/build/meson-uninstalled${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
cc -O2 -mcpu=cortex-a53 -o fp-client fingerprint/libfprint/client.c \
    $(pkg-config --cflags --libs libfprint-2 gio-unix-2.0)
make -B -C fingerprint/native FPRINT_BUILD="$PWD/fprint-workspace/build"
```

## Assemble packages and an internal image

The following build starts from the original **clean base image**, digest `877941fb21fdd6658724104924db10fb9db8d4e46f2d93b91cfe77b8e0766a8f`. It requires Alpine APK v3 tools, Python 3.11+, GNU gettext, OpenSSL, util-linux, e2fsprogs, gzip and working AArch64 execution for package triggers. Use a disposable Linux build host. Run the package builder with root ownership of staged files as in the reference image build.

1. Prepare an input tree matching the installed paths and SHA-256 values of entries marked `input` in [payload.json](system/payload.json). These include GTK, Phoc, libcamera, fingerprint userspace, the haptics module and the lab device tree. The freshly built camera replaces the manifest’s reference executable. The external IMX486, link and Goodix kernel modules are inherited from the pinned base image. The staging script compiles the catalog, generates feedback tones and uses the new camera executable. The reference build uses the clean r7 package payload as its binary input tree.
2. Supply your own APK signing key, its matching public key, and the original signed Alpine packages `encodings-1.1.0-r0.apk`, `mkfontscale-1.2.4-r0.apk` and `font-dejavu-2.37-r6.apk`. Keep the private key outside the checkout and output trees.
3. Use a new directory for each command. The image script works on a copy, verifies the base, installs packages offline, compares installed payloads, checks clean first-login state, and runs read-only checks on both unmounted filesystems.

```sh
bash system/packages.sh "$APK_STATIC" "$INPUTS" camera/build/daisy-camera "$APK_SIGNING_KEY" packages
sudo unshare --mount --propagation private bash system/image.sh \
    "$APK_STATIC" "$BASE_RC2_RAW" packages "$FONT_APKS" "$APK_PUBLIC_KEY" image
(cd image && sha256sum -c SHA256SUMS)
python3 system/finish-rootfs1.py image/daisy.img release-assets
```

The last step needs `img2simg` and `simg2img` from the Android sparse image tools. It copies the compact raw image, records a full offline check of the unmounted root ext4 after its last mount, then packages both gzip and Android sparse files. Both files must expand to the same corrected raw bytes. This recorded check lets the first-boot resize use the available space. [Reference image digests](VERIFICATION.md#release-image-digests)

For a prepared qcom-msm8953 Phosh root, [image-prepared-root.py](system/image-prepared-root.py) runs the pinned pmbootstrap image stage. The [kernel packaging script](kernel/rc7/package-kernel.sh) signs a staged kernel APK with your build key. These two entry points require the configured root filesystem and matching kernel.

The OS base was built with Nura [pmaports](https://gitlab.nura.eco/nura/pmaports) at `5c69b0b1e690f44f3f231700180f4253c3e4b64b` and [pmbootstrap](https://gitlab.nura.eco/postmarketOS/pmbootstrap) at `c062aa7662b709139815d37ebbb5a0b35e23dc66`, with the Nura v26.06 systemd and Alpine v3.24 repositories. Reproducing the entire distribution from upstream source and replacing all pinned intermediate libraries remain open tasks. A different signing key, build time or filesystem metadata can change image digests.
