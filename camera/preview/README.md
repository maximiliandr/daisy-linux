# Preview pacing

During rear 720p60 capture, the app trades preview updates for recording time. With denoising on, the preview starts at 12.5 fps and can rise to 15. With denoising off, it starts at 15 and can rise to 20. Both modes can drop to 10 fps.

## Run on a computer

From the repository root, with a C++11 or newer compiler on Linux or WSL, run

```sh
build_dir=$(mktemp -d) &&
c++ -std=c++11 -O2 -Wall -Wextra -Werror camera/preview/test.cpp -o "$build_dir/test" &&
"$build_dir/test"
```

The last line should read `87 preview checks passed`. Earlier lines show changes in the target period. The test uses synthetic counters and needs no camera, sensor data, third-party packages or internet connection. It checks scheduling decisions only. It cannot measure a phone's actual frame rate.

## How to read the controller

[pace.inc](pace.inc) is an excerpt from the Daisy camera translation unit marked `GPL-2.0-only`. The app provides `uint64_t` and the standard output stream before including it. [test.cpp](test.cpp) supplies the same dependencies.

1. Call `reset(denoise)` at the start of each recording.
2. Pass a positive monotonic timestamp in nanoseconds and the cumulative sum of dropped and repeated frames to `interval(now, loss)`. The return value is the requested preview period in nanoseconds.
3. At each check, at least 800 ms apart, two losses in one window or losses in consecutive windows reduce the ceiling by one step. A clean window allows a step up to the current ceiling.
4. A lower ceiling stays in effect until the next reset. The app can deliver fewer preview updates than the target.

The controller changes preview timing only. RAW buffer allocation, encoding, timestamp generation and rotation metadata are handled elsewhere in the camera stack.
