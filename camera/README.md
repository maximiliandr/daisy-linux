# Build the Daisy camera

This is a user-space source snapshot for the Xiaomi Mi A2 Lite. It targets AArch64 Linux with ARM NEON. **Building the application and accessing the camera hardware are separate milestones.** The self-test below runs without a phone. Opening a sensor requires a compatible camera stack and service.

## Compile and check

Run at repository root in an ARM64 development environment. The reference build used an Alpine 3.24.4 AArch64 userspace under QEMU, GCC 15.2, GNU Make 4.4.1, Linux userspace headers, libcamera 0.8.0, SDL2 compatibility headers, SDL2_ttf and libjpeg-turbo. On the test system libcamera came from a separate SDK.

If your development headers and libraries are under `/usr/include/libcamera` and `/usr/lib`, run

```sh
make -C camera
make -C camera check
```

For a separate libcamera installation, use its prefix for both commands. For example, with `/sdk/include/libcamera` and `/sdk/lib`, run

```sh
make -C camera LIBCAMERA_PREFIX=/sdk
make -C camera LIBCAMERA_PREFIX=/sdk check
```

Set `LIBCAMERA_LIBDIR` as well if your libraries use a different directory. Start with a clean build directory when changing the compiler, flags or SDK. The makefile sets no runtime search path in the executable.

* The output is `camera/build/daisy-camera`.
* `make -C camera check` runs the [preview test](preview/README.md) and executes the camera with `--verify-hd-conversion`. It checks scalar and NEON paths for NV12, area scaling, denoising, preview reduction and display packing. Successful output includes `87 preview checks passed` and `DISPLAY_PACK_PASS direct=4 fused=6`.
* On an ordinary x86 Linux computer, `make -C camera check-preview` runs just the portable preview test. The complete app requires an ARM64 environment.

The app was rebuilt from the four files needed for the build in a fresh directory using the reference SDK. A path in a libcamera header appeared in the executable. Mapping the SDK path back to the original build prefix reproduced the exact app binary with this additional check on the reference toolchain.

```sh
make -C camera BUILD=build-reference LIBCAMERA_PREFIX=/sdk \
  CXXFLAGS='-Werror -Wno-misleading-indentation -fmacro-prefix-map=/sdk=/work/stage/opt/daisy-libcamera-v0.8.0' check
sha256sum camera/build-reference/daisy-camera
```

Reference SHA-256 for the 308,176-byte application executable is `80ad6ffb70cf37e14a06c176b88d599848eda56e5a04e4ecd6eaf46fc2ea85bd`. This comparison covered the application only. Other compilers, SDKs and paths may produce different bytes even when the tests pass. The SDK and operating system image are not bundled.

## What happens on the phone

1. A launcher starts a service which checks device compatibility, acquires exclusive access, arranges the camera drivers and restores them on exit. The [adapted launcher and service](service/README.md) include the desktop entry, start policy and offline tests. The original development launcher stays on the test device.
2. The service supplies a V4L2 sensor subdevice, album and a private state directory to a **non-root** camera process. The state directory can receive control commands, including capture requests. It must be newly created for the session, owned by the application user, mode 0700, and inaccessible to other users. Treat it and its logs as private.
3. [The kernel and device tree](../kernel/README.md) provide CCI, CAMSS, V4L2, power, clocks, lens control, sensor modes and the Venus codec. The application checks the model and expects the specific sensors and bus layout described there.
4. The service selects the app's [libcamera simple pipeline and IMX486 SoftISP profile](libcamera/README.md). The eight internal buffers are a runtime library change. The application does not enable them at link time.
5. The interface uses SDL, DejaVu Sans and a graphical session. For recording, FFmpeg needs the `h264_v4l2m2m` encoder with working Venus support. The reference audio path expects a PulseAudio-compatible server with the phone's HiFi Mic1 source. Saving and checking MP4 files also use Python 3 and ffprobe. The orientation tag must be honored by the player.
6. The [media helpers](media/README.md) handle viewing and fallback recovery. The album, settings, user ID, session environment and viewer paths follow the development image's layout. Changing only the directory passed on the command line is insufficient.

The development system runs Phosh on a postmarketOS-based installation. The [IMX486 drivers](../kernel/imx486/README.md) include the rear sensor tables. Review the [board build](../kernel/board/README.md) and service contract together with the required front driver, firmware and SDK. Do not copy the development layout blindly or start the camera as root. No live capture is performed by either make target.

## Source map

* [daisy_camera.cpp](daisy_camera.cpp) contains the SDL interface, photo and video workers, sensor controls, rotation metadata, thumbnail handling and the synthetic image checks.
* [preview/pace.inc](preview/pace.inc) is shared by the app and the standalone test.
* [libcamera/](libcamera/README.md) contains the buffer patch and rear tuning file.
* [media/](media/README.md) contains the viewer and recovery helpers.
* [service/](service/README.md) contains the launcher, system unit, policy and camera supervisor.
