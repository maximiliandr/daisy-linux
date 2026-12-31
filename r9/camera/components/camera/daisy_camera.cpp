#include "light_bus.hpp"
#include "isp_link.hpp"
#include <clocale>
#include <libintl.h>
// SPDX-License-Identifier: GPL-2.0-only
#include <dirent.h>
#include <arm_neon.h>
#include <array>
#include <functional>
#include <barrier>
#include <linux/v4l2-subdev.h>
// Daisy photo application. Camera/AF logic derived from the verified Daisy stream AF.
#include <libcamera/libcamera.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <jpeglib.h>
#include <linux/videodev2.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <setjmp.h>
#include <signal.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <deque>
#include <chrono>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <cerrno>
extern char **environ;
#include <vector>
using namespace libcamera;
static uint64_t ns(clockid_t clock = CLOCK_MONOTONIC) {
    timespec t{};
    clock_gettime(clock, &t);
    return uint64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}
static void check(bool v, const char *s) {
    if (!v)
        throw std::runtime_error(s);
}
static volatile sig_atomic_t interrupted = 0;
static void signalHandler(int) {
    interrupted = 1;
}
struct Metric {
    double score = 0, mean = 0, var = 0, clipped = 0;
    bool usable = false;
};
static Metric metric(const uint8_t *p, unsigned width, unsigned height, unsigned stride) {
    const int w = 300, h = 200, x0 = (width - 600) / 2, y0 = (height - 400) / 2;
    std::vector<double> g(w * h);
    Metric m;
    unsigned clipped = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            auto b = p + (y0 + 2 * y) * stride + (x0 + 2 * x) * 3 + 1;
            double v = (b[0] + b[3] + b[stride] + b[stride + 3]) / 4.0;
            g[y * w + x] = v;
            m.mean += v;
            clipped += (v >= 250 || v <= 3);
        }
    m.mean /= g.size();
    for (double v : g)
        m.var += (v - m.mean) * (v - m.mean);
    m.var /= g.size();
    for (int y = 1; y < h - 1; y++)
        for (int x = 1; x < w - 1; x++) {
            int i = y * w + x;
            double gx =
                g[i - w + 1] + 2 * g[i + 1] + g[i + w + 1] - g[i - w - 1] - 2 * g[i - 1] - g[i + w - 1];
            double gy =
                g[i + w - 1] + 2 * g[i + w] + g[i + w + 1] - g[i - w - 1] - 2 * g[i - w] - g[i - w + 1];
            m.score += gx * gx + gy * gy;
        }
    m.score /= (w - 2) * (h - 2) * std::max(m.mean * m.mean, 16.0);
    m.clipped = double(clipped) / g.size();
    m.usable = m.mean >= 8 && m.var >= 9 && m.clipped < .8 && std::isfinite(m.score);
    return m;
}
static std::string jsonQuote(const std::string &s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            r += '\\';
            r += c;
        } else if (c >= 32)
            r += c;
    }
    return r + '"';
}
static std::vector<uint8_t> rotateRGB(const std::vector<uint8_t> &in, int w, int h, int angle, bool mirror) {
    if (!angle && !mirror)
        return in;
    std::vector<uint8_t> out(in.size());
    int ow = angle % 180 ? h : w;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int xx = x, yy = y;
            if (angle == 90) {
                xx = h - 1 - y;
                yy = x;
            } else if (angle == 180) {
                xx = w - 1 - x;
                yy = h - 1 - y;
            } else if (angle == 270) {
                xx = y;
                yy = w - 1 - x;
            }
            if (mirror)
                xx = ow - 1 - xx;
            std::memcpy(&out[(yy * ow + xx) * 3], &in[(y * w + x) * 3], 3);
        }
    return out;
}
struct JpegError {
    jpeg_error_mgr base;
    jmp_buf jump;
    char message[JMSG_LENGTH_MAX];
};
static void jpegError(j_common_ptr c) {
    auto *e = (JpegError *)c->err;
    (*c->err->format_message)(c, e->message);
    longjmp(e->jump, 1);
}
static bool encodeJPEG(FILE *f, const uint8_t *p, int w, int h, char *message) {
    jpeg_compress_struct c{};
    JpegError e{};
    c.err = jpeg_std_error(&e.base);
    e.base.error_exit = jpegError;
    if (setjmp(e.jump)) {
        jpeg_destroy_compress(&c);
        std::snprintf(message, JMSG_LENGTH_MAX, "%s", e.message);
        return false;
    }
    jpeg_create_compress(&c);
    jpeg_stdio_dest(&c, f);
    c.image_width = w;
    c.image_height = h;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, 93, TRUE);
    jpeg_start_compress(&c, TRUE);
    while (c.next_scanline < c.image_height) {
        JSAMPROW row = (JSAMPROW)(p + size_t(c.next_scanline) * w * 3);
        jpeg_write_scanlines(&c, &row, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    return true;
}
// Single-frame, moderate 5x5 edge-guided filter, photo worker only.
static std::vector<uint8_t> denoisePhoto(const std::vector<uint8_t> &src, int w, int h) {
    size_t n = size_t(w) * h;
    std::vector<int16_t> yy(n), uu(n), vv(n);
    std::vector<uint8_t> out(src.size());
    for (size_t i = 0; i < n; ++i) {
        int r = src[3 * i], g = src[3 * i + 1], b = src[3 * i + 2];
        yy[i] = (77 * r + 150 * g + 29 * b + 128) >> 8;
        uu[i] = b - yy[i];
        vv[i] = r - yy[i];
    }
    const int kernel[] = {1, 4, 6, 4, 1};
    constexpr int threshold = 32, blend = 40;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            size_t i = size_t(y) * w + x;
            int sy = 0, su = 0, sv = 0, weights = 0;
            for (int dy = -2; dy <= 2; ++dy) {
                int row = std::clamp(y + dy, 0, h - 1);
                for (int dx = -2; dx <= 2; ++dx) {
                    int col = std::clamp(x + dx, 0, w - 1);
                    size_t j = size_t(row) * w + col;
                    int range = std::max(0, threshold - std::abs(int(yy[j]) - int(yy[i])));
                    int weight = kernel[dy + 2] * kernel[dx + 2] * range;
                    weights += weight;
                    sy += weight * yy[j];
                    su += weight * uu[j];
                    sv += weight * vv[j];
                }
            }
            int l = ((100 - blend) * yy[i] + blend * (sy / weights) + 50) / 100;
            int r = std::clamp(l + sv / weights, 0, 255), b = std::clamp(l + su / weights, 0, 255),
                g = std::clamp((256 * l - 77 * r - 29 * b + 75) / 150, 0, 255);
            out[3 * i] = r;
            out[3 * i + 1] = g;
            out[3 * i + 2] = b;
        }
    return out;
}

class Writer {
    std::mutex mutex;
    std::condition_variable cv;
    std::thread thread;
    bool quit = false, pending = false;
    std::vector<uint8_t> job;
    int angle = 0, jobWidth = 2008, jobHeight = 1508;
    bool jobDenoise = false, jobMirror = false;
    std::string directory, last, error;
    void work() {
        for (;;) {
            std::vector<uint8_t> pixels;
            int a, width, height;
            bool noise, mirror;
            {
                std::unique_lock l(mutex);
                cv.wait(l, [&] { return quit || pending; });
                if (!pending && quit)
                    return;
                pixels = std::move(job);
                a = angle;
                width = jobWidth;
                height = jobHeight;
                noise = jobDenoise;
                mirror = jobMirror;
                pending = false;
            }
            std::string failure, name;
            auto started = ns();
            int dir = -1, fd = -1;
            FILE *f = nullptr;
            std::string temp;
            try {
                auto rotated = rotateRGB(pixels, width, height, a, mirror);
                int w = a % 180 ? height : width, h = a % 180 ? width : height;
                lastFilterNs = 0;
                lastDenoised = noise;
                if (noise) {
                    processing = true;
                    auto filterStart = ns();
                    rotated = denoisePhoto(rotated, w, h);
                    lastFilterNs = ns() - filterStart;
                    processing = false;
                }
                dir = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
                check(dir >= 0, "Cannot open photo directory");
                auto now = ns(CLOCK_REALTIME);
                time_t sec = now / 1000000000;
                tm t{};
                localtime_r(&sec, &t);
                char stamp[48];
                strftime(stamp, sizeof stamp, "IMG_%Y%m%d_%H%M%S", &t);
                name = std::string(stamp) + "_" + std::to_string(now % 1000000000) + ".jpg";
                temp = "." + name + ".part";
                fd = openat(dir, temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
                check(fd >= 0, "Cannot create JPEG");
                f = fdopen(fd, "wb");
                check(f, "Cannot open JPEG stream");
                fd = -1;
                char message[JMSG_LENGTH_MAX]{};
                if (!encodeJPEG(f, rotated.data(), w, h, message))
                    throw std::runtime_error(message);
                check(fflush(f) == 0 && fsync(fileno(f)) == 0, "JPEG flush failed");
                int closeResult = fclose(f);
                f = nullptr;
                check(closeResult == 0, "JPEG close failed");
                check(linkat(dir, temp.c_str(), dir, name.c_str(), 0) == 0, "JPEG publication failed");
                check(unlinkat(dir, temp.c_str(), 0) == 0, "JPEG temporary cleanup failed");
                check(fsync(dir) == 0, "Photo directory sync failed");
                std::cout << "PHOTO " << name << " " << w << "x" << h << " denoise=" << noise
                          << " filter_ms=" << double(lastFilterNs.load()) / 1e6
                          << " encoding_seconds=" << double(ns() - started) / 1e9 << std::endl;
            } catch (const std::exception &e) {
                failure = e.what();
                if (f)
                    fclose(f);
                if (fd >= 0)
                    close(fd);
                if (dir >= 0 && !temp.empty())
                    unlinkat(dir, temp.c_str(), 0);
            }
            processing = false;
            lastSaveNs = ns() - started;
            if (dir >= 0)
                close(dir);
            {
                std::lock_guard l(mutex);
                error = failure;
                if (failure.empty()) {
                    last = name;
                    lastMirrored = mirror;
                    ++saved;
                }
            }
            busy = false;
        }
    }

  public:
    std::atomic<bool> busy{false}, denoiseEnabled{false}, processing{false}, lastDenoised{false},
        lastMirrored{false};
    std::atomic<uint64_t> lastFilterNs{0}, lastSaveNs{0};
    std::atomic<unsigned> saved{0};
    explicit Writer(std::string path) : directory(std::move(path)) {
        thread = std::thread(&Writer::work, this);
    }
    ~Writer() {
        {
            std::lock_guard l(mutex);
            quit = true;
        }
        cv.notify_one();
        thread.join();
    }
    bool submit(std::vector<uint8_t> pixels, int rotation, int width = 2008, int height = 1508,
                bool mirror = false) {
        check(width > 0 && height > 0 && pixels.size() == size_t(width) * height * 3,
              "Photo dimensions differ");
        bool expected = false;
        if (!busy.compare_exchange_strong(expected, true))
            return false;
        {
            std::lock_guard l(mutex);
            job = std::move(pixels);
            angle = rotation;
            jobWidth = width;
            jobHeight = height;
            jobMirror = mirror;
            jobDenoise = denoiseEnabled.load();
            pending = true;
            error.clear();
        }
        cv.notify_one();
        return true;
    }
    std::pair<std::string, std::string> result() {
        std::lock_guard l(mutex);
        return {last, error};
    }
};
#include <arm_neon.h>
#include <array>
#include <functional>
#include <barrier>
#include <linux/v4l2-subdev.h>
// Exact rounded 2x2 RGB box average; AArch64 SIMD with scalar right edge.
static void downsampleRGB(const uint8_t *src, unsigned stride, uint8_t *dest) {
    for (unsigned y = 0; y < 754; y++) {
        const uint8_t *a = src + y * 2 * stride;
        const uint8_t *b = a + stride;
        uint8_t *out = dest + y * 1004 * 3;
        unsigned x = 0;
        for (; x + 16 <= 1004; x += 16) {
            auto a0 = vld3q_u8(a + x * 6), a1 = vld3q_u8(a + x * 6 + 48);
            auto b0 = vld3q_u8(b + x * 6), b1 = vld3q_u8(b + x * 6 + 48);
            uint8x16x3_t value;
            for (unsigned c = 0; c < 3; c++) {
                auto lo = vrshrn_n_u16(vaddq_u16(vpaddlq_u8(a0.val[c]), vpaddlq_u8(b0.val[c])), 2);
                auto hi = vrshrn_n_u16(vaddq_u16(vpaddlq_u8(a1.val[c]), vpaddlq_u8(b1.val[c])), 2);
                value.val[c] = vcombine_u8(lo, hi);
            }
            vst3q_u8(out + x * 3, value);
        }
        for (; x < 1004; x++)
            for (unsigned c = 0; c < 3; c++)
                out[x * 3 + c] =
                    (unsigned(a[x * 6 + c]) + a[x * 6 + c + 3] + b[x * 6 + c] + b[x * 6 + c + 3] + 2) / 4;
    }
}

// Limited-range BT.601 RGB24 -> NV12, central crop. Two rows / 16 pixels.
// HD dimensions are even and multiples of 16; the source RGB rows are packed.
static uint8x8_t luma(uint8x8_t r, uint8x8_t g, uint8x8_t b) {
    uint16x8_t q = vmull_u8(r, vdup_n_u8(66));
    q = vmlal_u8(q, g, vdup_n_u8(129));
    q = vmlal_u8(q, b, vdup_n_u8(25));
    return vadd_u8(vrshrn_n_u16(q, 8), vdup_n_u8(16));
}
static uint8x8_t averageBlock(uint8x16_t a, uint8x16_t b) {
    return vrshrn_n_u16(vaddq_u16(vpaddlq_u8(a), vpaddlq_u8(b)), 2);
}
static void rgbToNv12Crop(const uint8_t *src, int width, int height, int cw, int ch,
                          std::vector<uint8_t> &out) {
    check(cw % 2 == 0 && ch % 2 == 0 && cw <= width && ch <= height, "NV12 crop geometry");
    out.resize(cw * ch * 3 / 2);
    int left = (width - cw) / 2, top = (height - ch) / 2;
    uint8_t *uv = out.data() + cw * ch;
    for (int y = 0; y < ch; y += 2) {
        int x = 0;
        for (; x + 16 <= cw; x += 16) {
            auto a = vld3q_u8(src + ((top + y) * width + left + x) * 3),
                 b = vld3q_u8(src + ((top + y + 1) * width + left + x) * 3);
            vst1q_u8(
                out.data() + y * cw + x,
                vcombine_u8(luma(vget_low_u8(a.val[0]), vget_low_u8(a.val[1]), vget_low_u8(a.val[2])),
                            luma(vget_high_u8(a.val[0]), vget_high_u8(a.val[1]), vget_high_u8(a.val[2]))));
            vst1q_u8(
                out.data() + (y + 1) * cw + x,
                vcombine_u8(luma(vget_low_u8(b.val[0]), vget_low_u8(b.val[1]), vget_low_u8(b.val[2])),
                            luma(vget_high_u8(b.val[0]), vget_high_u8(b.val[1]), vget_high_u8(b.val[2]))));
            auto r = averageBlock(a.val[0], b.val[0]), g = averageBlock(a.val[1], b.val[1]),
                 blue = averageBlock(a.val[2], b.val[2]);
            auto u = vmlal_u8(vdupq_n_u16(32768), blue, vdup_n_u8(112));
            u = vmlsl_u8(u, r, vdup_n_u8(38));
            u = vmlsl_u8(u, g, vdup_n_u8(74));
            auto v = vmlal_u8(vdupq_n_u16(32768), r, vdup_n_u8(112));
            v = vmlsl_u8(v, g, vdup_n_u8(94));
            v = vmlsl_u8(v, blue, vdup_n_u8(18));
            uint8x8x2_t c{{vrshrn_n_u16(u, 8), vrshrn_n_u16(v, 8)}};
            vst2_u8(uv + y / 2 * cw + x, c);
        }
        for (; x < cw; x += 2) {
            int sum[3]{};
            for (int yy = 0; yy < 2; yy++)
                for (int xx = 0; xx < 2; xx++) {
                    auto p = src + ((top + y + yy) * width + left + x + xx) * 3;
                    out[(y + yy) * cw + x + xx] = 16 + ((66 * p[0] + 129 * p[1] + 25 * p[2] + 128) >> 8);
                    for (int k = 0; k < 3; k++)
                        sum[k] += p[k];
                }
            for (auto &q : sum)
                q = (q + 2) / 4;
            uv[y / 2 * cw + x] = (32768 - 38 * sum[0] - 74 * sum[1] + 112 * sum[2] + 128) >> 8;
            uv[y / 2 * cw + x + 1] = (32768 + 112 * sum[0] - 94 * sum[1] - 18 * sum[2] + 128) >> 8;
        }
    }
}
static void verifyNv12() {
    for (int cw : {64, 66, 1004}) {
        const int w = cw + 16, h = 36, ch = 32;
        std::vector<uint8_t> rgb(w * h * 3), actual, expected(cw * ch * 3 / 2);
        uint32_t seed = 1234567;
        for (int pass = 0; pass < 6; pass++) {
            for (auto &v : rgb) {
                seed = seed * 1664525u + 1013904223u;
                v = pass == 0 ? 0 : pass == 1 ? 255 : uint8_t(seed >> 24);
            }
            rgbToNv12Crop(rgb.data(), w, h, cw, ch, actual);
            for (int y = 0; y < ch; y++)
                for (int x = 0; x < cw; x++) {
                    auto p = &rgb[((y + 2) * w + x + 8) * 3];
                    expected[y * cw + x] = 16 + ((66 * p[0] + 129 * p[1] + 25 * p[2] + 128) >> 8);
                }
            for (int y = 0; y < ch; y += 2)
                for (int x = 0; x < cw; x += 2) {
                    int c[3]{};
                    for (int yy = 0; yy < 2; yy++)
                        for (int xx = 0; xx < 2; xx++)
                            for (int k = 0; k < 3; k++)
                                c[k] += rgb[((y + yy + 2) * w + x + xx + 8) * 3 + k];
                    for (auto &q : c)
                        q = (q + 2) / 4;
                    int pos = cw * ch + y / 2 * cw + x;
                    expected[pos] = (32768 - 38 * c[0] - 74 * c[1] + 112 * c[2] + 128) >> 8;
                    expected[pos + 1] = (32768 + 112 * c[0] - 94 * c[1] - 18 * c[2] + 128) >> 8;
                }
            check(actual == expected, "NV12 SIMD/scalar mismatch");
        }
    }
    std::cout << "NV12_SIMD_SCALAR_PASS cases=18 crops=64,66,1004x32" << std::endl;
}

// Exact 3:2 area reduction fused with BT.601 NV12 conversion. Input width=3*cw/2.
static uint8x16_t div9round(uint16x8_t lo, uint16x8_t hi) {
    lo = vaddq_u16(lo, vdupq_n_u16(4));
    hi = vaddq_u16(hi, vdupq_n_u16(4));
    // For n<=2299, floor(n*7282/65536) equals floor(n/9).
    auto a = vreinterpretq_u16_s16(vqdmulhq_n_s16(vreinterpretq_s16_u16(lo), 3641));
    auto b = vreinterpretq_u16_s16(vqdmulhq_n_s16(vreinterpretq_s16_u16(hi), 3641));
    return vcombine_u8(vmovn_u16(a), vmovn_u16(b));
}
static void areaRows(const uint8_t *src, int width, int cw, int ch, std::vector<uint8_t> &out, int first,
                     int last, uint8_t *display) {
    const uint8_t indexes[16] = {0, 1, 3, 4, 6, 7, 9, 10, 12, 13, 15, 16, 18, 19, 21, 22};
    const uint8_t weights[8] = {2, 1, 2, 1, 2, 1, 2, 1};
    auto idx = vld1q_u8(indexes), idx1 = vaddq_u8(idx, vdupq_n_u8(1));
    auto wl = vld1_u8(weights), wr = vsub_u8(vdup_n_u8(3), wl);
    for (int y = first; y < last; y += 2)
        for (int x = 0; x < cw; x += 16) {
            uint16x8_t hlo[3][3], hhi[3][3];
            for (int row = 0; row < 3; row++) {
                const uint8_t *p = src + ((y * 3 / 2 + row) * width + x * 3 / 2) * 3;
                auto a = vld3q_u8(p);
                auto b = vld3_u8(p + 48);
                for (int c = 0; c < 3; c++) {
                    uint8x16x2_t table{{a.val[c], vcombine_u8(b.val[c], vdup_n_u8(0))}};
                    auto l = vqtbl2q_u8(table, idx), r = vqtbl2q_u8(table, idx1);
                    hlo[row][c] = vmlal_u8(vmull_u8(vget_low_u8(l), wl), vget_low_u8(r), wr);
                    hhi[row][c] = vmlal_u8(vmull_u8(vget_high_u8(l), wl), vget_high_u8(r), wr);
                }
            }
            uint8x16_t a[3], b[3];
            for (int c = 0; c < 3; c++) {
                a[c] = div9round(vaddq_u16(vshlq_n_u16(hlo[0][c], 1), hlo[1][c]),
                                 vaddq_u16(vshlq_n_u16(hhi[0][c], 1), hhi[1][c]));
                b[c] = div9round(vaddq_u16(hlo[1][c], vshlq_n_u16(hlo[2][c], 1)),
                                 vaddq_u16(hhi[1][c], vshlq_n_u16(hhi[2][c], 1)));
            }
            vst1q_u8(out.data() + y * cw + x,
                     vcombine_u8(luma(vget_low_u8(a[0]), vget_low_u8(a[1]), vget_low_u8(a[2])),
                                 luma(vget_high_u8(a[0]), vget_high_u8(a[1]), vget_high_u8(a[2]))));
            vst1q_u8(out.data() + (y + 1) * cw + x,
                     vcombine_u8(luma(vget_low_u8(b[0]), vget_low_u8(b[1]), vget_low_u8(b[2])),
                                 luma(vget_high_u8(b[0]), vget_high_u8(b[1]), vget_high_u8(b[2]))));
            auto r = averageBlock(a[0], b[0]), g = averageBlock(a[1], b[1]), blue = averageBlock(a[2], b[2]);
            if (display) {
                uint8x8x4_t bgra{{blue, g, r, vdup_n_u8(255)}};
                vst4_u8(display + 4 * ((y / 2) * (cw / 2) + x / 2), bgra);
            }
            auto u = vmlal_u8(vdupq_n_u16(32768), blue, vdup_n_u8(112));
            u = vmlsl_u8(u, r, vdup_n_u8(38));
            u = vmlsl_u8(u, g, vdup_n_u8(74));
            auto v = vmlal_u8(vdupq_n_u16(32768), r, vdup_n_u8(112));
            v = vmlsl_u8(v, g, vdup_n_u8(94));
            v = vmlsl_u8(v, blue, vdup_n_u8(18));
            uint8x8x2_t uv{{vrshrn_n_u16(u, 8), vrshrn_n_u16(v, 8)}};
            vst2_u8(out.data() + cw * ch + (y / 2) * cw + x, uv);
        }
}
// One persistent worker plus the caller; identical pixel arithmetic to the baseline.
class AreaWorkers {
    std::barrier<> begin{2}, end{2};
    bool quit = false;
    std::function<void(int)> task;
    std::thread worker;
    std::mutex calls;

  public:
    AreaWorkers()
        : worker([&] {
              pthread_setname_np(pthread_self(), "AreaNV12");
              for (;;) {
                  begin.arrive_and_wait();
                  if (quit)
                      return;
                  task(0);
                  end.arrive_and_wait();
              }
          }) {}
    ~AreaWorkers() {
        quit = true;
        begin.arrive_and_wait();
        worker.join();
    }
    void run(std::function<void(int)> f) {
        std::lock_guard lock(calls);
        task = std::move(f);
        begin.arrive_and_wait();
        task(1);
        end.arrive_and_wait();
        task = nullptr;
    }
};
static void areaNv12(const uint8_t *src, int width, int height, std::vector<uint8_t> &out,
                     uint8_t *display = nullptr) {
    check(width % 24 == 0 && height % 6 == 0, "Area geometry");
    int cw = width * 2 / 3, ch = height * 2 / 3;
    out.resize(cw * ch * 3 / 2);
    int mid = (ch / 2) & ~1;
    static AreaWorkers pool;
    pool.run([&](int side) { areaRows(src, width, cw, ch, out, side ? mid : 0, side ? ch : mid, display); });
}
static void verifyArea() {
    constexpr int w = 96, h = 60, cw = 64, ch = 40;
    std::vector<uint8_t> src(w * h * 3), rgb(cw * ch * 3), actual, expected;
    uint32_t seed = 98765;
    for (int pass = 0; pass < 6; pass++) {
        for (auto &v : src) {
            seed = seed * 1664525u + 1013904223u;
            v = pass == 0 ? 0 : pass == 1 ? 255 : uint8_t(seed >> 24);
        }
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++)
                for (int c = 0; c < 3; c++) {
                    int total = 0;
                    int left = x * 3 / 2, top = y * 3 / 2;
                    for (int dy = 0; dy < 2; dy++)
                        for (int dx = 0; dx < 2; dx++) {
                            int wx = (x % 2 == 0 ? 2 - dx : 1 + dx), wy = (y % 2 == 0 ? 2 - dy : 1 + dy);
                            total += wx * wy * src[((top + dy) * w + left + dx) * 3 + c];
                        }
                    rgb[(y * cw + x) * 3 + c] = (total + 4) / 9;
                }
        areaNv12(src.data(), w, h, actual);
        rgbToNv12Crop(rgb.data(), cw, ch, cw, ch, expected);
        check(actual == expected, "Area SIMD/scalar mismatch");
        std::vector<uint8_t> pixels(cw * ch);
        areaNv12(src.data(), w, h, actual, pixels.data());
        check(actual == expected, "Fused preview changed NV12");
        for (int y = 0; y < ch; y += 2)
            for (int x = 0; x < cw; x += 2)
                for (int k = 0; k < 4; k++) {
                    int sum = 0;
                    if (k < 3)
                        for (int j = 0; j < 2; j++)
                            for (int i = 0; i < 2; i++)
                                sum += rgb[((y + j) * cw + x + i) * 3 + 2 - k];
                    check(pixels[(y / 2) * (cw * 2) + x * 2 + k] == (k == 3 ? 255 : (sum + 2) / 4),
                          "Fused preview mismatch");
                }
    }
    std::cout << "AREA_SIMD_SCALAR_PASS cases=6 input=96x60 output=64x40" << std::endl;
}

// Bounded spatial filter, no cross-frame state. NV12: retain Y edges and bright detail.
// Neighbour differences above threshold are replaced with the centre sample.
static uint8x16_t denoiseBlock(const uint8_t *p, int stride, int step, int threshold, bool shadow) {
    auto c = vld1q_u8(p);
    int offsets[8] = {-step,          step,           -stride,       stride,
                      -stride - step, -stride + step, stride - step, stride + step};
    auto lo = vshll_n_u8(vget_low_u8(c), 2), hi = vshll_n_u8(vget_high_u8(c), 2);
#pragma GCC unroll 8
    for (int i = 0; i < 8; i++) {
        auto n = vld1q_u8(p + offsets[i]);
        n = vbslq_u8(vcleq_u8(vabdq_u8(c, n), vdupq_n_u8(threshold)), n, c);
        auto nl = vmovl_u8(vget_low_u8(n)), nh = vmovl_u8(vget_high_u8(n));
        if (i < 4) {
            nl = vshlq_n_u16(nl, 1);
            nh = vshlq_n_u16(nh, 1);
        }
        lo = vaddq_u16(lo, nl);
        hi = vaddq_u16(hi, nh);
    }
    auto filtered = vcombine_u8(vrshrn_n_u16(lo, 4), vrshrn_n_u16(hi, 4));
    if (!shadow)
        return filtered;
    // Full strength below Y=64, smoothly fade to zero at Y=128.
    auto weight = vminq_u8(vqsubq_u8(vdupq_n_u8(128), c), vdupq_n_u8(64));
    auto blend = [](uint8x8_t a, uint8x8_t b, uint8x8_t w) {
        auto delta = vreinterpretq_s16_u16(vsubl_u8(b, a));
        auto product = vmulq_s16(delta, vreinterpretq_s16_u16(vmovl_u8(w)));
        auto adjusted = vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(a)), vrshrq_n_s16(product, 6));
        return vqmovun_s16(adjusted);
    };
    return vcombine_u8(blend(vget_low_u8(c), vget_low_u8(filtered), vget_low_u8(weight)),
                       blend(vget_high_u8(c), vget_high_u8(filtered), vget_high_u8(weight)));
}
static uint8_t denoiseScalar(const uint8_t *p, int stride, int step, int threshold, bool shadow) {
    int c = *p, total = 4 * c;
    int offsets[8] = {-step,          step,           -stride,       stride,
                      -stride - step, -stride + step, stride - step, stride + step};
    for (int i = 0; i < 8; i++) {
        int n = p[offsets[i]];
        total += (i < 4 ? 2 : 1) * (std::abs(n - c) <= threshold ? n : c);
    }
    int filtered = (total + 8) >> 4;
    if (shadow)
        filtered = c + (((filtered - c) * std::clamp(128 - c, 0, 64) + 32) >> 6);
    return uint8_t(filtered);
}
static void denoisePlane(const uint8_t *src, uint8_t *dst, int w, int h, int step, int threshold, bool shadow,
                         bool neon, int first, int last) {
    (void)h;
    for (int y = first; y < last; y++) {
        int x = step;
        if (neon)
            for (; x + 16 <= w - step; x += 16)
                vst1q_u8(dst + y * w + x, denoiseBlock(src + y * w + x, w, step, threshold, shadow));
        for (; x < w - step; x++)
            dst[y * w + x] = denoiseScalar(src + y * w + x, w, step, threshold, shadow);
    }
}
// Fixed workers are reused across frames; one caller owns each invocation.
class DenoiseWorkers {
    std::barrier<> begin{4}, end{4};
    std::atomic<bool> quit{false};
    std::function<void(int)> task;
    std::array<std::thread, 3> workers;
    std::mutex calls;

  public:
    DenoiseWorkers() {
        for (int i = 0; i < 3; i++)
            workers[i] = std::thread([&, i] {
                for (;;) {
                    begin.arrive_and_wait();
                    if (quit)
                        return;
                    task(i);
                    end.arrive_and_wait();
                }
            });
    }
    ~DenoiseWorkers() {
        quit = true;
        begin.arrive_and_wait();
        for (auto &t : workers)
            t.join();
    }
    void run(std::function<void(int)> f) {
        std::lock_guard lock(calls);
        task = std::move(f);
        begin.arrive_and_wait();
        task(3);
        end.arrive_and_wait();
        task = nullptr;
    }
};
static void denoiseNv12(std::vector<uint8_t> &b, int w, int h, int mode, std::vector<uint8_t> &scratch,
                        bool neon = true) {
    check(w >= 32 && h >= 8 && w % 2 == 0 && h % 2 == 0 && b.size() == size_t(w * h * 3 / 2),
          "Denoise NV12 geometry");
    check(mode >= 0 && mode <= 2, "Denoise mode");
    if (!mode)
        return;
    scratch.assign(b.begin(), b.end());
    auto rows = [&](int side) {
        if (mode == 2)
            denoisePlane(b.data(), scratch.data(), w, h, 1, 12, true, neon, 1 + (h - 2) * side / 4,
                         1 + (h - 2) * (side + 1) / 4);
        denoisePlane(b.data() + w * h, scratch.data() + w * h, w, h / 2, 2, 20, false, neon,
                     1 + (h / 2 - 2) * side / 4, 1 + (h / 2 - 2) * (side + 1) / 4);
    };
    if (neon) {
        static DenoiseWorkers pool;
        pool.run(rows);
    } else {
        for (int i = 0; i < 4; i++)
            rows(i);
    }
    b.swap(scratch);
}
static void verifyDenoise() {
    uint32_t seed = 3234567;
    int cases = 0;
    for (auto size : {std::pair{64, 40}, std::pair{66, 42}, std::pair{32, 8}})
        for (int mode : {1, 2})
            for (int kind = 0; kind < 6; kind++) {
                int w = size.first, h = size.second;
                std::vector<uint8_t> src(w * h * 3 / 2), a, b, sa, sb;
                for (size_t i = 0; i < src.size(); i++) {
                    seed = seed * 1664525u + 1013904223u;
                    src[i] = kind == 0   ? 0
                             : kind == 1 ? 255
                             : kind == 2 ? uint8_t(seed >> 24)
                             : kind == 3 ? uint8_t(48 + (seed % 17))
                             : kind == 4 ? uint8_t((i % w) < size_t(w / 2) ? 40 : 180)
                                         : uint8_t(i % 256);
                }
                a = src;
                b = src;
                denoiseNv12(a, w, h, mode, sa, true);
                denoiseNv12(b, w, h, mode, sb, false);
                check(a == b, "Denoise SIMD/scalar mismatch");
                if (mode == 1)
                    check(std::equal(a.begin(), a.begin() + w * h, src.begin()), "Chroma-only changed luma");
                if (kind <= 1)
                    check(a == src, "Denoise changed flat frame");
                ++cases;
            }
    std::cout << "DENOISE_SIMD_SCALAR_PASS cases=" << cases << std::endl;
}

// Bounded recorder with optional per-video spatial filtering.

// Camera output only. Use the existing system Python/FFmpeg pair with isolated
// imports, a fixed script, positional arguments and no shell. No filter or
// subprocess is added to the recording path.
namespace DaisyTurn {
static constexpr const char *script = R"DAISY(
import os,stat,sys,struct,json,subprocess,tempfile
from pathlib import Path
src=Path(sys.argv[1])
angle,audio=map(int,sys.argv[2:4])
final=Path(sys.argv[4]) if sys.argv[4] else None
assert __debug__ and angle in (0,90,180,270) and audio in (0,1)
os.umask(0o077)
def owned(path):
    s=path.lstat()
    assert stat.S_ISREG(s.st_mode) and s.st_uid==os.getuid() and s.st_nlink==1 and 0<s.st_size<=96*1024**2
    return s
def identity(s):return s.st_dev,s.st_ino,s.st_size,s.st_mtime_ns
def run(args,fd,timeout):
    return subprocess.run(args,stdin=subprocess.DEVNULL,pass_fds=(fd,),stdout=subprocess.PIPE,timeout=timeout,check=True).stdout
def rotate(fd,size):
    def read(start,n,end):
        assert 0<=start<=end-n<=size-n
        b=os.pread(fd,n,start)
        assert len(b)==n
        return b
    def box(region,target):
        at,end=region
        for _ in range(256):
            length,kind=struct.unpack('>I4s',read(at,8,end))
            assert 8<=length<=end-at
            if kind==target:return at+8,at+length
            at+=length
        raise ValueError('MP4 box missing')
    track=box(box((0,size),b'moov'),b'trak')
    p,e=box(box(track,b'mdia'),b'hdlr')
    assert read(p+8,4,e)==b'vide'
    p,e=box(track,b'tkhd')
    ver=read(p,1,e)[0]
    assert ver in (0,1)
    m=p+(52 if ver else 40)
    v=read(m,44,e)
    w,h=struct.unpack('>II',v[36:])
    u=1<<16
    assert (w//u,h//u) in ((1280,720),(1280,736),(1920,1080),(1920,1088)) and w%u==h%u==0
    h=(w//u*9//16)*u
    matrices={0:(u,0,0,u,0,0),90:(0,u,-u,0,h,0),180:(-u,0,0,-u,w,h),270:(0,-u,u,0,0,w)}
    def packed(deg):
        a,b,c,d,x,y=matrices[deg]
        return struct.pack('>9i',a,b,0,c,d,0,x,y,1<<30)
    expected=packed(angle)
    assert v[:36]==packed(0) or (final and v[:36]==expected)
    if expected!=v[:36]:
        assert os.pwrite(fd,expected,m)==36
    assert read(m,44,e)==expected+v[36:]
    os.fsync(fd)
    return w//u,h//u
def finish(path):
    s=owned(path)
    f=os.open(path,os.O_NOFOLLOW|os.O_NONBLOCK|os.O_RDWR)
    try:
        assert identity(os.fstat(f))==identity(s)
        dimensions=rotate(f,s.st_size)
        expected=identity(os.fstat(f))
        fdpath='/proc/self/fd/'+str(f)
        ff=['-v','error','-protocol_whitelist','file','-f','mov']
        streams=json.loads(run(['/usr/bin/ffprobe',*ff,'-show_entries','stream=codec_name,width,height,nb_frames:stream_side_data=rotation','-of','json',fdpath],f,6))['streams']
        assert [x['codec_name'] for x in streams]==['h264']+(['aac'] if audio else [])
        video=streams[0]
        assert (video['width'],video['height'])==dimensions
        rotations=[p['rotation'] for p in video.get('side_data_list',[]) if 'rotation' in p]
        assert rotations==[] and angle==0 or len(rotations)==1 and rotations[0]%360==(-angle)%360
        if final:assert int(video.get('nb_frames',0))>=2
        if audio:
            # Require decoded samples, not merely an AAC descriptor.
            pcm=run(['/usr/bin/ffmpeg','-nostdin',*ff,'-xerror','-i',fdpath,'-map','0:a:0','-frames:a','1','-f','s16le','-'],f,6)
            assert pcm
        if final:
            run(['/usr/bin/ffmpeg','-nostdin',*ff,'-threads','2','-xerror','-i',fdpath,'-frames:v','2','-f','null','-'],f,6)
        assert identity(owned(path))==identity(os.fstat(f))==expected
    finally:os.close(f)
if final is None:finish(src)
else:
    # Preserve the hidden recording on every outcome. Publish only a checked
    # remux. A matrix already present on a recovered clip is never compounded.
    assert src.parent==final.parent and src.name=='.'+final.name+'.part' and not os.path.lexists(final)
    original=identity(owned(src))
    fd=os.open(src,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK)
    try:
        assert identity(os.fstat(fd))==original
        with tempfile.TemporaryDirectory(dir=src.parent,prefix='.daisy-turn-') as name:
            path=Path(name)/'recovered.mp4'
            run(['/usr/bin/ffmpeg','-nostdin','-v','error','-protocol_whitelist','file','-f','mov','-i','/proc/self/fd/'+str(fd),'-map','0:v:0','-map','0:a:0?','-c','copy','-movflags','+faststart','-n',str(path)],fd,8)
            finish(path)
            assert identity(owned(src))==identity(os.fstat(fd))==original
            os.link(path,final)
            d=os.open(src.parent,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)
            try:os.fsync(d)
            finally:os.close(d)
    finally:os.close(fd)
)DAISY";
static bool process(const std::string &path, int angle, bool sound, const std::string &final, int logfd) {
    std::vector<std::string> args{
        "/usr/bin/env", "-u", "LD_LIBRARY_PATH",     "/usr/bin/python3", "-I", "-B", "-c",
        script,         path, std::to_string(angle), sound ? "1" : "0",  final};
    std::vector<char *> av;
    for (auto &s : args)
        av.push_back(s.data());
    av.push_back(nullptr);
    posix_spawn_file_actions_t fa;
    if (posix_spawn_file_actions_init(&fa))
        return false;
    pid_t p = -1;
    int status = 0;
    int rc = logfd >= 0 ? posix_spawn_file_actions_adddup2(&fa, logfd, 2) : 0;
    if (!rc)
        rc = posix_spawn(&p, av[0], &fa, nullptr, av.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc)
        return false;
    pid_t r;
    do {
        r = waitpid(p, &status, 0);
    } while (r < 0 && errno == EINTR);
    return r == p && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
} // namespace DaisyTurn

class VideoRecorder {
    bool native720 = false, ispVideo = false;
    struct Frame {
        uint64_t stamp;
        uint32_t sourceSequence=0;
        std::shared_ptr<std::vector<uint8_t>> rgb;
    };
    std::mutex mutex, producerMutex;
    std::condition_variable cv;
    std::deque<Frame> queue;
    std::thread thread;
    std::vector<std::shared_ptr<std::vector<uint8_t>>> nv12Pool;
    std::string directory, logdir, last, error;
    std::atomic<bool> stopRequested{false};
    int angle = 0, inputWidth = 2008, inputHeight = 1508, profile = 0, cropWidth = 1004, cropHeight = 754;
    unsigned fps = 30;
    bool sound = false;
    int noiseMode = 0;
    std::vector<uint8_t> noiseScratch;
    uint64_t lastAccepted = 0;
    std::atomic<uint64_t> noiseNs{0};
    std::atomic<uint64_t> copyNs{0}, scaleNs{0}, pipeNs{0};
    std::atomic<unsigned> accepted{0};
    // The VFE session owns the CAMSS media graph while frames are streaming.
    // FFmpeg probes *every* /dev/video* before selecting a V4L2 M2M encoder.
    // Keep its device namespace private so probing cannot block on our sensor.
    static std::string venusDevice() {
        std::string node;
        for (int i=0; i<64; ++i) {
            auto id = "video"+std::to_string(i);
            std::ifstream name("/sys/class/video4linux/"+id+"/name");
            std::string line;
            if (!std::getline(name,line) || line!="qcom-venus-encoder") continue;
            std::string candidate = "/dev/"+id;
            struct stat st{};
            check(node.empty() && !lstat(candidate.c_str(),&st) && S_ISCHR(st.st_mode)
                  && access(candidate.c_str(),R_OK|W_OK)==0,"Venus node");
            node=candidate;
        }
        check(!node.empty(),"No Venus encoder");
        return node;
    }
    bool recover(const std::string &clip) {
        if (directory != "/home/user/DCIM/Daisy") return false; // recovery tool is album-specific
        std::vector<std::string> args{"/usr/bin/env",
                                      "-u",
                                      "LD_LIBRARY_PATH",
                                      "/usr/bin/python3",
                                      "-I",
                                      "-B",
                                      "/opt/daisy-photo-app-v1/media.py",
                                      "--salvage",
                                      clip};
        std::vector<char *> av;
        for (auto &s : args)
            av.push_back(s.data());
        av.push_back(nullptr);
        pid_t p = -1;
        int status = 0;
        if (posix_spawn(&p, av[0], nullptr, nullptr, av.data(), environ) != 0)
            return false;
        pid_t r;
        do {
            r = waitpid(p, &status, 0);
        } while (r < 0 && errno == EINTR);
        return r == p && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    void validate(const std::string &path, int logfd) {
        std::vector<std::string> a{"/usr/bin/env",
                                   "-u",
                                   "LD_LIBRARY_PATH",
                                   "/usr/bin/ffmpeg",
                                   "-nostdin",
                                   "-v",
                                   "error",
                                   "-xerror",
                                   "-threads",
                                   "2",
                                   "-i",
                                   path,
                                   "-frames:v",
                                   "1",
                                   "-f",
                                   "null",
                                   "-"};
        std::vector<char *> av;
        for (auto &s : a)
            av.push_back(s.data());
        av.push_back(nullptr);
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, logfd, 2);
        posix_spawn_file_actions_adddup2(&fa, logfd, 1);
        pid_t p = -1;
        int rc = posix_spawn(&p, av[0], &fa, nullptr, av.data(), environ);
        posix_spawn_file_actions_destroy(&fa);
        check(rc == 0, "Video validation start");
        int status = 0;
        uint64_t limit = ns() + 10000000000ULL;
        for (;;) {
            auto r = waitpid(p, &status, WNOHANG);
            if (r == p)
                break;
            if (r < 0 && errno == EINTR)
                continue;
            if (r < 0 || ns() > limit) {
                kill(p, SIGKILL);
                while (waitpid(p, nullptr, 0) < 0 && errno == EINTR) {
                }
                throw std::runtime_error("Video validation timeout");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "Video decode validation failed");
    }
    void put(int fd, const std::vector<uint8_t> &b) {
        size_t offset = 0;
        uint64_t deadline = ns() + 3000000000ULL;
        while (offset < b.size()) {
            check(ns() < deadline, "Video encoder pipe timeout");
            pollfd p{fd, POLLOUT, 0};
            int n = poll(&p, 1, 100);
            if (n < 0 && errno == EINTR)
                continue;
            check(n >= 0, "Video pipe poll");
            if (!n)
                continue;
            check(!(p.revents & (POLLERR | POLLHUP | POLLNVAL)), "Video encoder closed pipe");
            ssize_t sent = write(fd, b.data() + offset, b.size() - offset);
            if (sent < 0 && (errno == EAGAIN || errno == EINTR))
                continue;
            check(sent > 0, "Video encoder write");
            offset += sent;
        }
    }
    void work() {
        pthread_setname_np(pthread_self(), "CameraEncoder");
        int dir = -1, file = -1, log = -1, pipefd[2]{-1, -1};
        pid_t child = -1;
        std::string temp, name, failure;
        bool created = false;
        try {
            dir = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
            check(dir >= 0, "Video directory");
            auto now = ns(CLOCK_REALTIME);
            time_t secs = now / 1000000000;
            tm t{};
            localtime_r(&secs, &t);
            char stamp[48];
            strftime(stamp, sizeof stamp, "VID_%Y%m%d_%H%M%S", &t);
            name = std::string(stamp) + "_" + std::to_string(now % 1000000000) + ".mp4";
            temp = "." + name + ".part";
            file = openat(dir, temp.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            check(file >= 0, "Create video file");
            created = true;
            log = open((logdir + "/" + name + ".log").c_str(),
                       O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            check(log >= 0, "Create video log");
            check(pipe2(pipefd, O_CLOEXEC) == 0, "Create encoder pipe");
            const int physical = native720 ? 0 : angle;
            std::string filter = profile == 2   ? "scale=1920:1080:flags=bilinear"
                                 : profile == 1 ? "scale=1280:720:flags=bilinear"
                                                : "scale=1024:768:flags=bilinear";
            if (physical == 90)
                filter += ",transpose=clock";
            else if (physical == 270)
                filter += ",transpose=cclock";
            else if (physical == 180)
                filter += ",hflip,vflip";
            if (profile)
                filter += ",pad=ceil(iw/128)*128:ceil(ih/32)*32:0:0";
            filter += ",format=nv12";
            // Keep the 32-frame upstream NV12 queue independent of both Venus queues.
            // The 32-slot V4L2 capture pool stopped completing buffers even on a still.
            std::ifstream pm("/sys/bus/platform/devices/1d00000.venus/power/runtime_status");
            std::string state;
            pm >> state;
            check(state != "error", "Venus unavailable");
            std::cout << "VIDEO_CODEC venus input=8 capture=12" << std::endl;
            std::vector<std::string> args{"/usr/bin/env",
                                          "-u",
                                          "LD_LIBRARY_PATH",
                                          "/usr/bin/ffmpeg",
                                          "-hide_banner",
                                          "-nostdin",
                                          "-loglevel",
                                          "warning",
                                          "-filter_threads",
                                          "2",
                                          "-probesize",
                                          "32",
                                          "-analyzeduration",
                                          "0",
                                          "-threads",
                                          "1",
                                          "-f",
                                          "rawvideo",
                                          "-pixel_format",
                                          "nv12",
                                          "-video_size",
                                          std::to_string(cropWidth) + "x" + std::to_string(cropHeight),
                                          "-framerate",
                                          std::to_string(fps),
                                          "-i",
                                          "pipe:0",
                                          "-an",
                                          "-vf",
                                          filter,
                                          "-c:v",
                                          "h264_v4l2m2m",
                                          "-num_output_buffers",
                                          "8",
                                          "-num_capture_buffers",
                                          "12",
                                          "-b:v",
                                          profile == 2   ? "10000k"
                                          : profile == 1 ? "6000k"
                                                         : "3500k",
                                          "-g",
                                          std::to_string(fps),
                                          "-f",
                                          "mp4",
                                          "-movflags",
                                          "+frag_keyframe+delay_moov",
                                          "-frag_duration",
                                          "100000",
                                          "pipe:1"};
            if (profile) {
                auto position = std::find(args.begin(), args.end(), "-g");
                check(position != args.end(), "Video crop argument");
                std::vector<std::string> meta{"-bsf:v", std::string("h264_metadata:")};
                int targetW = physical % 180 ? (profile == 2 ? 1080 : 720) : (profile == 2 ? 1920 : 1280);
                int targetH = physical % 180 ? (profile == 2 ? 1920 : 1280) : (profile == 2 ? 1080 : 720);
                meta[1] = "h264_metadata=crop_left=0:crop_top=0:crop_right=" +
                          std::to_string((targetW + 127) / 128 * 128 - targetW) +
                          ":crop_bottom=" + std::to_string((targetH + 31) / 32 * 32 - targetH);
                args.insert(position, meta.begin(), meta.end());
            }
            if (sound) {
                auto noAudio = std::find(args.begin(), args.end(), "-an");
                check(noAudio != args.end(), "Audio argument insertion");
                noAudio = args.erase(noAudio);
                std::vector<std::string> input{"-thread_queue_size",
                                               "64",
                                               "-f",
                                               "pulse",
                                               "-sample_rate",
                                               "44100",
                                               "-channels",
                                               "1",
                                               "-fragment_size",
                                               "1764",
                                               "-i",
                                               "alsa_input.platform-c051000.sound-card.HiFi__Mic1__source",
                                               "-map",
                                               "0:v:0",
                                               "-map",
                                               "1:a:0",
                                               "-c:a",
                                               "aac",
                                               "-b:a",
                                               "96k",
                                               "-ar",
                                               "44100",
                                               "-ac",
                                               "1",
                                               "-af",
                                               "aresample=async=1:first_pts=0",
                                               "-shortest",
                                               "-shortest_buf_duration",
                                               "0.10",
                                               "-max_interleave_delta",
                                               "100000"};
                args.insert(noAudio, input.begin(), input.end());
            }
            if (ispVideo) {
                auto node=venusDevice();
                // All output goes to the pre-opened descriptors. No album writes from FFmpeg.
                args.insert(args.begin()+3, {"/usr/bin/bwrap", "--ro-bind", "/", "/",
                    "--dev", "/dev", "--dev-bind", node, node, "--die-with-parent", "--"});
            }
            std::vector<char *> argv;
            for (auto &s : args)
                argv.push_back(s.data());
            argv.push_back(nullptr);
            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_adddup2(&actions, pipefd[0], 0);
            posix_spawn_file_actions_adddup2(&actions, file, 1);
            posix_spawn_file_actions_adddup2(&actions, log, 2);
            int spawned = posix_spawn(&child, argv[0], &actions, nullptr, argv.data(), environ);
            posix_spawn_file_actions_destroy(&actions);
            check(spawned == 0, "Start video encoder");
            close(pipefd[0]);
            pipefd[0] = -1;
            close(log);
            log = -1;
            check(fcntl(pipefd[1], F_SETFL, O_NONBLOCK) == 0, "Nonblocking video pipe");
            uint64_t first = 0;
            uint32_t firstSequence = 0;
            long long previous = -1;
            std::shared_ptr<std::vector<uint8_t>> old;
            std::vector<std::array<uint64_t, 6>> timing;
            timing.reserve(4096);
            std::cout << "VIDEO_BEGIN profile=" << profile << " input=" << inputWidth << "x" << inputHeight
                      << " fps=" << fps << " denoise=" << noiseMode << " crop=" << cropWidth << "x"
                      << cropHeight << " angle=" << angle << std::endl;
            for (;;) {
                Frame frame;
                {
                    std::unique_lock lock(mutex);
                    cv.wait_for(lock, std::chrono::milliseconds(200),
                                [&] { return stopRequested || !queue.empty(); });
                    if (queue.empty()) {
                        if (stopRequested)
                            break;
                        continue;
                    }
                    frame = std::move(queue.front());
                    queue.pop_front();
                }
                if (!first) {
                    first = frame.stamp;
                    firstSequence = frame.sourceSequence;
                    startedAt = ns();
                }
                check(frame.stamp >= first, "Video timestamp reversed");
                // ISP numbers are verified against hardware counters before delivery.
                // Varying USB/CPU scheduling must not discard a real frame. Fill only true gaps.
                check(!ispVideo || (firstSequence && frame.sourceSequence >= firstSequence),
                      "Video sequence reversed");
                long long index = ispVideo ? static_cast<long long>(frame.sourceSequence - firstSequence)
                    : std::llround(double(frame.stamp - first) * fps / 1e9);
                if (index <= previous) {
                    ++resampled;
                    continue;
                }
                check(index - previous <= 2 * fps, "Video source stalled");
                while (previous >= 0 && previous + 1 < index) {
                    auto t = ns();
                    check(bool(old), "Previous video frame");
                    put(pipefd[1], *old);
                    pipeNs += ns() - t;
                    ++previous;
                    ++duplicates;
                    ++encoded;
                }
                auto scaled = ns();
                auto &small = *frame.rgb;
                check(small.size() == size_t(cropWidth * cropHeight * 3 / 2), "NV12 queue size");
                auto scaleElapsed = ns() - scaled;
                auto nt = ns();
                denoiseNv12(small, cropWidth, cropHeight, noiseMode, noiseScratch);
                noiseNs += ns() - nt;
                auto t = ns();
                put(pipefd[1], small);
                pipeNs += ns() - t;
                previous = index;
                old = std::move(frame.rgb);
                ++encoded;
                check(timing.size() < 4096, "Timing bound");
                timing.push_back({frame.stamp, uint64_t(index), scaleElapsed, ns() - t, dropped.load(),
                                  duplicates.load()});
            }
            close(pipefd[1]);
            pipefd[1] = -1;
            int status = 0;
            uint64_t until = ns() + 8000000000ULL;
            for (;;) {
                auto r = waitpid(child, &status, WNOHANG);
                check(r >= 0, "Wait video encoder");
                if (r == child) {
                    child = -1;
                    break;
                }
                check(ns() < until, "Video finalization timeout");
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            check(WIFEXITED(status) && WEXITSTATUS(status) == 0 && encoded > 0, "Video encoder failed");
            check(fsync(file) == 0, "Video flush failed");
            close(file);
            file = -1;
            log = open((logdir + "/" + name + ".log").c_str(), O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW);
            check(log >= 0, "Validation log");
            struct stat original{};
            if (native720) {
                check(DaisyTurn::process(directory + "/" + temp, angle, sound, "", log),
                      "Video orientation or audio failed");
                check(!fstatat(dir, temp.c_str(), &original, AT_SYMLINK_NOFOLLOW) &&
                          S_ISREG(original.st_mode) && original.st_nlink == 1,
                      "Video temp file");
            }
            validate(directory + "/" + temp, log);
            close(log);
            log = -1;
            if (native720) {
                struct stat target{};
                check(!fstatat(dir, temp.c_str(), &target, AT_SYMLINK_NOFOLLOW) && S_ISREG(target.st_mode) &&
                          target.st_nlink == 1 && target.st_ino == original.st_ino &&
                          target.st_dev == original.st_dev && target.st_size == original.st_size &&
                          target.st_mtim.tv_sec == original.st_mtim.tv_sec &&
                          target.st_mtim.tv_nsec == original.st_mtim.tv_nsec,
                      "Video temp changed");
            }
            check(linkat(dir, temp.c_str(), dir, name.c_str(), 0) == 0, "Video publication failed");
            check(unlinkat(dir, temp.c_str(), 0) == 0 && fsync(dir) == 0, "Video directory flush");
            {
                std::ofstream f(logdir + "/" + name + ".frames.csv");
                check(bool(f), "Video timing log");
                f << "sensor_ns,output_index,scale_ns,pipe_ns,dropped,duplicates\n";
                for (auto &r : timing)
                    f << r[0] << ',' << r[1] << ',' << r[2] << ',' << r[3] << ',' << r[4] << ',' << r[5]
                      << '\n';
                check(bool(f), "Video timing save");
            }
            std::cout << "VIDEO " << name << " frames=" << encoded << " dropped=" << dropped
                      << " duplicates=" << duplicates << " resampled=" << resampled
                      << " accepted=" << accepted << " fps=" << fps << " denoise_ms=" << double(noiseNs) / 1e6
                      << " copy_ms=" << double(copyNs) / 1e6 << " scale_ms=" << double(scaleNs) / 1e6
                      << " pipe_ms=" << double(pipeNs) / 1e6 << std::endl;
        } catch (const std::exception &e) {
            failure = e.what();
            std::cerr << "VIDEO_ERROR " << failure << std::endl;
        }
        active = false;
        stopRequested = true;
        for (int fd : pipefd)
            if (fd >= 0)
                close(fd);
        if (log >= 0)
            close(log);
        if (file >= 0)
            close(file);
        if (child > 0) {
            kill(child, SIGKILL);
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
            }
        }
        // Retain the original .part. A validated playable prefix is explicitly partial.
        if (created && !failure.empty() && encoded > 1 &&
            (native720 ? DaisyTurn::process(directory + "/" + temp, angle, sound, directory + "/" + name, -1)
                       : recover(name))) {
            std::lock_guard lock(mutex);
            last = name;
            failure = "Recovered partial video";
            ++saved;
        }
        if (dir >= 0)
            close(dir);
        {
            std::lock_guard lock(mutex);
            queue.clear();
            error = failure;
            if (failure.empty()) {
                last = name;
                ++saved;
            }
        }
        busy = false;
    }

  public:
    std::atomic<bool> active{false}, busy{false};
    std::atomic<unsigned> encoded{0}, dropped{0}, duplicates{0}, resampled{0}, saved{0};
    std::atomic<uint64_t> startedAt{0};
    VideoRecorder(std::string path, std::string state)
        : directory(std::move(path)), logdir(std::move(state)) {}
    ~VideoRecorder() {
        stop();
        if (thread.joinable())
            thread.join();
    }
    unsigned frameRate() const {
        return fps;
    }
    int rotation() const {
        return angle;
    }
    bool start(int rotation, bool withAudio, int width = 2008, int height = 1508, int quality = 0,
               unsigned rate = 30, bool noise = false, bool front = false, bool fromIsp = false) {
        check(quality >= 0 && quality <= 2 && !(width == 1288 && quality == 2), "Video profile");
        check(fromIsp ? ((width==1280 && height==960 && quality==1) ||
                         (width==1920 && height==1440 && quality==2 && !front)) :
                  ((width == 2008 && height == 1508) || (width == 1288 && height == 972) ||
                  (width == 1920 && height == 1080)),
              "Video source size");
        check(rate == 30 || (rate == 60 && !front && (fromIsp || (quality==1 && width==1920))), "Video rate");
        if (busy)
            return false;
        if (thread.joinable())
            thread.join();
        std::lock_guard producerLock(producerMutex);
        {
            std::lock_guard lock(mutex);
            queue.clear();
            error.clear();
            lastAccepted = 0;
        }
        ispVideo = fromIsp;
        native720 = !front && rate == 60 && (fromIsp || (quality==1 && width==1920 && height==1080));
        angle = rotation;
        inputWidth = width;
        inputHeight = height;
        profile = quality;
        fps = rate;
        noiseMode = noise ? 2 : 0;
        cropWidth = profile == 1 ? 1280 : profile == 2 ? 1920 : width == 1288 ? 1288 : 1004;
        cropHeight = profile == 1 ? 720 : profile == 2 ? 1080 : width == 1288 ? 972 : 754;
        nv12Pool.clear();
        if (rate == 60 || fromIsp) {
            // Absorb the first half-second while ffmpeg and audio start.
            // Only the app's 720p NV12 staging pool changes. Preserve the
            // separate Venus queues, encoder timebase and 1080p RAM budget.
            const int capacity = fromIsp ? (rate==60 ? 32 : (cropWidth==1280 ? 18 : 12)) : 36;
            nv12Pool.reserve(capacity);
            for (int i = 0; i < capacity; i++)
                nv12Pool.push_back(std::make_shared<std::vector<uint8_t>>(cropWidth * cropHeight * 3 / 2));
        }
        sound = withAudio;
        encoded = 0;
        dropped = 0;
        duplicates = 0;
        resampled = 0;
        accepted = 0;
        copyNs = 0;
        scaleNs = 0;
        pipeNs = 0;
        noiseNs = 0;
        startedAt = 0;
        stopRequested = false;
        busy = true;
        active = true;
        thread = std::thread(&VideoRecorder::work, this);
        return true;
    }
    // Crop even rows from each plane and keep NV12 intact for Venus.
    bool offerIsp(const uint8_t *pixels, int width, int height, uint64_t stamp, uint32_t sequence) {
        if (!active) return false;
        std::lock_guard producerLock(producerMutex);
        if (!active) return false;
        check(width == inputWidth && height == inputHeight && cropWidth == width &&
              cropHeight == width/16*9, "ISP recording geometry");
        std::shared_ptr<std::vector<uint8_t>> frame;
        for (auto &slot : nv12Pool) if(slot.use_count()==1) {frame=slot; break;}
        if(!frame) {
            ++dropped;
            return false;
        }
        auto t = ns();
        daisy_isp::crop(pixels, width, height, *frame);
        copyNs += ns() - t;
        offer(std::move(frame), stamp, sequence);
        return true;
    }
    bool convertAndOffer(const uint8_t *p, unsigned width, unsigned height, unsigned stride, uint64_t stamp,
                         uint8_t *display) {
        if (!active)
            return false;
        std::lock_guard producerLock(producerMutex);
        if (!active)
            return false;
        check(width == unsigned(inputWidth) && height == unsigned(inputHeight) && stride == width * 3,
              "Packed video input");
        auto t = ns();
        std::shared_ptr<std::vector<uint8_t>> nv;
        if (nv12Pool.empty())
            nv = std::make_shared<std::vector<uint8_t>>();
        else {
            for (auto &p : nv12Pool)
                if (p.use_count() == 1) {
                    nv = p;
                    break;
                }
            if (!nv) {
                ++dropped;
                return false;
            }
        }
        if (width == 1920 && profile == 1)
            areaNv12(p, 1920, 1080, *nv, display);
        else if (profile || width == 1288)
            rgbToNv12Crop(p, width, height, cropWidth, cropHeight, *nv);
        else {
            std::vector<uint8_t> rgb(1004 * 754 * 3);
            downsampleRGB(p, stride, rgb.data());
            rgbToNv12Crop(rgb.data(), 1004, 754, 1004, 754, *nv);
        }
        scaleNs += ns() - t;
        offer(std::move(nv), stamp);
        return true;
    }
    void stop() {
        active = false;
        stopRequested = true;
        cv.notify_one();
    }
    void offer(std::shared_ptr<std::vector<uint8_t>> pixels, uint64_t stamp, uint32_t sequence=0) {
        if (!active)
            return;
        if (startedAt && ns() - startedAt > (profile ? 60000000000ULL : 120000000000ULL)) {
            stop();
            return;
        }
        // The consumer holds this mutex only to move queue entries, never during scaling/I/O.
        std::unique_lock lock(mutex);
        if (!active)
            return;
        if (queue.size() >= 32) {
            ++dropped;
            return;
        }
        if (!ispVideo && lastAccepted && stamp - lastAccepted < 900000000ULL / fps)
            return;
        lastAccepted = stamp;
        auto t = ns();
        Frame f;
        f.stamp = stamp;
        f.sourceSequence = sequence;
        f.rgb = std::move(pixels);
        queue.push_back(std::move(f));
        copyNs += ns() - t;
        ++accepted;
        lock.unlock();
        cv.notify_one();
    }
    std::pair<std::string, std::string> result() {
        std::lock_guard lock(mutex);
        return {last, error};
    }
};

// Packed BGRA memory matches SDL_PIXELFORMAT_ARGB8888 on Daisy (LE).
// Outside recording there is no 720p conversion to piggyback on.
static void directDisplay(const uint8_t *src, unsigned stride, unsigned w, unsigned h, uint8_t *dst) {
    static_assert(SDL_BYTEORDER == SDL_LIL_ENDIAN);
    const uint8_t indices[16] = {2, 1, 0, 255, 11, 10, 9, 255, 20, 19, 18, 255, 29, 28, 27, 255};
    const auto select = vld1q_u8(indices), alpha = vreinterpretq_u8_u32(vdupq_n_u32(0xff000000u));
    for (unsigned y = 0; y < h; ++y) {
        auto p = src + y * 3 * stride;
        auto q = dst + y * w * 4;
        unsigned x = 0;
        for (; x + 4 <= w; x += 4) {
            uint8x16x2_t t{{vld1q_u8(p + x * 9), vld1q_u8(p + x * 9 + 16)}};
            vst1q_u8(q + x * 4, vorrq_u8(vqtbl2q_u8(t, select), alpha));
        }
        for (; x < w; ++x) {
            for (unsigned c = 0; c < 3; c++)
                q[4 * x + c] = p[9 * x + 2 - c];
            q[4 * x + 3] = 255;
        }
    }
}
static void verifyDisplay() {
    for (unsigned w : {3u, 4u, 31u, 640u}) {
        unsigned h = 21, stride = w * 9 + 16;
        std::vector<uint8_t> in(h * 3 * stride), out(w * h * 4);
        for (unsigned j = 0; j < in.size(); j++)
            in[j] = uint8_t(137 * j + 51);
        directDisplay(in.data(), stride, w, h, out.data());
        for (unsigned y = 0; y < h; y++)
            for (unsigned x = 0; x < w; x++)
                for (unsigned k = 0; k < 4; k++)
                    check(out[4 * (y * w + x) + k] == (k == 3 ? 255 : in[3 * y * stride + 9 * x + 2 - k]),
                          "Display sample mismatch");
    }
    std::cout << "DISPLAY_PACK_PASS direct=4 fused=6" << std::endl;
}

static void smallPreview(const uint8_t *src, unsigned stride, unsigned w, unsigned h, unsigned div,
                         std::vector<uint8_t> &out) {
    check(div == 2 || div == 3, "Preview divisor");
    out.resize(w * h * 3);
    const uint8_t selected[16] = {0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, 42, 45};
    auto index = vld1q_u8(selected);
    for (unsigned y = 0; y < h; y++) {
        auto row = src + y * div * stride;
        auto dst = out.data() + y * w * 3;
        unsigned x = 0;
        for (; x + 16 <= w; x += 16) {
            auto p = row + x * div * 3;
            auto a = vld3q_u8(p), b = vld3q_u8(p + 48);
            uint8x16x3_t pixel;
            if (div == 3) {
                auto c = vld3q_u8(p + 96);
                for (int k = 0; k < 3; k++) {
                    uint8x16x3_t table{{a.val[k], b.val[k], c.val[k]}};
                    pixel.val[k] = vqtbl3q_u8(table, index);
                }
            } else
                for (int k = 0; k < 3; k++)
                    pixel.val[k] = vuzp1q_u8(a.val[k], b.val[k]);
            vst3q_u8(dst + x * 3, pixel);
        }
        for (; x < w; x++)
            std::memcpy(dst + x * 3, row + x * div * 3, 3);
    }
}
static void verifyPreview() {
    uint32_t seed = 4321;
    for (unsigned div : {2u, 3u}) {
        unsigned sw = div == 2 ? 100 : 96, sh = 60, w = sw / div, h = sh / div, stride = sw * 3 + 16;
        std::vector<uint8_t> src(stride * sh), actual, expected(w * h * 3);
        for (int pass = 0; pass < 4; pass++) {
            for (auto &v : src) {
                seed = seed * 1664525u + 1013904223u;
                v = pass == 0 ? 0 : pass == 1 ? 255 : uint8_t(seed >> 24);
            }
            smallPreview(src.data(), stride, w, h, div, actual);
            for (unsigned y = 0; y < h; y++)
                for (unsigned x = 0; x < w; x++)
                    for (unsigned k = 0; k < 3; k++)
                        expected[(y * w + x) * 3 + k] = src[y * div * stride + x * div * 3 + k];
            check(actual == expected, "Preview SIMD/scalar mismatch");
        }
    }
    std::cout << "PREVIEW_SIMD_SCALAR_PASS cases=8 includes_padded_stride_and_tail" << std::endl;
}

struct Mapping {
    void *base;
    size_t length;
    const uint8_t *pixels;
    int fd;
};
struct Sample {
    int dac;
    Metric m;
};
class CameraEngine {
    CameraManager manager;
    std::shared_ptr<Camera> camera;
    std::unique_ptr<CameraConfiguration> configuration;
    std::unique_ptr<FrameBufferAllocator> allocator;
    std::vector<std::unique_ptr<Request>> requests;
    std::map<FrameBuffer *, Mapping> maps;
    Stream *stream = nullptr;
    bool fastVideo = false, hdPreview = false;
    uint64_t nextPreviewCopy = 0;
    std::mutex convertMutex;
    std::condition_variable convertCv;
    std::deque<Request *> pendingRequests;
    std::thread converter;
    bool converterDone = false;
    bool front = false, managerStarted = false, acquired = false, started = false, manual = false,
         haveSequence = false, saveAfter = false, verification = false;
    int lens = -1, dac = 393, initial = 393, exposure = 0, shotAngle = 0;
    float gain = 1;
    bool fullCapture = false;
    unsigned streamFrames = 0, settledFrames = 0;
    uint64_t fullBegin = 0, shotBegin = 0;
    unsigned count = 0, movedFrame = 0, lockedFrame = 0, previousSequence = 0;
    uint64_t afBegin = 0, moveTime = 0, lastTimestamp = 0;
    clockid_t sensorClock = CLOCK_MONOTONIC;
    std::string phase = "warmup", error;
    std::mutex viewMutex, errorMutex;
    std::shared_ptr<std::vector<uint8_t>> view;
    std::vector<std::shared_ptr<std::vector<uint8_t>>> framePool;
    bool viewReady = false;
    std::vector<int> positions;
    size_t position = 0;
    std::vector<Sample> samples;
    std::vector<Metric> pending;
    Writer &writer;
    VideoRecorder &video;
    std::atomic<bool> stopping{false}, draining{false};
    std::atomic<int> inFlight{0};
    std::atomic<int> action{0}, requestedAngle{0}, switchRequest{0};
    std::atomic<bool> requestedFull{true};
    float frontRed = 1.f, frontBlue = 1.f;
    bool haveFrontColour = false;
#include "isp_capture.inc"
    void controls(ControlList &c) {
        if (front) {
            c.set(controls::AwbEnable, !manual);
            c.set(controls::AeEnable, !manual);
            if (manual) {
                c.set(controls::ColourGains, {frontRed, frontBlue});
                c.set(controls::ExposureTime, exposure);
                c.set(controls::AnalogueGain, gain);
            }
            c.set(controls::Gamma, 2.2f);
            c.set(controls::FrameDurationLimits, {int64_t(33666), int64_t(33666)});
            check(c.get(controls::FrameDurationLimits.id()).type() == ControlTypeInteger64,
                  "Frame duration control type");
            return;
        }
        c.set(controls::AwbEnable, false);
        c.set(controls::ColourGains, {1.3f, 2.6f});
        c.set(controls::Gamma, 2.6f);
        bool locked = manual || (video.active && freezeVideoAe.load());
        c.set(controls::AeEnable, !locked);
        if (locked) {
            c.set(controls::ExposureTime, exposure);
            c.set(controls::AnalogueGain, gain);
        }
    }
    void copy(std::vector<uint8_t> &dest, const uint8_t *p) {
        auto &c = configuration->at(0);
        dest.resize(c.size.width * c.size.height * 3);
        for (unsigned y = 0; y < c.size.height; y++)
            std::memcpy(dest.data() + y * c.size.width * 3, p + y * c.stride, c.size.width * 3);
    }
    void move(int value) {
        check(value >= 262 && value <= 524, "Focus range");
        v4l2_control c{};
        c.id = V4L2_CID_FOCUS_ABSOLUTE;
        c.value = value;
        check(ioctl(lens, VIDIOC_S_CTRL, &c) == 0, "Focus ioctl failed");
        dac = value;
        focusValue = value;
        moveTime = ns(sensorClock);
        movedFrame = count;
        pending.clear();
    }
    const Sample *best() {
        const Sample *b = nullptr;
        for (auto &s : samples)
            if (s.m.usable && (!b || s.m.score > b->m.score))
                b = &s;
        return b;
    }
    void endAF(const uint8_t *p, bool good) {
        if (saveAfter && requestedFull) {
            focusGood = good;
            ++afCount;
            saveAfter = false;
            phase = "switching-full";
            ready = false;
            switchRequest = 1;
            std::cout << "AF_FOR_FULL focus=" << dac << " usable=" << good
                      << " seconds=" << double(ns() - afBegin) / 1e9 << " exposure_us=" << exposure
                      << " gain=" << gain << std::endl;
            return;
        }
        if (saveAfter) {
            std::vector<uint8_t> pixels;
            copy(pixels, p);
            check(writer.submit(std::move(pixels), shotAngle), "Photo writer busy");
        }
        std::cout << "AF selected=" << dac << " usable=" << good
                  << " seconds=" << double(ns() - afBegin) / 1e9 << " photo=" << saveAfter << std::endl;
        focusGood = good;
        phase = "idle";
        manual = false;
        busy = false;
        ++afCount;
        saveAfter = false;
    }
    void measure(const uint8_t *p) {
        auto &c = configuration->at(0);
        pending.push_back(metric(p, c.size.width, c.size.height, c.stride));
        if (pending.size() < 3)
            return;
        std::sort(pending.begin(), pending.end(), [](auto &a, auto &b) { return a.score < b.score; });
        auto m = pending[1];
        if (verification) {
            auto b = best();
            bool good = b && m.usable && m.score > b->m.score * .75 && m.score < b->m.score * 1.35;
            endAF(p, good);
            return;
        }
        samples.push_back({dac, m});
        std::cout << "SAMPLE " << dac << " " << m.score << " " << m.usable << std::endl;
        if (++position < positions.size()) {
            move(positions[position]);
            return;
        }
        if (phase == "coarse") {
            auto b = best();
            if (b) {
                int value = b->dac;
                positions.clear();
                for (int v : {value - 16, value + 16})
                    if (v >= 262 && v <= 524 &&
                        std::none_of(samples.begin(), samples.end(), [&](auto &s) { return s.dac == v; }))
                        positions.push_back(v);
                position = 0;
                phase = "fine";
                if (!positions.empty()) {
                    move(positions[0]);
                    return;
                }
            }
        }
        verification = true;
        auto b = best();
        move(b ? b->dac : initial);
    }
    void queue(Request *r) {
        ++inFlight;
        int rc = camera->queueRequest(r);
        if (rc) {
            --inFlight;
            check(false, "Camera request queue failed");
        }
    }
    void drain() {
        draining = true;
        auto deadline = ns() + 3000000000ULL;
        while (inFlight > 0 && ns() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        std::cout << "REQUEST_DRAIN remaining=" << inFlight << std::endl;
    }
    void complete(Request *r) {
        {
            std::lock_guard lock(convertMutex);
            pendingRequests.push_back(r);
        }
        convertCv.notify_one();
    }
    void convertLoop() {
        pthread_setname_np(pthread_self(), "CameraConvert");
        for (;;) {
            Request *r = nullptr;
            {
                std::unique_lock lock(convertMutex);
                convertCv.wait(lock, [&] { return converterDone || !pendingRequests.empty(); });
                if (pendingRequests.empty())
                    return;
                r = pendingRequests.front();
                pendingRequests.pop_front();
            }
            process(r);
        }
    }
    void stopConverter() {
        {
            std::lock_guard lock(convertMutex);
            converterDone = true;
        }
        convertCv.notify_all();
        if (converter.joinable())
            converter.join();
    }
    void process(Request *r) {
        struct Completion {
            std::atomic<int> &n;
            ~Completion() {
                --n;
            }
        } completion{inFlight};
        if (stopping || draining || failed || r->status() == Request::RequestCancelled)
            return;
        try {
            ++count;
            ++streamFrames;
            frameCount = count;
            if (fullCapture)
                ++fullFrames;
            else
                ++previewFrames;
            auto *b = r->buffers().at(stream);
            auto &fm = b->metadata();
            check(fm.status == FrameMetadata::FrameSuccess, "Bad camera frame");
            auto st = r->metadata().get(controls::SensorTimestamp);
            auto ex = r->metadata().get(controls::ExposureTime);
            auto ag = r->metadata().get(controls::AnalogueGain);
            check(st && ex && ag, "Camera metadata missing");
            uint64_t stamp = *st;
            if (front && !manual) {
                auto colour = r->metadata().get(controls::ColourGains);
                if (colour && (*colour)[0] > 0 && (*colour)[1] > 0) {
                    frontRed = (*colour)[0];
                    frontBlue = (*colour)[1];
                    haveFrontColour = true;
                }
            }
            if (front && count % 60 == 0) {
                auto colour = r->metadata().get(controls::ColourGains);
                std::cout << "FRONT_META exposure_us=" << *ex << " gain=" << *ag;
                if (colour)
                    std::cout << " red=" << (*colour)[0] << " blue=" << (*colour)[1];
                std::cout << std::endl;
            }
            if (count == 1) {
                auto mono = ns(), boot = ns(CLOCK_BOOTTIME);
                sensorClock = std::llabs((long long)(stamp - mono)) <= std::llabs((long long)(stamp - boot))
                                  ? CLOCK_MONOTONIC
                                  : CLOCK_BOOTTIME;
            }
            check(!lastTimestamp || stamp > lastTimestamp, "Camera timestamp reversed");
            if (lastTimestamp) {
                auto gap = stamp - lastTimestamp;
                if (gap > maxGap.load())
                    maxGap = gap;
            }
            lastTimestamp = stamp;
            lastFrameAt = ns();
            if (haveSequence && fm.sequence != previousSequence + 1)
                gaps += fm.sequence > previousSequence ? fm.sequence - previousSequence - 1 : 1;
            haveSequence = true;
            previousSequence = fm.sequence;
            if (streamFrames >= 45 && phase == "warmup") {
                phase = "idle";
                ready = true;
            }
            if (phase == "preview-return" && streamFrames >= 8) {
                phase = "idle";
                manual = false;
                busy = false;
                ready = true;
                std::cout << "PREVIEW_RETURN focus=" << dac
                          << " total_shot_seconds=" << double(ns() - shotBegin) / 1e9 << std::endl;
            }
            if (phase == "idle") {
                int wanted = action.exchange(0);
                if (front && wanted == 2) {
                    shotBegin = ns();
                    shotAngle = requestedAngle;
                    exposure = *ex;
                    gain = *ag;
                    check(haveFrontColour, "Front white balance not ready");
                    manual = true;
                    phase = "switching-full";
                    ready = false;
                    busy = true;
                    switchRequest = 1;
                    wanted = 0;
                    std::cout << "FRONT_FULL_REQUEST exposure_us=" << exposure << " gain=" << gain
                              << " red=" << frontRed << " blue=" << frontBlue << std::endl;
                }
                if (wanted) {
                    if (wanted == 2)
                        shotBegin = ns();
                    saveAfter = wanted == 2;
                    shotAngle = requestedAngle;
                    initial = dac;
                    exposure = *ex;
                    gain = *ag;
                    manual = true;
                    lockedFrame = count;
                    phase = "locking";
                    busy = true;
                    focusGood = false;
                }
            }
            if (phase == "locking" && count >= lockedFrame + 20) {
                afBegin = ns();
                phase = "coarse";
                positions.clear();
                for (int v : {dac, 393, 262, 328, 459, 524})
                    if (std::find(positions.begin(), positions.end(), v) == positions.end())
                        positions.push_back(v);
                position = 0;
                samples.clear();
                verification = false;
                move(dac);
            }
            auto &m = maps.at(b);
            dma_buf_sync sync{};
            sync.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
            check(ioctl(m.fd, DMA_BUF_IOCTL_SYNC, &sync) == 0, "DMA read begin");
            try {
                if (fullCapture && phase == "full-wait") {
                    bool aligned =
                        std::abs(double(*ex) / exposure - 1) < .05 && std::abs(double(*ag) / gain - 1) < .05;
                    settledFrames = aligned ? settledFrames + 1 : 0;
                    if (streamFrames >= 10 && settledFrames >= 3) {
                        std::vector<uint8_t> full;
                        copy(full, m.pixels);
                        auto &cfg = configuration->at(0);
                        check(
                            writer.submit(std::move(full), shotAngle, cfg.size.width, cfg.size.height, front),
                            "Full photo writer busy");
                        ++fullShots;
                        phase = "returning-preview";
                        switchRequest = -1;
                        std::cout << "FULL_PHOTO focus=" << dac << " exposure_us=" << *ex << " gain=" << *ag
                                  << " frames=" << streamFrames
                                  << " switch_capture_seconds=" << double(ns() - fullBegin) / 1e9
                                  << std::endl;
                    } else
                        check(ns() - fullBegin < 7000000000ULL, "Full-photo controls did not settle");
                }
                if ((phase == "coarse" || phase == "fine") && count >= movedFrame + 8 &&
                    stamp >= moveTime + 120000000ULL) {
                    if (std::abs(double(*ex) / exposure - 1) < .05 && std::abs(double(*ag) / gain - 1) < .05)
                        measure(m.pixels);
                    else if (ns() - afBegin > 10000000000ULL) {
                        verification = true;
                        move(initial);
                        phase = "failed-settle";
                    }
                } else if (phase == "failed-settle" && count >= movedFrame + 8)
                    endAF(m.pixels, false);
                if (!fullCapture) {
                    auto &cfg = configuration->at(0);
                    auto previewNow = ns();
                    auto previewPeriod = previewInterval.load();
                    std::shared_ptr<std::vector<uint8_t>> pixels;
                    if (previewNow >= nextPreviewCopy)
                        for (auto &candidate : framePool)
                            if (candidate.use_count() == 1) {
                                pixels = candidate;
                                break;
                            }
                    uint8_t *display = (pixels && fastVideo) ? pixels->data() : nullptr;
                    bool fused =
                        video.active && video.convertAndOffer(m.pixels, cfg.size.width, cfg.size.height,
                                                              cfg.stride, stamp, display);
                    if (pixels) {
                        unsigned div = hdPreview ? 3 : 2, w = cfg.size.width / div, h = cfg.size.height / div;
                        if (fastVideo) {
                            if (!fused)
                                directDisplay(m.pixels, cfg.stride, w, h, display);
                        } else if (!front && !hdPreview)
                            downsampleRGB(m.pixels, cfg.stride, pixels->data());
                        else
                            smallPreview(m.pixels, cfg.stride, w, h, div, *pixels);
                        std::unique_lock l(viewMutex, std::try_to_lock);
                        if (l.owns_lock()) {
                            view = std::move(pixels);
                            viewReady = true;
                            if (!nextPreviewCopy || previewNow - nextPreviewCopy > previewPeriod * 2)
                                nextPreviewCopy = previewNow;
                            nextPreviewCopy += previewPeriod;
                        }
                    }
                }
            } catch (...) {
                sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
                ioctl(m.fd, DMA_BUF_IOCTL_SYNC, &sync);
                throw;
            }
            sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
            check(ioctl(m.fd, DMA_BUF_IOCTL_SYNC, &sync) == 0, "DMA read end");
            if (!stopping && !draining) {
                r->reuse(Request::ReuseBuffers);
                controls(r->controls());
                queue(r);
            }
        } catch (const std::exception &e) {
            {
                std::lock_guard l(errorMutex);
                error = e.what();
            }
            failed = true;
        }
    }

  public:
    std::atomic<uint64_t> previewInterval{80000000ULL};
    std::atomic<bool> freezeVideoAe{false};
    std::atomic<bool> ready{false}, busy{false}, failed{false}, focusGood{false};
    std::atomic<int> focusValue{393};
    std::atomic<daisy_isp::Focus> ispFocus{daisy_isp::Focus::Waiting};
    std::atomic<unsigned> ispPhotoFrame{0}, ispPhotoFlags{0}, ispPhotoWaitMs{0};
    std::atomic<unsigned> frameCount{0}, gaps{0}, afCount{0}, previewFrames{0}, fullFrames{0}, fullShots{0};
    std::atomic<bool> inFull{false};
    std::atomic<uint64_t> maxGap{0}, lastFrameAt{0};
    explicit CameraEngine(Writer &w, VideoRecorder &v) : writer(w), video(v) {}
    ~CameraEngine() {
        stop();
    }
    bool isFast() const {
        return fastVideo;
    }
    bool isHd() const {
        return hdPreview;
    }
    std::string failure() {
        std::lock_guard l(errorMutex);
        return error;
    }
    bool hasFrame() {
        std::lock_guard l(viewMutex);
        return viewReady;
    }
    bool getFrame(std::shared_ptr<std::vector<uint8_t>> &dest) {
        std::lock_guard l(viewMutex);
        if (!viewReady)
            return false;
        dest = std::move(view);
        viewReady = false;
        return true;
    }
    bool request(bool photo, int angle, bool full = true) {
        if (!ready || busy || writer.busy || (front && !photo))
            return false;
        if (ispLink) {
            if (!photo || busy.exchange(true)) return false;
            requestedAngle=angle;
            action=2;
            return true;
        }
        int expected = 0;
        requestedAngle = angle;
        requestedFull = full;
        return action.compare_exchange_strong(expected, photo ? 2 : 1);
    }
    void stopStream() {
        if (started && camera)
            drain();
        stopping = true;
        if (started && camera) {
            int rc = camera->stop();
            std::cout << "STREAM_STOP rc=" << rc << " mode=" << (fullCapture ? "full" : "preview")
                      << " frames=" << streamFrames << " gaps=" << gaps << std::endl;
            started = false;
            check(rc == 0, "Camera stop failed");
        }
        stopConverter();
        for (auto &[b, m] : maps)
            munmap(m.base, m.length);
        maps.clear();
        requests.clear();
        allocator.reset();
        configuration.reset();
        stream = nullptr;
    }
    void stop() {
        if (ispLink) {
            stopping=true;
            if(ispThread.joinable()) ispThread.join();
            ispLink->pause();
            ispLink=nullptr;
        }
        if (started && camera)
            drain();
        stopping = true;
        if (started && camera) {
            int rc = camera->stop();
            std::cout << "STREAM_STOP rc=" << rc << " mode=" << (fullCapture ? "full" : "preview")
                      << " frames=" << streamFrames << " gaps=" << gaps << std::endl;
            started = false;
        }
        stopConverter();
        if (camera)
            camera->requestCompleted.disconnect(this);
        for (auto &[b, m] : maps)
            munmap(m.base, m.length);
        maps.clear();
        requests.clear();
        allocator.reset();
        if (acquired && camera)
            camera->release();
        acquired = false;
        configuration.reset();
        camera.reset();
        if (managerStarted)
            manager.stop();
        managerStarted = false;
        if (lens >= 0)
            close(lens);
        lens = -1;
    }
    void pump() {
        int change = switchRequest.exchange(0);
        if (!change || failed)
            return;
        try {
            stopStream();
            fullCapture = change == 1;
            inFull = fullCapture;
            streamFrames = settledFrames = 0;
            haveSequence = false;
            lastTimestamp = 0;
            phase = fullCapture ? "full-wait" : "preview-return";
            manual = true;
            ready = false;
            busy = true;
            if (fullCapture)
                fullBegin = ns();
            configureStream();
        } catch (const std::exception &e) {
            {
                std::lock_guard l(errorMutex);
                error = e.what();
            }
            failed = true;
        }
    }
    void configureStream() {
        configuration = camera->generateConfiguration({StreamRole::Viewfinder});
        check(configuration && configuration->size() == 1, "Camera configuration unavailable");
        auto &c = configuration->at(0);
        Size expected =
            front ? (fullCapture ? Size(2584, 1944) : Size(1288, 972))
                  : (fullCapture ? Size(4024, 3016) : (hdPreview ? Size(1920, 1080) : Size(2008, 1508)));
        c.size = expected;
        c.pixelFormat = formats::BGR888;
        c.bufferCount = fullCapture ? 4 : 8;
        check(configuration->validate() != CameraConfiguration::Invalid && c.size == expected &&
                  c.pixelFormat == formats::BGR888,
              "Unexpected camera format");
        check(camera->configure(configuration.get()) == 0, "Camera configure failed");
        if (!front) {
            v4l2_control control{};
            control.id = V4L2_CID_FOCUS_ABSOLUTE;
            control.value = dac;
            check(ioctl(lens, VIDIOC_S_CTRL, &control) == 0, "Focus retention failed");
        }
        stream = c.stream();
        allocator = std::make_unique<FrameBufferAllocator>(camera);
        check(allocator->allocate(stream) > 0, "Camera allocation failed");
        for (auto &b : allocator->buffers(stream)) {
            check(b->planes().size() == 1, "RGB planes differ");
            auto &p = b->planes()[0];
            size_t length = p.offset + p.length;
            void *mem = mmap(nullptr, length, PROT_READ, MAP_SHARED, p.fd.get(), 0);
            check(mem != MAP_FAILED, "Buffer map failed");
            maps[b.get()] = {mem, length, (uint8_t *)mem + p.offset, p.fd.get()};
            check(p.length >= c.stride * c.size.height, "Plane size");
            auto r = camera->createRequest();
            check(bool(r) && r->addBuffer(stream, b.get()) == 0, "Request failed");
            requests.push_back(std::move(r));
        }
        check(inFlight == 0, "Previous requests remain");
        draining = false;
        stopping = false;
        converterDone = false;
        converter = std::thread(&CameraEngine::convertLoop, this);
        ControlList control(camera->controls());
        controls(control);
        check(camera->start(&control) == 0, "Stream failed");
        started = true;
        lastFrameAt = ns();
        for (auto &r : requests) {
            controls(r->controls());
            queue(r.get());
        }
        std::cout << "STREAM_START camera=" << (front ? "front" : "rear") << " size=" << c.size.toString()
                  << " mode=" << (fullCapture ? "full" : "preview") << std::endl;
    }

    void start(const std::string &path, bool useFront, bool fast = false, bool hd = false,
               daisy_isp::Link *link=nullptr) {
        if (link) {
            check(path=="isp" && link->mode.on(),"ISP supervisor mismatch");
            startIsp(*link);
            return;
        }
        front = useFront;
        fastVideo = fast && !front;
        hdPreview = hd && !front;
        focusValue = front ? 0 : 393;
        std::ifstream mf("/proc/device-tree/model");
        std::string model;
        std::getline(mf, model, '\0');
        check(model == "Xiaomi Mi A2 Lite", "Wrong device");
        if (!front) {
            lens = open(path.c_str(), O_RDWR | O_CLOEXEC);
            check(lens >= 0, "Cannot open sensor");
            v4l2_queryctrl q{};
            q.id = V4L2_CID_FOCUS_ABSOLUTE;
            check(ioctl(lens, VIDIOC_QUERYCTRL, &q) == 0 && q.minimum == 262 && q.maximum == 524,
                  "Focus driver not ready");
        }
        if (!front) {
            v4l2_subdev_format f{};
            f.which = V4L2_SUBDEV_FORMAT_ACTIVE;
            f.pad = 0;
            f.format.width = 2016;
            f.format.height = 1508;
            f.format.code = 0x300f;
            check(ioctl(lens, VIDIOC_SUBDEV_S_FMT, &f) == 0, "Sensor preview format");
            v4l2_subdev_frame_interval fi{};
            fi.which = V4L2_SUBDEV_FORMAT_ACTIVE;
            fi.interval.numerator = 1;
            fi.interval.denominator = fastVideo ? 60 : 30;
            check(ioctl(lens, VIDIOC_SUBDEV_S_FRAME_INTERVAL, &fi) == 0, "Sensor frame interval");
            double rate = double(fi.interval.denominator) / fi.interval.numerator;
            check(std::abs(rate - (fastVideo ? 60 : 30)) < .2, "Unexpected sensor rate");
            std::cout << "SENSOR_RATE " << rate << std::endl;
        }
        check(manager.start() == 0, "Camera manager failed");
        managerStarted = true;
        for (auto &c : manager.cameras())
            if (c->id().find(front ? "cci@1b0c000/i2c-bus@1/camera-sensor@10"
                                   : "cci@1b0c000/i2c-bus@0/camera-sensor@10") != std::string::npos) {
                check(!camera, "Ambiguous camera");
                camera = c;
            }
        check(bool(camera), "Selected camera missing");
        check(camera->acquire() == 0, "Camera already in use");
        acquired = true;
        for (unsigned i = 0; i < 4; i++)
            framePool.push_back(std::make_shared<std::vector<uint8_t>>((front       ? 644 * 486
                                                                        : hdPreview ? 640 * 360
                                                                                    : 1004 * 754) *
                                                                       (fastVideo ? 4 : 3)));
        camera->requestCompleted.connect(this, &CameraEngine::complete);
        configureStream();
    }
};
struct Text {
    SDL_Texture *texture = nullptr;
    int w = 0, h = 0;
};
#include "preview/pace.inc"

class UI {
    DisplayRate recordRate;
    daisy_isp::Link ispBus;
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    SDL_Texture *preview = nullptr;
    SDL_Texture *chrome = nullptr;
    std::string chromeKey;
    int chromeW = 0, chromeH = 0;
    std::map<int, TTF_Font *> fonts;
    std::map<std::string, Text> texts;
    std::shared_ptr<std::vector<uint8_t>> pixels;
    std::unique_ptr<CameraEngine> engine;
    Writer writer;
    VideoRecorder video;
    bool rearVideo60 = false, videoDenoise = false;
    uint64_t diagnosticPreviewInterval = 0, lastRender = 0;
    bool publishedRecording = false, measuringPreview = false, diagnosticHoldAe = false;
    uint64_t recordPreviewStart = 0;
    unsigned recordPreviewFrames = 0, uploadedPreviewFrames = 0, recordPreviewUploads = 0;
    int diagnosticAngle = -1;
    bool front = false, audioEnabled = false, denoiseEnabled = false, fastPhoto = false, videoMode = false,
         recordPending = false;
    unsigned pendingAF = 0;
    int videoProfile = 2, rearVideoProfile = 2, frontVideoProfile = 1;
    std::string sensor, stateDir, status, fatal, toast;
    bool quit = false, paused = false, hasImage = false, settings = false, grid = false, focusArea = true;
    int angle = 90, W = 1080, H = 2280;
    float density = 3;
    unsigned renderedFrames = 0, streams = 0, totalFrames = 0, totalGaps = 0, totalAF = 0;
    uint64_t maximumGap = 0, lastPublish = 0, startTime = ns(), toastUntil = 0;
    uint64_t waitingSince=startTime;
    SDL_Rect fps30Button{}, fps60Button{}, videoNoiseButton{};
    SDL_Rect closeButton{}, focusButton{}, shutterButton{}, settingsButton{}, videoButton{}, switchButton{},
        audioButton{}, denoiseButton{}, photo3Button{}, photo12Button{}, vgaButton{}, hd720Button{},
        hd1080Button{}, gridButton{}, areaButton{}, sheetClose{}, photoBox{};
    const SDL_Color bg{13, 31, 37, 255}, panel{20, 53, 61, 255}, line{36, 73, 81, 255},
        muted{149, 180, 185, 255}, ink{238, 246, 239, 255}, accent{105, 212, 184, 255},
        warm{255, 209, 102, 255};
    int px(float n) {
        return int(std::round(n * density));
    }
    void colour(SDL_Color c) {
        SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
    }
    void rect(SDL_Rect r, SDL_Color c) {
        colour(c);
        SDL_RenderFillRect(renderer, &r);
    }
    void roundRect(SDL_Rect r, int radius, SDL_Color c) {
        radius = std::min({radius, r.w / 2, r.h / 2});
        if (radius < 1) {
            rect(r, c);
            return;
        }
        colour(c);
        SDL_Rect body{r.x, r.y + radius, r.w, r.h - 2 * radius};
        if (body.h)
            SDL_RenderFillRect(renderer, &body);
        for (int y = 0; y < radius; y++) {
            int dy = radius - 1 - y;
            int inset = dy ? radius - int(std::sqrt(double(radius * radius - dy * dy))) : 0;
            for (int yy : {r.y + y, r.y + r.h - 1 - y})
                SDL_RenderDrawLine(renderer, r.x + inset, yy, r.x + r.w - 1 - inset, yy);
        }
    }
    void circle(int x, int y, int radius, SDL_Color c) {
        roundRect({x - radius, y - radius, 2 * radius, 2 * radius}, radius, c);
    }
    void stroke(int x1, int y1, int x2, int y2, SDL_Color c, int thickness = 2) {
        colour(c);
        for (int i = -thickness / 2; i <= thickness / 2; i++)
            SDL_RenderDrawLine(renderer, x1 + i, y1, x2 + i, y2);
    }
    TTF_Font *font(int size) {
        auto it = fonts.find(size);
        if (it == fonts.end()) {
            auto *f = TTF_OpenFont("/usr/share/fonts/dejavu/DejaVuSans.ttf", size);
            check(f, TTF_GetError());
            it = fonts.emplace(size, f).first;
        }
        return it->second;
    }
    void text(const std::string &s, float x, float y, float size, SDL_Color c, bool center = false) {
        int fs = std::max(12, px(size));
        std::string key = std::to_string(fs) + "/" + s;
        auto it = texts.find(key);
        if (it == texts.end()) {
            if (texts.size() > 128) {
                for (auto &[k, t] : texts)
                    SDL_DestroyTexture(t.texture);
                texts.clear();
            }
            auto *surf = TTF_RenderUTF8_Blended(font(fs), s.c_str(), {255, 255, 255, 255});
            check(surf, "Font render");
            Text t{SDL_CreateTextureFromSurface(renderer, surf), surf->w, surf->h};
            SDL_FreeSurface(surf);
            check(t.texture, "Text texture");
            it = texts.emplace(key, t).first;
        }
        auto &t = it->second;
        SDL_SetTextureColorMod(t.texture, c.r, c.g, c.b);
        SDL_SetTextureAlphaMod(t.texture, c.a);
        SDL_Rect r{px(x) - (center ? t.w / 2 : 0), px(y), t.w, t.h};
        SDL_RenderCopy(renderer, t.texture, nullptr, &r);
    }
    void focusIcon(int x, int y, int radius, SDL_Color c) {
        int edge = radius / 2;
        for (int sx : {-1, 1})
            for (int sy : {-1, 1}) {
                stroke(x + sx * radius, y + sy * radius, x + sx * (radius - edge), y + sy * radius, c, px(1));
                stroke(x + sx * radius, y + sy * radius, x + sx * radius, y + sy * (radius - edge), c, px(1));
            }
        circle(x, y, px(2), c);
    }
    void settingsIcon(int x, int y, SDL_Color c) {
        for (int n = 0; n < 3; n++) {
            int yy = y + (n - 1) * px(7);
            stroke(x - px(11), yy, x + px(11), yy, c, px(1));
            circle(x + (n == 1 ? px(5) : -px(4)), yy, px(3), c);
        }
    }
    void cross(int x, int y, int radius, SDL_Color c) {
        stroke(x - radius, y - radius, x + radius, y + radius, c, px(1));
        stroke(x - radius, y + radius, x + radius, y - radius, c, px(1));
    }
    void saveSettings() {
        std::ofstream f("/home/user/.config/daisy-camera/settings.tmp");
        f << int(grid) << ' ' << int(focusArea) << ' ' << int(audioEnabled) << ' ' << int(denoiseEnabled)
          << ' ' << int(fastPhoto) << ' ' << rearVideoProfile << ' ' << frontVideoProfile << ' '
          << int(rearVideo60) << ' ' << int(videoDenoise) << '\n';
        f.close();
        if (f)
            rename("/home/user/.config/daisy-camera/settings.tmp",
                   "/home/user/.config/daisy-camera/settings");
    }
    void loadSettings() {
        constexpr auto path = "/home/user/.config/daisy-camera/settings";
        // On first launch video includes audio. Do not turn a previous mute
        // into a live microphone if a settings file is damaged or unreadable.
        struct stat st{};
        if (lstat(path, &st) < 0 && errno == ENOENT)
            audioEnabled = true;
        std::ifstream f(path);
        int a, b;
        if (f >> a >> b) {
            grid = a == 1;
            focusArea = b == 1;
            int sound = 0;
            if (f >> sound) {
                audioEnabled = sound == 1;
                int noise = 0;
                if (f >> noise) {
                    denoiseEnabled = noise == 1;
                    int quick = 0;
                    if (f >> quick) {
                        fastPhoto = quick == 1;
                        int rear = 2, fr = 1;
                        if (f >> rear >> fr) {
                            if (rear >= 0 && rear <= 2)
                                rearVideoProfile = rear;
                            if (fr >= 0 && fr <= 1)
                                frontVideoProfile = fr;
                            int rate = 0, noiseVideo = 0;
                            if (f >> rate >> noiseVideo) {
                                rearVideo60 = rate == 1;
                                videoDenoise = noiseVideo == 1;
                            }
                        }
                    }
                }
            }
        }
        videoProfile = rearVideoProfile;
        writer.denoiseEnabled = denoiseEnabled;
    }
    bool wantHd() const {
        return !isp() && !front && videoMode && videoProfile > 0;
    }
    bool wantFast() const {
        return isp() ? ispBus.mode.fast() : !front && videoMode && videoProfile == 1 && rearVideo60;
    }
    unsigned selectedFps() const {
        return wantFast() ? 60 : 30;
    }
    static constexpr int tile = 128;
    static constexpr const char *album = "/home/user/DCIM/Daisy";
    std::string latest;
    SDL_Rect latestButton{};
    SDL_Texture *thumb = nullptr;
    int thumbFd = -1, viewerStatus = 0;
    pid_t decoder = -1, viewer = -1;
    size_t filled = 0;
    unsigned seenSaves = 0;
    bool scanned = false;
    uint64_t thumbStart = 0;
    std::array<uint8_t, tile * tile * 3> rgb{};
    bool isMovie() const {
        return latest.starts_with("VID_");
    }
    static bool cameraFile(const std::string &n) {
        if (n.size() < 25 || n.size() > 33 || n[12] != '_' || n[19] != '_')
            return false;
        if (!((n.starts_with("VID_") && n.ends_with(".mp4")) ||
              (n.starts_with("IMG_") && n.ends_with(".jpg"))))
            return false;
        for (size_t i = 4; i < n.size() - 4; i++)
            if (i != 12 && i != 19 && (n[i] < '0' || n[i] > '9'))
                return false;
        return true;
    }
    std::string newest() {
        int d = open(album, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (d < 0)
            return {};
        DIR *dir = fdopendir(d);
        if (!dir) {
            close(d);
            return {};
        }
        std::string last;
        timespec best{};
        while (auto *entry = readdir(dir)) {
            std::string name = entry->d_name;
            struct stat st{};
            if (!cameraFile(name) || fstatat(d, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0 ||
                !S_ISREG(st.st_mode) || st.st_uid != getuid() || st.st_size <= 0)
                continue;
            auto m = st.st_mtim;
            if (last.empty() || m.tv_sec > best.tv_sec ||
                (m.tv_sec == best.tv_sec &&
                 (m.tv_nsec > best.tv_nsec || (m.tv_nsec == best.tv_nsec && name > last)))) {
                last = name;
                best = m;
            }
        }
        closedir(dir);
        return last;
    }
    // Never inherit the private camera SDK or its IPA configuration in the viewer.
    static pid_t launchLocal(std::vector<std::string> args, posix_spawn_file_actions_t *fa = nullptr) {
        std::vector<std::string> env = {"HOME=/home/user",    "USER=user",    "LOGNAME=user",
                                        "PATH=/usr/bin:/bin", "LANG=C.UTF-8", "GDK_BACKEND=wayland"};
        for (auto k : {"XDG_RUNTIME_DIR", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS", "PULSE_SERVER"})
            if (auto *v = getenv(k))
                env.push_back(std::string(k) + "=" + v);
        auto vec = [](auto &list) {
            std::vector<char *> p;
            for (auto &s : list)
                p.push_back(s.data());
            p.push_back(nullptr);
            return p;
        };
        auto a = vec(args), e = vec(env);
        pid_t pid = -1;
        return posix_spawn(&pid, a[0], fa, nullptr, a.data(), e.data()) == 0 ? pid : -1;
    }
    static void reap(pid_t &pid) {
        if (pid > 0) {
            kill(pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
            }
            pid = -1;
        }
    }
    void endThumb() {
        reap(decoder);
        if (thumbFd >= 0) {
            close(thumbFd);
            thumbFd = -1;
        }
    }
    void endMedia() {
        endThumb();
        reap(viewer);
        if (thumb) {
            SDL_DestroyTexture(thumb);
            thumb = nullptr;
        }
    }
    void refresh() {
        endThumb();
        scanned = true;
        seenSaves = writer.saved + video.saved;
        latest = newest();
        chromeKey.clear();
        if (thumb) {
            SDL_DestroyTexture(thumb);
            thumb = nullptr;
        }
        if (latest.empty())
            return;
        int fd =
            open((std::string(album) + "/" + latest).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        struct stat st{};
        int f[2];
        if (fd < 0)
            return;
        if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != getuid() || pipe2(f, O_CLOEXEC)) {
            close(fd);
            return;
        }
        posix_spawn_file_actions_t a;
        if (posix_spawn_file_actions_init(&a)) {
            close(fd);
            close(f[0]);
            close(f[1]);
            return;
        }
        if (!posix_spawn_file_actions_adddup2(&a, fd, 0) && !posix_spawn_file_actions_adddup2(&a, f[1], 1) &&
            fcntl(f[0], F_SETFL, O_NONBLOCK) == 0) {
            decoder = launchLocal(
                {"/usr/bin/ffmpeg",
                 "-v",
                 "error",
                 "-nostdin",
                 "-threads",
                 "1",
                 "-filter_threads",
                 "1",
                 "-protocol_whitelist",
                 "file",
                 "-f",
                 isMovie() ? "mov" : "image2pipe",
                 "-i",
                 "/proc/self/fd/0",
                 "-frames:v",
                 "1",
                 "-an",
                 "-vf",
                 "scale=128:128:force_original_aspect_ratio=increase:flags=fast_bilinear,crop=128:128",
                 "-pix_fmt",
                 "rgb24",
                 "-threads",
                 "1",
                 "-f",
                 "rawvideo",
                 "pipe:1"},
                &a);
        }
        posix_spawn_file_actions_destroy(&a);
        close(fd);
        close(f[1]);
        thumbFd = f[0];
        filled = 0;
        thumbStart = ns();
        if (decoder < 0)
            endThumb();
    }
    void pumpMedia() {
        if (quit || interrupted)
            return;
        if (viewer > 0) {
            int st = 0;
            auto p = waitpid(viewer, &st, WNOHANG);
            if (p == 0 || (p < 0 && errno == EINTR))
                return;
            viewer = -1;
            viewerStatus = (p > 0 && WIFEXITED(st)) ? WEXITSTATUS(st) : -1;
            if (viewerStatus != 0) {
                toast = dgettext("daisy", "Could not open the file");
                toastUntil = ns() + 2500000000ULL;
                scanned = false;
            }
            if (paused && fatal.empty() && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS))
                start();
        }
        if (video.busy || recordPending) {
            if (decoder > 0) {
                endThumb();
                scanned = false;
            }
            return;
        }
        if (paused)
            return;
        if (!writer.busy && (!scanned || seenSaves != unsigned(writer.saved + video.saved)))
            refresh();
        if (decoder <= 0)
            return;
        auto drain = [this] {
            while (filled < rgb.size()) {
                ssize_t n = read(thumbFd, rgb.data() + filled, rgb.size() - filled);
                if (n <= 0)
                    break;
                filled += size_t(n);
            }
        };
        drain();
        int st = 0;
        auto p = waitpid(decoder, &st, WNOHANG);
        if (p == decoder) {
            decoder = -1;
            drain();
            endThumb();
            if (WIFEXITED(st) && !WEXITSTATUS(st) && filled == rgb.size()) {
                thumb =
                    SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, tile, tile);
                if (thumb) {
                    SDL_UpdateTexture(thumb, nullptr, rgb.data(), tile * 3);
                    SDL_SetTextureScaleMode(thumb, SDL_ScaleModeLinear);
                }
            }
        } else if (p < 0 && errno != EINTR) {
            decoder = -1;
            endThumb();
        } else if (ns() - thumbStart > 6000000000ULL)
            endThumb();
    }
    void openLatest() {
        if (viewer > 0 || paused || !engine || engine->busy || video.busy || recordPending || writer.busy)
            return;
        if (!scanned || seenSaves != unsigned(writer.saved + video.saved))
            refresh();
        if (latest.empty()) {
            toast = dgettext("daisy", "Take a photo or record a video first");
            toastUntil = ns() + 2200000000ULL;
            return;
        }
        pause();
        pixels.reset();
        if (renderer) {
            colour(bg);
            SDL_RenderClear(renderer);
            text(isMovie()?lightText("Opening video…","Открываю видео…"):lightText("Opening photo…","Открываю фото…"),
                 W/(2*density), H/(2*density)-10, 17, ink, true);
            SDL_RenderPresent(renderer);
        }
        if (decoder > 0) {
            endThumb();
            scanned = false;
        }
        viewer = launchLocal({"/usr/bin/python3", "-I", "-B", "/opt/daisy-photo-app-v1/media.py", latest});
        if (viewer <= 0) {
            toast = dgettext("daisy", "Viewer unavailable");
            toastUntil = ns() + 2200000000ULL;
            start();
        }
    }
    void drawLatest(bool wide, float w, float h) {
        latestButton = {};
        if (video.busy || recordPending)
            return;
        float cx = wide ? 49.f : w / 2 - 132, cy = wide ? h - 49 : h - 162;
        if (!wide && cx < 28)
            cx = (w / 2 - 82) / 2;
        latestButton = {px(cx - 26), px(cy - 26), px(52), px(52)};
        roundRect({px(cx - 22), px(cy - 22), px(44), px(44)}, px(10), latest.empty() ? line : accent);
        roundRect({px(cx - 20), px(cy - 20), px(40), px(40)}, px(8), panel);
        if (thumb) {
            SDL_Rect dst{px(cx - 18), px(cy - 18), px(36), px(36)};
            SDL_RenderCopy(renderer, thumb, nullptr, &dst);
        } else {
            int x = px(cx), y = px(cy), r = px(6);
            circle(x + r, y - r, px(2.5), muted);
            stroke(x - 2 * r, y + r, x - r, y - r, muted, px(1.5));
            stroke(x - r, y - r, x + r, y + r, muted, px(1.5));
            stroke(x + r, y + r, x + 2 * r, y, muted, px(1.5));
        }
        if (isMovie()) {
            int x = px(cx), y = px(cy), r = px(5);
            circle(x, y, px(10), bg);
            colour(ink);
            for (int i = -r; i <= r; i++)
                SDL_RenderDrawLine(renderer, x - r / 2, y + i, x + r - abs(i) * 3 / 2, y + i);
        }
    }

    void beginVideo() {
        check(bool(engine), "Camera unavailable");
        bool fast = engine->isFast(), hd = engine->isHd();
        if (isp()) {
            video.start(angle,audioEnabled,ispBus.mode.width(),ispBus.mode.height(),
                        videoProfile,selectedFps(),videoDenoise,front,true);
            return;
        }
        video.start(angle, audioEnabled,
                    hd      ? 1920
                    : front ? 1288
                            : 2008,
                    hd      ? 1080
                    : front ? 972
                            : 1508,
                    videoProfile, fast ? 60 : 30, videoDenoise, front);
    }
    void start() {
        waitingSince=ns();
        if (paused && !quit && !interrupted && renderer) {
            // Do not leave the viewer's last image on screen during a synchronous reopen.
            paused=false;
            render(lamp.state());
        }
        engine = std::make_unique<CameraEngine>(writer, video);
        engine->start(sensor, front, wantFast(), wantHd(),isp()?&ispBus:nullptr);
        engine->previewInterval = 80000000ULL;
        engine->freezeVideoAe = diagnosticHoldAe;
        chromeKey.clear();
        if (preview)
            SDL_DestroyTexture(preview);
        if (isp()) {
            preview=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_NV12,SDL_TEXTUREACCESS_STREAMING,
                                      ispBus.mode.width(),ispBus.mode.height());
        } else preview =
            SDL_CreateTexture(renderer, engine->isFast() ? SDL_PIXELFORMAT_ARGB8888 : SDL_PIXELFORMAT_RGB24,
                              SDL_TEXTUREACCESS_STREAMING,
                              front      ? 644
                              : wantHd() ? 640
                                         : 1004,
                              front      ? 486
                              : wantHd() ? 360
                                         : 754);
        check(preview, "Preview texture");
        SDL_SetTextureBlendMode(preview, SDL_BLENDMODE_NONE);
        SDL_SetTextureScaleMode(preview, SDL_ScaleModeLinear);
        ++streams;
        paused = false;
        hasImage = false;
        std::cout << "UI_ACTIVE" << std::endl;
    }
#include "light_ui.inc"
#include "isp_ui.inc"
    void pause(bool sameLens = false) {
        ispMenu=false;
        if (!sameLens) dropLight();
        recordPending = false;
        video.stop();
        if (engine) {
            totalFrames += engine->frameCount;
            totalGaps += engine->gaps;
            totalAF += engine->afCount;
            maximumGap = std::max(maximumGap, engine->maxGap.load());
            engine.reset();
        }
        paused = true;
        hasImage = false;
        std::cout << "UI_PAUSED" << std::endl;
    }
    void activate(const std::string &a) {
        if (a != "quit" && (litPhoto.pending() || lightMenu)) return;
        if (a!="quit" && ispMenu) return;
        if (a=="isp-default" || a=="isp-hd" || a=="isp-fhd" || a=="isp-60" || a=="isp-second") {
            if (front && (a=="isp-fhd" || a=="isp-60" || a=="isp-second")) return;
            selectPipeline(a=="isp-second"?47:a=="isp-default"?(front?41:40):a=="isp-fhd"?44:a=="isp-60"?45:front?43:42);
            return;
        }
        if (isp() && (a=="fps30" || a=="fps60" || a=="hd720" || a=="hd1080" ||
                      a=="vga" || a=="photo12" || a=="photo3" || a=="switch")) {
            if (a=="switch") selectPipeline(front?42:(daisy_isp::allowed(43)?43:41));
            else if (second()) return;
            else if (a=="fps60" && !front) selectPipeline(45);
            else if (a=="hd1080" && !front) selectPipeline(44);
            else if (a=="fps30") selectPipeline(ispBus.mode.width()==1920?44:front?43:42);
            else if (a=="hd720") selectPipeline(front?43:ispBus.mode.fast()?45:42);
            return;
        }
        if (isp() && a=="focus") {
            lightToast(ispBus.mode.fixed()?"Fixed focus":"Continuous autofocus",ispBus.mode.fixed()?"Фиксированный фокус":"Автофокус работает сам");
            return;
        }
        if (a == "latest") {
            openLatest();
            return;
        }
        if (viewer > 0 && a != "quit")
            return;
        if (a == "angle-test180" || a == "angle-test270" || a == "angle-test0") {
            if (!video.busy && !recordPending)
                diagnosticAngle = a == "angle-test180" ? 180 : a == "angle-test270" ? 270 : 0;
            return;
        }
        if (a == "angle-test90" || a == "angle-auto") {
            if (!video.busy && !recordPending)
                diagnosticAngle = a == "angle-test90" ? 90 : -1;
            return;
        }
        if (a == "ae-hold" || a == "ae-auto") {
            if (video.busy || recordPending)
                return;
            diagnosticHoldAe = a == "ae-hold";
            if (engine)
                engine->freezeVideoAe = diagnosticHoldAe;
            std::cout << "DIAGNOSTIC_AE_HOLD " << diagnosticHoldAe << std::endl;
            return;
        }
        if (a == "preview-15" || a == "preview-20" || a == "preview-24") {
            diagnosticPreviewInterval = a == "preview-15"   ? 66666667ULL
                                        : a == "preview-20" ? 50000000ULL
                                                            : 41666667ULL;
            return;
        }
        if (a == "preview-5" || a == "preview-8" || a == "preview-10" || a == "preview-normal" ||
            a == "preview-auto") {
            diagnosticPreviewInterval = a == "preview-5"        ? 200000000ULL
                                        : a == "preview-8"      ? 125000000ULL
                                        : a == "preview-10"     ? 100000000ULL
                                        : a == "preview-normal" ? 80000000ULL
                                                                : 0;
            return;
        }

        if (a == "fps30" || a == "fps60") {
            if (!front && videoProfile == 1 && !video.busy && !recordPending && !(engine && engine->busy)) {
                rearVideo60 = a == "fps60";
                saveSettings();
            }
            return;
        }
        if (a == "video-denoise") {
            if (!video.busy && !recordPending) {
                videoDenoise = !videoDenoise;
                saveSettings();
            }
            return;
        }
        if (a == "vga" || a == "hd720" || a == "hd1080") {
            if (!video.busy && !recordPending && !(engine && engine->busy) && !(front && a == "hd1080")) {
                videoProfile = a == "hd1080" ? 2 : a == "hd720" ? 1 : 0;
                if (front)
                    frontVideoProfile = videoProfile;
                else
                    rearVideoProfile = videoProfile;
                saveSettings();
            }
            return;
        }
        if (a == "switch") {
            if (paused || video.busy || recordPending || writer.busy || (engine && engine->busy)) {
                toast = dgettext("daisy", "Finish recording first");
                toastUntil = ns() + 2000000000ULL;
                return;
            }
            bool old = front;
            pause();
            pixels.reset();
            front = !front;
            videoProfile = front ? frontVideoProfile : rearVideoProfile;
            try {
                start();
                toast = front ? dgettext("daisy", "Front camera") : dgettext("daisy", "Rear camera");
            } catch (const std::exception &e) {
                std::cerr << "SWITCH_ERROR " << e.what() << std::endl;
                engine.reset();
                front = old;
                videoProfile = front ? frontVideoProfile : rearVideoProfile;
                start();
                toast = dgettext("daisy", "Camera unavailable · switched back");
            }
            toastUntil = ns() + 2500000000ULL;
            return;
        }
        if (a == "photo3" || a == "photo12") {
            if (!front && !video.busy && !recordPending && !writer.busy && !(engine && engine->busy)) {
                fastPhoto = a == "photo3";
                saveSettings();
            }
            return;
        }
        if (a == "denoise") {
            denoiseEnabled = !denoiseEnabled;
            writer.denoiseEnabled = denoiseEnabled;
            saveSettings();
            return;
        }
        if (a == "audio") {
            if (!video.busy && !recordPending) {
                audioEnabled = !audioEnabled;
                saveSettings();
            }
            return;
        }
        if (a == "quit") {
            quit = true;
            return;
        }
        if (a == "settings") {
            settings = !settings;
            return;
        }
        if (a == "grid") {
            grid = !grid;
            saveSettings();
            return;
        }
        if (a == "area") {
            focusArea = !focusArea;
            saveSettings();
            return;
        }
        if (a == "video") {
            if (!video.busy && !recordPending && !(engine && engine->busy))
                videoMode = !videoMode;
            return;
        }
        if (a == "shutter" && !videoMode && !front && shotLight) {
            if (!engine || !engine->ready || engine->busy || writer.busy || video.busy ||
                recordPending || lamp.pending() || paused || !fatal.empty()) return;
            if (lamp.sendOp('+')) {
                litPhoto.begin(angle, !fastPhoto, ns());
                toastUntil = 0;
            } else lightToast("No light · no photo", "Нет света · снимок отменён");
            return;
        }
        if (a == "shutter" && videoMode) {
            if (recordPending) {
                recordPending = false;
                return;
            }
            if (video.active) {
                video.stop();
                return;
            }
            if (!video.busy && engine && engine->ready && (front || isp())) {
                beginVideo();
                return;
            }
            if (!video.busy && engine && engine->request(false, angle)) {
                pendingAF = engine->afCount;
                recordPending = true;
            }
            return;
        }
        if (video.busy || recordPending)
            return;
        if (engine && (a == "shutter" || a == "focus"))
            engine->request(a == "shutter", angle, !fastPhoto);
    }
    void command() {
        std::string path = stateDir + "/command";
        std::ifstream f(path);
        if (!f)
            return;
        std::string s;
        std::getline(f, s);
        f.close();
        unlink(path.c_str());
        // The desktop launcher only needs cancellation. Keep automation in lab builds.
        if (s == "quit") activate(s);
#ifdef DAISY_LAB_CAMERA_AUTOMATION
        if (s == "isp-default" || s == "isp-hd" || s == "isp-fhd" || s == "isp-60" || s == "isp-second" ||
            s == "latest" || s == "angle-test0" || s == "angle-test180" || s == "angle-test270" ||
            s == "angle-test90" || s == "angle-auto" || s == "ae-hold" || s == "ae-auto" ||
            s == "preview-15" || s == "preview-20" || s == "preview-24" || s == "preview-5" ||
            s == "preview-8" || s == "preview-10" || s == "preview-auto" || s == "preview-normal" ||
            s == "fps30" || s == "fps60" || s == "video-denoise" || s == "shutter" || s == "focus" ||
            s == "settings" || s == "grid" || s == "area" || s == "video" || s == "switch" ||
            s == "audio" || s == "denoise" || s == "photo3" || s == "photo12" || s == "vga" || s == "hd720" ||
            s == "hd1080")
            activate(s);
#endif
    }
    void publish() {
        auto result = writer.result();
        std::string p = stateDir + "/state.tmp";
        {
            std::ofstream f(p);
            f << "{\"running\":" << (!quit ? "true" : "false")
              << ",\"client_id\":" << getpid()
              << ",\"next_mode\":" << (interrupted ? 0 : nextMode)
              << ",\"visible_preview\":" << (hasImage && !paused ? "true" : "false")
              << ",\"retry_available\":" << (!fatal.empty() ? "true" : "false")
              << ",\"paused\":" << (paused ? "true" : "false") << ",\"ready\":"
              << (engine && engine->ready && engine->isFast() == wantFast() && engine->isHd() == wantHd()
                      ? "true"
                      : "false")
              << ",\"focusing\":" << (engine && engine->busy ? "true" : "false")
              << ",\"light_worker\":" << (lamp.state() == camera_light::Light::Unavailable ? "false" : "true")
              << ",\"light_on\":" << (camera_light::lit(lamp.state()) ? "true" : "false")
              << ",\"light_for_photo\":" << (!videoMode && !front && shotLight ? "true" : "false")
              << ",\"light_shot_pending\":" << (litPhoto.pending() ? "true" : "false")
              << ",\"saving\":" << (writer.busy ? "true" : "false") << ",\"saved\":" << writer.saved
              << ",\"last_photo\":" << jsonQuote(result.first)
              << ",\"error\":" << jsonQuote(fatal.empty() ? result.second : fatal)
              << ",\"focus\":" << (engine ? engine->focusValue.load() : 0)
              << ",\"isp_photo_frame\":" << (engine ? engine->ispPhotoFrame.load() : 0)
              << ",\"isp_photo_flags\":" << (engine ? engine->ispPhotoFlags.load() : 0)
              << ",\"isp_photo_wait_ms\":" << (engine ? engine->ispPhotoWaitMs.load() : 0)
              << ",\"af_completed\":" << totalAF + (engine ? engine->afCount.load() : 0)
              << ",\"frames\":" << totalFrames + (engine ? engine->frameCount.load() : 0)
              << ",\"gaps\":" << totalGaps + (engine ? engine->gaps.load() : 0) << ",\"max_gap_ms\":"
              << double(std::max(maximumGap, engine ? engine->maxGap.load() : uint64_t(0))) / 1e6
              << ",\"full_capture\":" << (engine && engine->inFull ? "true" : "false")
              << ",\"full_shots\":" << (engine ? engine->fullShots.load() : 0)
              << ",\"preview_frames\":" << (engine ? engine->previewFrames.load() : 0)
              << ",\"full_frames\":" << (engine ? engine->fullFrames.load() : 0) << ",\"streams\":" << streams
              << ",\"video_mode\":" << (videoMode ? "true" : "false") << ",\"video_fps\":" << selectedFps()
              << ",\"video_denoise\":" << (videoDenoise ? "true" : "false")
              << ",\"fast_stream\":" << (engine && engine->isFast() ? "true" : "false")
              << ",\"video_profile\":" << videoProfile
              << ",\"record_pending\":" << (recordPending ? "true" : "false")
              << ",\"recording\":" << (video.active ? "true" : "false")
              << ",\"video_busy\":" << (video.busy ? "true" : "false")
              << ",\"video_frames\":" << video.encoded << ",\"video_dropped\":" << video.dropped
              << ",\"video_duplicates\":" << video.duplicates << ",\"videos_saved\":" << video.saved
              << ",\"last_video\":" << jsonQuote(video.result().first)
              << ",\"video_error\":" << jsonQuote(video.result().second)
              << ",\"front\":" << (front ? "true" : "false")
              << ",\"audio_enabled\":" << (audioEnabled ? "true" : "false")
              << ",\"isp\":" << (isp() ? "true" : "false")
              << ",\"pipeline\":" << (isp()?ispBus.mode.id:(front?41:40))
              << ",\"secondary\":" << (second()?"true":"false")
              << ",\"isp_width\":" << ispBus.mode.width() << ",\"isp_height\":" << ispBus.mode.height()
              << ",\"fast_photo\":" << (fastPhoto ? "true" : "false")
              << ",\"denoise_enabled\":" << (denoiseEnabled ? "true" : "false")
              << ",\"processing_photo\":" << (writer.processing ? "true" : "false")
              << ",\"preview_mirrored\":" << (front ? "true" : "false")
              << ",\"last_photo_mirrored\":" << (writer.lastMirrored ? "true" : "false")
              << ",\"last_photo_denoised\":" << (writer.lastDenoised ? "true" : "false")
              << ",\"filter_ms\":" << double(writer.lastFilterNs.load()) / 1e6
              << ",\"save_ms\":" << double(writer.lastSaveNs.load()) / 1e6
              << ",\"rendered_frames\":" << renderedFrames << ",\"rotation\":" << angle << ",\"latest_kind\":"
              << jsonQuote(latest.empty() ? ""
                           : isMovie()    ? "video"
                                          : "photo")
              << ",\"has_thumb\":" << (thumb ? "true" : "false")
              << ",\"viewer_open\":" << (viewer > 0 ? "true" : "false")
              << ",\"viewer_status\":" << viewerStatus
              << ",\"settings_open\":" << (settings ? "true" : "false")
              << ",\"grid\":" << (grid ? "true" : "false")
              << ",\"focus_area\":" << (focusArea ? "true" : "false") << "}\n";
        }
        rename(p.c_str(), (stateDir + "/state.json").c_str());
    }
    void maskCorners(SDL_Rect r, int radius) {
        colour(bg);
        std::array<SDL_Rect, 256> rects;
        int n = 0;
        for (int y = 0; y < radius; y++) {
            int dy = radius - 1 - y, inset = radius - int(std::sqrt(double(radius * radius - dy * dy)));
            for (int yy : {r.y + y, r.y + r.h - 1 - y}) {
                rects[n++] = {r.x, yy, inset + 1, 1};
                rects[n++] = {r.x + r.w - 1 - inset, yy, inset + 1, 1};
            }
            if (n == int(rects.size())) {
                SDL_RenderFillRects(renderer, rects.data(), n);
                n = 0;
            }
        }
        if (n)
            SDL_RenderFillRects(renderer, rects.data(), n);
    }
    void copyBorder() {
        // Don't sample the previous full-size preview just to paint over it.
        auto copyRegion = [&](SDL_Rect r) {
            if (r.w > 0 && r.h > 0)
                SDL_RenderCopy(renderer, chrome, &r, &r);
        };
        auto b = photoBox;
        if (!hasImage || b.w < 8 || b.h < 8 || b.x < 0 || b.y < 0 || b.x + b.w > W || b.y + b.h > H) {
            SDL_RenderCopy(renderer, chrome, nullptr, nullptr);
            return;
        }
        copyRegion({0, 0, W, b.y + 2});
        copyRegion({0, b.y + b.h - 2, W, H - b.y - b.h + 2});
        copyRegion({0, b.y + 2, b.x + 2, b.h - 4});
        copyRegion({b.x + b.w - 2, b.y + 2, W - b.x - b.w + 2, b.h - 4});
    }
    void toggle(SDL_Rect hit, bool on) {
        int x = hit.x + hit.w - px(50), y = hit.y + (hit.h - px(24)) / 2;
        roundRect({x, y, px(42), px(24)}, px(12), on ? accent : line);
        circle(x + (on ? px(30) : px(12)), y + px(12), px(9), on ? bg : muted);
    }
    SDL_Rect previewArea(bool landscape, float w, float h) {
        return landscape ? SDL_Rect{px(16), px(68), px(w - 150), px(h - 84)}
                         : SDL_Rect{px(12), px(75), px(w - 24), px(h - 271)};
    }
    void drawPreview(bool landscape, float w, float h, int vw, int vh, bool hd) {
        SDL_Rect area = previewArea(landscape, w, h);
        int cw = videoMode && videoProfile && front ? 640 : vw,
            ch = videoMode && videoProfile && front ? 360 : vh;
        if (isp()) {cw=vw;ch=videoMode?ispBus.mode.videoHeight():vh;}
        SDL_Rect crop{(vw - cw) / 2, (vh - ch) / 2, cw, ch};
        float scale =
            std::min(float(area.w) / (angle % 180 ? ch : cw), float(area.h) / (angle % 180 ? cw : ch));
        int pw = int((angle % 180 ? ch : cw) * scale), ph = int((angle % 180 ? cw : ch) * scale);
        photoBox = {area.x + (area.w - pw) / 2, area.y + (area.h - ph) / 2, pw, ph};
        if (!hasImage)
            roundRect(photoBox, px(18), panel);
        if (engine && engine->getFrame(pixels)) {
            if (isp()) {
                check(pixels->size()==size_t(vw*vh*3/2),"ISP preview size");
                check(SDL_UpdateNVTexture(preview,nullptr,pixels->data(),vw,
                                          pixels->data()+vw*vh,vw)==0,"ISP upload");
            } else {
                int pitch = vw * (engine->isFast() ? 4 : 3);
                check(pixels->size() == size_t(pitch * vh), "Preview size");
                check(SDL_UpdateTexture(preview, nullptr, pixels->data(), pitch) == 0, "Preview upload");
            }
            hasImage = true;
            ++uploadedPreviewFrames;
        }
        if (hasImage) {
            SDL_FRect r{photoBox.x + photoBox.w / 2.f - cw * scale / 2,
                        photoBox.y + photoBox.h / 2.f - ch * scale / 2, cw * scale, ch * scale};
            const SDL_RendererFlip flip =
                front ? (angle % 180 ? SDL_FLIP_VERTICAL : SDL_FLIP_HORIZONTAL) : SDL_FLIP_NONE;
            SDL_RenderCopyExF(renderer, preview, &crop, &r, angle, nullptr, flip);
            if (grid) {
                SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
                SDL_Color gridColour{255, 255, 255, 65};
                for (int n = 1; n < 3; n++) {
                    stroke(photoBox.x + n * photoBox.w / 3, photoBox.y, photoBox.x + n * photoBox.w / 3,
                           photoBox.y + photoBox.h, gridColour, 1);
                    stroke(photoBox.x, photoBox.y + n * photoBox.h / 3, photoBox.x + photoBox.w,
                           photoBox.y + n * photoBox.h / 3, gridColour, 1);
                }
                SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
            }
            if (focusArea && !front) {
                int rw = int((angle % 180 ? 400 : 600) * scale / (hd ? 3 : 2)),
                    rh = int((angle % 180 ? 600 : 400) * scale / (hd ? 3 : 2)),
                    cx = photoBox.x + photoBox.w / 2, cy = photoBox.y + photoBox.h / 2;
                SDL_Color c = engine && (engine->busy || engine->ispFocus==daisy_isp::Focus::Scanning)
                                                            ? SDL_Color{255, 205, 126, 255}
                              : engine && engine->focusGood ? accent
                                                            : ink;
                for (int sx : {-1, 1})
                    for (int sy : {-1, 1}) {
                        int x = cx + sx * rw / 2, y = cy + sy * rh / 2;
                        stroke(x, y, x - sx * px(12), y, c, px(1));
                        stroke(x, y, x, y - sy * px(12), c, px(1));
                    }
            }
            maskCorners(photoBox, px(18));
        } else {
            const int x=photoBox.x+photoBox.w/2, y=photoBox.y+photoBox.h/2;
            const uint64_t age=ns()-waitingSince;
            if (!paused) {
                int head=int((age/80000000ULL)%12);
                for (int i=0;i<12;i++) {
                    float a=float(head-i)*.52359878f;
                    circle(x+px(14*std::cos(a)),y-px(17)+px(14*std::sin(a)),px(i<3?2.6f:1.9f),
                           i<3?accent:i<7?muted:line);
                }
            }
            std::string name=lightText("Opening camera","Запуск камеры");
            if (viewer>0) name=lightText("Opening viewer","Просмотр");
            else if (isp()) name=front?lightText("Front ISP","Фронтальная ISP"):second()?
                    lightText("Rear 2","Задняя 2"):ispBus.mode.fast()?"ISP HD 60":
                    ispBus.mode.width()==1920?"ISP Full HD":"ISP HD";
            if (age>=1000000000ULL)
                name+="  ·  "+std::to_string(age/1000000000ULL)+lightText(" s"," с");
            text(paused?dgettext("daisy","Camera paused"):name,x/density,y/density+8,14,ink,true);
        }
    }
    std::string focusLabel(daisy_isp::Focus state) const {
        if (front || second()) return dgettext("daisy", "Fixed focus");
        if (!isp()) return dgettext("daisy", "Focus");
        using daisy_isp::Focus;
        switch (state) {
        case Focus::Locked: return lightText("In focus", "В фокусе");
        case Focus::Scanning: return lightText("Focusing…", "Навожу…");
        case Focus::LowDetail: return lightText("Low detail", "Мало деталей");
        case Focus::Failed: return lightText("No lock", "Нет фокуса");
        default: return lightText("Auto", "Авто");
        }
    }
    void render(camera_light::Light lightState) {
        SDL_GetRendererOutputSize(renderer, &W, &H);
        density = std::min(W / 360.f, H / 430.f);
        float w = W / density, h = H / density;
        bool landscape = w > h;
        if (!fatal.empty()) {
            drawRecovery(w,h);
            return;
        }
        bool hd = engine && engine->isHd();
        int vw = front ? 644 : hd ? 640 : 1004, vh = front ? 486 : hd ? 360 : 754;
        if (isp()) {vw=ispBus.mode.width();vh=ispBus.mode.height();}
        int index = SDL_GetWindowDisplayIndex(window);
        auto orientation = SDL_GetDisplayOrientation(index);
        SDL_Rect bounds{};
        SDL_GetDisplayBounds(index, &bounds);
        angle = orientation == SDL_ORIENTATION_LANDSCAPE           ? 180
                : orientation == SDL_ORIENTATION_LANDSCAPE_FLIPPED ? 0
                : orientation == SDL_ORIENTATION_PORTRAIT_FLIPPED  ? 270
                : orientation == SDL_ORIENTATION_PORTRAIT          ? 90
                                                                   : (bounds.h > bounds.w ? 90 : 0);
        if (diagnosticAngle >= 0)
            angle = diagnosticAngle;
        // OV5675 ISP and the standard front path have the same mount on Daisy.
        // Preserve the shared angle for the viewfinder, stills and video.
        if (video.active)
            angle = video.rotation();
        if (!chrome || chromeW != W || chromeH != H) {
            if (chrome)
                SDL_DestroyTexture(chrome);
            chrome = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, W, H);
            chromeW = W;
            chromeH = H;
            chromeKey.clear();
        }
        std::string key = std::to_string(video.encoded / video.frameRate()) + "/" + std::to_string(angle) +
                          "/" + std::to_string(front) + "/" + std::to_string(grid) + "/" +
                          std::to_string(focusArea) + "/" + std::to_string(ns() < toastUntil);
        key += std::string("/") + char(lightState) + (lamp.pending() ? "P" : "-");
        const auto af=engine ? engine->ispFocus.load() : daisy_isp::Focus::Waiting;
        key += char('0'+int(af));
        bool cache = chrome && video.active && !settings && !lightMenu && !ispMenu;
        if (cache && chromeKey == key) {
            if (engine && engine->isFast()) {
                if (!engine->hasFrame())
                    return;
                copyBorder();
            } else
                SDL_RenderCopy(renderer, chrome, nullptr, nullptr);
            drawPreview(landscape, w, h, vw, vh, hd);
            SDL_RenderPresent(renderer);
            ++renderedFrames;
            return;
        }
        if (cache && SDL_SetRenderTarget(renderer, chrome) != 0)
            cache = false;
        colour(bg);
        SDL_RenderClear(renderer);
        closeButton = {px(14), px(16), px(36), px(36)};
        roundRect(closeButton, px(18), panel);
        cross(px(32), px(34), px(5), muted);
        switchButton = {px(58), px(16), px(36), px(36)};
        roundRect(switchButton, px(18), panel);
        text("⇄", 76, 19, 21, (video.busy || recordPending) ? muted : accent, true);
        // Keep the entire top centre empty: this Daisy has a physical display notch.
        drawPipeline(w);
        SDL_Rect area = previewArea(landscape, w, h);
        drawPreview(landscape, w, h, vw, vh, hd);

        bool enabled = video.active || recordPending ||
                       (!litPhoto.pending() && engine && engine->ready && !engine->busy && !writer.busy && !video.busy);
        float center = landscape ? w - 67 : w / 2, shutterY = landscape ? h / 2 : h - 89;
        if (!landscape) {
            roundRect({px(w / 2 - 82), px(h - 179), px(164), px(34)}, px(17), panel);
            roundRect({px(w / 2 + (videoMode ? 4 : -78)), px(h - 175), px(74), px(26)}, px(13), accent);
            text(dgettext("daisy", "Photo"), w / 2 - 41, h - 171, 12, videoMode ? muted : bg, true);
            text(dgettext("daisy", "Video"), w / 2 + 40, h - 171, 12, videoMode ? bg : muted, true);
            videoButton = {px(w / 2 - 82), px(h - 179), px(164), px(34)};
        } else {
            roundRect({px(center - 36), px(79), px(72), px(27)}, px(14), accent);
            text(videoMode ? dgettext("daisy", "Video") : dgettext("daisy", "Photo"), center, 83, 12, bg, true);
            videoButton = {px(center - 38), px(114), px(76), px(28)};
            text(videoMode ? dgettext("daisy", "Photo") : dgettext("daisy", "Video"), center, 119, 12, muted, true);
        }
        shutterButton = {px(center - 37), px(shutterY - 37), px(74), px(74)};
        circle(px(center), px(shutterY), px(37), enabled ? ink : line);
        circle(px(center), px(shutterY), px(34), bg);
        if (video.active)
            roundRect({px(center - 13), px(shutterY - 13), px(26), px(26)}, px(6), {245, 101, 110, 255});
        else
            circle(px(center), px(shutterY), px(29),
                   videoMode ? SDL_Color{245, 101, 110, 255}
                   : enabled ? warm
                             : muted);
        if (engine && engine->busy) {
            int a = int(ns() / 10000000) % 360;
            colour(accent);
            for (int i = a; i < a + 100; i++) {
                float rad = i * 3.14159265f / 180;
                circle(px(center) + int(px(36) * std::cos(rad)), px(shutterY) + int(px(36) * std::sin(rad)),
                       px(1), accent);
            }
        }
        float focusX = landscape ? center : w / 2 - 106, focusY = landscape ? h / 2 + 85 : shutterY;
        float setX = landscape ? center : w / 2 + 106, setY = landscape ? h / 2 + 156 : shutterY;
        focusButton = {px(focusX - 31), px(focusY - 24), px(62), px(67)};
        settingsButton = {px(setX - 34), px(setY - 24), px(68), px(67)};
        circle(px(focusX), px(focusY), px(23), panel);
        focusIcon(px(focusX), px(focusY), px(9), enabled && !front && !second() ? accent : muted);
        text(focusLabel(af), focusX, focusY + 29, 10,
             af==daisy_isp::Focus::Scanning ? warm : af==daisy_isp::Focus::Locked ? accent : muted, true);
        circle(px(setX), px(setY), px(23), panel);
        settingsIcon(px(setX), px(setY), ink);
        text(dgettext("daisy", "Settings"), setX, setY + 29, 10, muted, true);
        drawLatest(landscape, w, h);
        drawLightButton(landscape, w, h, lightState);
        auto vr = video.result();
        auto result = writer.result();
        status = litPhoto.waiting() ? lightText("Adjusting exposure…", "Подбираю экспозицию…")
                 : recordPending  ? dgettext("daisy", "Focusing before recording…")
                 : video.active ? dgettext("daisy", "● Recording  ") + std::to_string(video.encoded / video.frameRate()) + dgettext("daisy", " s")
                 : video.busy   ? dgettext("daisy", "Saving video…")
                 : vr.second == "Venus unavailable"       ? dgettext("daisy", "Video encoder unavailable")
                 : vr.second == "Recovered partial video" ? dgettext("daisy", "Partial video saved")
                 : !vr.second.empty()                     ? dgettext("daisy", "Could not record video")
                 : videoMode && video.saved               ? dgettext("daisy", "Video saved")
                 : videoMode      ? (std::string(audioEnabled ? dgettext("daisy", "Video · microphone") : dgettext("daisy", "Video · muted")) +
                                (videoProfile ? dgettext("daisy", " · up to 1 min") : dgettext("daisy", " · up to 2 min")))
                 : !fatal.empty() ? dgettext("daisy", "Camera error")
                 : paused         ? dgettext("daisy", "Camera paused")
                 : !engine || !engine->ready ? dgettext("daisy", "Preparing…")
                 : engine->busy && af==daisy_isp::Focus::LowDetail
                     ? lightText("Low detail · check focus", "Мало деталей · проверьте резкость")
                 : engine->busy && af==daisy_isp::Focus::Waiting && isp() && !ispBus.mode.fixed()
                     ? lightText("Waiting for focus…", "Жду фокусировки…")
                 : engine->busy              ? dgettext("daisy", "Focusing…")
                 : writer.processing         ? dgettext("daisy", "Processing photo…")
                 : writer.busy               ? dgettext("daisy", "Saving photo…")
                 : !result.second.empty()    ? dgettext("daisy", "Could not save")
                 : isp() && engine->ispPhotoFrame && writer.saved
                     ? (engine->ispPhotoFlags.load() & daisy_isp::StillFocus::Locked
                            ? dgettext("daisy", "Photo saved") : dgettext("daisy", "Saved · check focus"))
                 : isp() && af==daisy_isp::Focus::Scanning ? dgettext("daisy", "Focusing…")
                 : isp() && af==daisy_isp::Focus::LowDetail
                     ? lightText("Aim at a detailed area", "Наведите на объект с деталями")
                 : isp() && af==daisy_isp::Focus::Failed
                     ? lightText("Could not focus", "Не удалось навести резкость")
                 : !isp() && !front && engine->afCount && !engine->focusGood
                     ? (writer.saved ? dgettext("daisy", "Saved · check focus") : dgettext("daisy", "Focus again on a detailed area"))
                 : writer.saved ? dgettext("daisy", "Photo saved")
                                : dgettext("daisy", "Ready");
        if (!landscape) {
            text(ns() < toastUntil ? toast : status, w / 2, h - 213, 12,
                 engine && engine->busy ? accent : muted, true);
            text(videoMode ? std::string(videoProfile == 2   ? "1080p · "
                                         : videoProfile == 1 ? "720p · "
                                                             : "1024×768 · ") +
                                 std::to_string(selectedFps()) + dgettext("daisy", " fps · DCIM / Daisy")
                 : writer.saved
                     ? "DCIM / Daisy  ·  " + lightText("Photos","Фото") + "  " + std::to_string(writer.saved)
                     : isp() ? ("ISP  ·  " + std::to_string(ispBus.mode.width()) + " × " +
                                std::to_string(ispBus.mode.height()) + "  ·  DCIM / Daisy")
                     : (front ? dgettext("daisy", "Front · fixed focus") : dgettext("daisy", "Autofocus before each photo")),
                 w / 2, h - 19, 9, muted, true);
        } else if (ns() < toastUntil)
            text(toast, (area.x + area.w / 2) / density, photoBox.y / density + 8, 11, ink, true);
        if (landscape && videoMode) {
            text(video.active    ? "● " + std::to_string(video.encoded / video.frameRate()) + dgettext("daisy", " s")
                 : recordPending ? dgettext("daisy", "Focusing…")
                 : video.busy    ? dgettext("daisy", "Saving…")
                 : vr.second == "Venus unavailable"       ? dgettext("daisy", "Restart the phone")
                 : vr.second == "Recovered partial video" ? dgettext("daisy", "Recovered clip")
                 : !vr.second.empty()                     ? dgettext("daisy", "Video error")
                                                          : std::to_string(selectedFps()) + dgettext("daisy", " fps"),
                 center, h - 18, 11, video.active ? SDL_Color{245, 101, 110, 255} : muted, true);
        }
        if (settings) {
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            rect({0, 0, W, H}, {0, 0, 0, 150});
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
            float sw = std::min(336.f, w - 24), sx = (w - sw) / 2, sy = std::max(58.f, (h - 365) / 2);
            roundRect({px(sx), px(sy), px(sw), px(365)}, px(24), panel);
            text(dgettext("daisy", "Settings"), sx + 22, sy + 22, 19, ink);
            sheetClose = {px(sx + sw - 54), px(sy + 17), px(36), px(36)};
            roundRect(sheetClose, px(18), line);
            cross(sheetClose.x + sheetClose.w / 2, sheetClose.y + sheetClose.h / 2, px(5), ink);
            gridButton = {px(sx + 16), px(sy + 68), px(sw - 32), px(48)};
            areaButton = {px(sx + 16), px(sy + 124), px(sw - 32), px(48)};
            roundRect(gridButton, px(14), bg);
            roundRect(areaButton, px(14), bg);
            text(dgettext("daisy", "Grid"), sx + 28, sy + 75, 13, ink);
            text(dgettext("daisy", "Rule of thirds"), sx + 28, sy + 94, 10, muted);
            toggle(gridButton, grid);
            vgaButton = {};
            hd720Button = {};
            hd1080Button = {};
            if (videoMode) {
                areaButton = {};
                text(dgettext("daisy", "Video"), sx + 28, sy + 140, 13, ink);
                auto option = [&](SDL_Rect &hit, int profile, float x, const char *label) {
                    hit = {px(x), px(sy + 132), px(50), px(32)};
                    roundRect(hit, px(11), videoProfile == profile ? accent : line);
                    text(label, x + 25, sy + 142, 9, videoProfile == profile ? bg : ink, true);
                };
                if(!isp()) option(vgaButton, 0, sx + sw - 184, "4:3");
                option(hd720Button, 1, sx + sw - 128, "720p");
                if (!front && !second() && (!isp() || daisy_isp::allowed(44)))
                    option(hd1080Button, 2, sx + sw - 72, "1080p");
            } else {
                text(dgettext("daisy", "Focus area"), sx + 28, sy + 131, 13, ink);
                text(dgettext("daisy", "Frame in the center"), sx + 28, sy + 150, 10, muted);
                toggle(areaButton, focusArea);
            }
            fps30Button = {};
            fps60Button = {};
            videoNoiseButton = {};
            float ay = videoMode ? 232 : 180;
            audioButton = {px(sx + 16), px(sy + ay), px(sw - 32), px(44)};
            roundRect(audioButton, px(14), bg);
            text(dgettext("daisy", "Microphone"), sx + 28, sy + ay + 6, 13, ink);
            text(video.busy ? dgettext("daisy", "Unavailable while recording") : dgettext("daisy", "Record audio with video"), sx + 28, sy + ay + 25, 9,
                 muted);
            toggle(audioButton, audioEnabled);
            if (videoMode) {
                denoiseButton = {};
                photo3Button = {};
                photo12Button = {};
                text(dgettext("daisy", "Frame rate"), sx + 28, sy + 194, 12, ink);
                if (!front && !second() && videoProfile == 1 && (!isp() || daisy_isp::allowed(45))) {
                    fps30Button = {px(sx + sw - 146), px(sy + 183), px(56), px(34)};
                    fps60Button = {px(sx + sw - 80), px(sy + 183), px(56), px(34)};
                    const bool at60=isp()?ispBus.mode.fast():rearVideo60;
                    roundRect(fps30Button, px(11), at60 ? line : accent);
                    roundRect(fps60Button, px(11), at60 ? accent : line);
                    text("30", sx + sw - 118, sy + 192, 12, at60 ? ink : bg, true);
                    text("60", sx + sw - 52, sy + 192, 12, at60 ? bg : ink, true);
                } else
                    text("30", sx + sw - 52, sy + 192, 12, muted, true);
                videoNoiseButton = {px(sx + 16), px(sy + 282), px(sw - 32), px(44)};
                roundRect(videoNoiseButton, px(14), bg);
                text(dgettext("daisy", "Video noise reduction"), sx + 28, sy + 288, 11, ink);
                text(dgettext("daisy", "May reduce frame rate, especially at 60 fps"), sx + 28, sy + 307, 9, muted);
                toggle(videoNoiseButton, videoDenoise);
                text(videoProfile ? dgettext("daisy", "HD · up to 1 minute · DCIM / Daisy") : dgettext("daisy", "4:3 · up to 2 minutes · DCIM / Daisy"),
                     sx + 24, sy + 339, 9, muted);
            } else {
                denoiseButton = {px(sx + 16), px(sy + 236), px(sw - 32), px(58)};
                roundRect(denoiseButton, px(14), bg);
                text(dgettext("daisy", "Photo noise reduction"), sx + 28, sy + 245, 12, ink);
                text(dgettext("daisy", "Gentle filtering on both cameras"), sx + 28, sy + 265, 10, muted);
                toggle(denoiseButton, denoiseEnabled);
                if (isp()) {
                    photo3Button = {};
                    photo12Button = {};
                    text("ISP  ·  " + std::to_string(ispBus.mode.width()) + " × " +
                                      std::to_string(ispBus.mode.height()),sx+24,sy+311,12,ink);
                    text(lightText("Change with the top right button","Выбор режима справа вверху"),sx+24,sy+337,10,muted);
                } else if (front) {
                    photo3Button = {};
                    photo12Button = {};
                    text(dgettext("daisy", "5 MP photo · full frame"), sx + 24, sy + 311, 11, ink);
                    text(dgettext("daisy", "Saved to DCIM / Daisy"), sx + 24, sy + 337, 10, muted);
                } else {
                    text(dgettext("daisy", "Photo size"), sx + 24, sy + 312, 12, ink);
                    text(fastPhoto ? dgettext("daisy", "Faster · smaller file") : dgettext("daisy", "More detail"), sx + 24, sy + 336, 9, muted);
                    photo3Button = {px(sx + sw - 152), px(sy + 306), px(60), px(32)};
                    photo12Button = {px(sx + sw - 86), px(sy + 306), px(62), px(32)};
                    roundRect(photo3Button, px(12), fastPhoto ? accent : bg);
                    roundRect(photo12Button, px(12), fastPhoto ? bg : accent);
                    text(dgettext("daisy", "3 MP"), sx + sw - 122, sy + 315, 11, fastPhoto ? bg : ink, true);
                    text(dgettext("daisy", "12 MP"), sx + sw - 55, sy + 315, 11, fastPhoto ? ink : bg, true);
                }
            }
        }
        drawLightMenu(landscape, w, h, lightState);
        drawPipelineMenu(w,h);
        if (cache) {
            SDL_SetRenderTarget(renderer, nullptr);
            SDL_RenderCopy(renderer, chrome, nullptr, nullptr);
            chromeKey = key;
        } else
            chromeKey.clear();
        SDL_RenderPresent(renderer);
        ++renderedFrames;
    }
    void click(SDL_Point p) {
        if (quit || interrupted) return;
        if (!fatal.empty()) {
            if (SDL_PointInRect(&p,&retryClose)) quit=true;
            else if (SDL_PointInRect(&p,&retryButton) && !video.busy && !writer.busy) {
                // The service must still verify complete teardown before relaunch.
                nextMode=(isp()?ispBus.mode.id:front?41:40)+(videoMode?64:0);
                fatal.clear();
                quit=true;
            }
            return;
        }
        if (ispMenu) {
            if (modeHelp) {
                if (SDL_PointInRect(&p,&helpBack)) modeHelp=false;
                else if (!SDL_PointInRect(&p,&helpCard) || SDL_PointInRect(&p,&helpClose))
                    modeHelp=ispMenu=false;
                return;
            }
            if (SDL_PointInRect(&p,&helpButton)) {
                modeHelp=true;
                helpBack=helpClose=helpCard={};
                return;
            }
            if (SDL_PointInRect(&p,&labButton)) {
                experiments=!experiments;
                ispRows={}; labButton={};
                return;
            }
            ispMenu=false;
            experiments=false;
            for (int k=0;k<int(ispRows.size());k++) if (SDL_PointInRect(&p,&ispRows[k])) {selectPipeline(k+40);break;}
            return;
        }
        if (!settings && !lightMenu && SDL_PointInRect(&p,&ispButton)) {
            if(canChangePipeline()) {modeHelp=experiments=false; ispMenu=true;}
            return;
        }
        if (lightMenu) {
            chooseLight(p);
            return;
        }
        if (!settings && SDL_PointInRect(&p, &lightButton)) {
            openLight();
            return;
        }
        if (settings) {
            if (SDL_PointInRect(&p, &fps30Button))
                activate("fps30");
            else if (SDL_PointInRect(&p, &fps60Button))
                activate("fps60");
            else if (SDL_PointInRect(&p, &videoNoiseButton))
                activate("video-denoise");
            else if (SDL_PointInRect(&p, &sheetClose))
                settings = false;
            else if (SDL_PointInRect(&p, &gridButton))
                activate("grid");
            else if (SDL_PointInRect(&p, &areaButton))
                activate("area");
            else if (SDL_PointInRect(&p, &audioButton))
                activate("audio");
            else if (SDL_PointInRect(&p, &denoiseButton))
                activate("denoise");
            else if (SDL_PointInRect(&p, &photo3Button))
                activate("photo3");
            else if (SDL_PointInRect(&p, &photo12Button))
                activate("photo12");
            else if (SDL_PointInRect(&p, &vgaButton))
                activate("vga");
            else if (SDL_PointInRect(&p, &hd720Button))
                activate("hd720");
            else if (SDL_PointInRect(&p, &hd1080Button))
                activate("hd1080");
            return;
        }
        if (SDL_PointInRect(&p, &latestButton))
            activate("latest");
        else if (SDL_PointInRect(&p, &closeButton))
            quit = true;
        else if (SDL_PointInRect(&p, &shutterButton))
            activate("shutter");
        else if (SDL_PointInRect(&p, &focusButton))
            activate("focus");
        else if (SDL_PointInRect(&p, &settingsButton))
            activate("settings");
        else if (SDL_PointInRect(&p, &videoButton))
            activate("video");
        else if (SDL_PointInRect(&p, &switchButton))
            activate("switch");
    }

  public:
    UI(std::string node, std::string photos, std::string state)
        : writer(photos), video(photos, state), sensor(std::move(node)), stateDir(std::move(state)) {}
#include "light_layout.inc"
    ~UI() {
        lamp.closeLink();
        endMedia();
        engine.reset();
        if (chrome)
            SDL_DestroyTexture(chrome);
        for (auto &[s, t] : texts)
            SDL_DestroyTexture(t.texture);
        if (preview)
            SDL_DestroyTexture(preview);
        for (auto &[size, f] : fonts)
            TTF_CloseFont(f);
        if (renderer)
            SDL_DestroyRenderer(renderer);
        if (window)
            SDL_DestroyWindow(window);
        TTF_Quit();
        SDL_Quit();
    }
    int run() {
        int mode=daisy_isp::number("DAISY_CAPTURE_ID",40);
        ispBus.init(mode&63);
        check(isp()==(sensor=="isp"),"ISP launch mismatch");
        lamp.start();
        SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0");
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
        check(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) == 0, SDL_GetError());
        SDL_StopTextInput();
        check(TTF_Init() == 0, TTF_GetError());
        window = SDL_CreateWindow(dgettext("daisy", "Daisy Camera"), SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 480, 800,
                                  SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_FULLSCREEN_DESKTOP);
        check(window, SDL_GetError());
        SDL_DisableScreenSaver();
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
        if (!renderer)
            renderer = SDL_CreateRenderer(window, -1, 0);
        check(renderer, SDL_GetError());
        SDL_RendererInfo ri{};
        SDL_GetRendererInfo(renderer, &ri);
        std::cout << "UI_RENDERER " << ri.name << " flags=" << ri.flags << std::endl;
        auto getString =
            reinterpret_cast<const unsigned char *(*)(unsigned)>(SDL_GL_GetProcAddress("glGetString"));
        if (getString) {
            auto name = getString(0x1F01);
            if (name)
                std::cout << "GL_RENDERER " << name << std::endl;
        }
        preview = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, 2008, 1508);
        check(preview, SDL_GetError());
        SDL_SetTextureScaleMode(preview, SDL_ScaleModeLinear);
        loadSettings();
        videoMode=bool(mode&64);
        front=ispBus.mode.front();
        videoProfile=isp()?(ispBus.mode.width()==1920?2:1):front?frontVideoProfile:rearVideoProfile;
        if (isp()) {
            SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_BT601);
        } else if (daisy_isp::number("DAISY_ISP_FAILED",0)) {
            lightToast("Standard camera restored","Возврат к обычной камере");
        }
        render(lamp.state());
        start();
        bool trackingBack = false;
        SDL_FingerID backFinger = 0;
        float beginX = 0, beginY = 0;
        while (!quit && !interrupted) {
            serviceLight();
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_QUIT)
                    quit = true;
                if (event.type == SDL_WINDOWEVENT) {
                    if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                        SDL_StopTextInput();
                        if (paused && fatal.empty() && viewer <= 0)
                            start();
                    } else if ((ns() - startTime > 1000000000ULL || lamp.pending() || litPhoto.pending() ||
                                lamp.state() == camera_light::Light::Owned) &&
                               (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                                event.window.event == SDL_WINDOWEVENT_HIDDEN ||
                                event.window.event == SDL_WINDOWEVENT_MINIMIZED)) {
                        if (!paused)
                            pause();
                    }
                }
                if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                    if (!fatal.empty()) {
                        if (event.key.keysym.sym == SDLK_ESCAPE) quit=true;
                        continue;
                    }
                    if (event.key.keysym.sym == SDLK_l)
                        openLight();
                    else if (event.key.keysym.sym == SDLK_ESCAPE) {
                        if (ispMenu && modeHelp)
                            modeHelp=false;
                        else if (ispMenu)
                            ispMenu=false;
                        else if (lightMenu)
                            lightMenu = false;
                        else if (settings)
                            settings = false;
                        else
                            quit = true;
                    } else if (event.key.keysym.sym == SDLK_SPACE)
                        activate("shutter");
                    else if (event.key.keysym.sym == SDLK_f)
                        activate("focus");
                }
                if (event.type == SDL_FINGERDOWN) {
                    int w, h;
                    SDL_GetWindowSize(window, &w, &h);
                    trackingBack = event.tfinger.x * w <= std::min(w, h) * 0.085f;
                    beginX = event.tfinger.x;
                    beginY = event.tfinger.y;
                    backFinger = event.tfinger.fingerId;
                }
                if (event.type == SDL_FINGERUP && trackingBack && event.tfinger.fingerId == backFinger) {
                    trackingBack = false;
                    int w, h;
                    SDL_GetWindowSize(window, &w, &h);
                    float dx = (event.tfinger.x - beginX) * w, dy = std::abs(event.tfinger.y - beginY) * h;
                    if (dx >= std::min(w, h) * 0.18f && dx > 1.55f * dy) {
                        if (ispMenu && modeHelp)
                            modeHelp=false;
                        else if (ispMenu)
                            ispMenu=false;
                        else if (lightMenu)
                            lightMenu = false;
                        else if (settings)
                            settings = false;
                        else if (!video.busy && !recordPending && !writer.busy)
                            quit = true;
                        continue;
                    }
                }
                if (event.type == SDL_FINGERUP ||
                    (event.type == SDL_MOUSEBUTTONUP && event.button.which != SDL_TOUCH_MOUSEID)) {
                    int ww, wh, rw, rh;
                    SDL_GetWindowSize(window, &ww, &wh);
                    SDL_GetRendererOutputSize(renderer, &rw, &rh);
                    SDL_Point p = event.type == SDL_FINGERUP
                                      ? SDL_Point{int(event.tfinger.x * rw), int(event.tfinger.y * rh)}
                                      : SDL_Point{event.button.x * rw / ww, event.button.y * rh / wh};
                    click(p);
                }
            }
            if (engine && !quit && !interrupted && !video.busy && !recordPending && !writer.busy &&
                !engine->busy && (engine->isFast() != wantFast() || engine->isHd() != wantHd())) {
                pause(true);
                pixels.reset();
                start();
            }
            if (engine && !quit && !interrupted)
                engine->pump();
            if (engine && (engine->failed || ns() > engine->lastFrameAt.load() + (isp() && !engine->frameCount ? 16000000000ULL : 8000000000ULL))) {
                fatal = engine->failed ? engine->failure() : "Camera frame timeout";
                std::cerr << fatal << std::endl;
                pause();
            }
            if (recordPending && engine && !engine->busy && engine->afCount > pendingAF) {
                recordPending = false;
                beginVideo();
            }
            pumpMedia();
            if (ns() - lastPublish > 300000000ULL) {
                // Backgrounding a window pauses preview. With the panel powered down, also
                // return the exclusive camera resources so Goodix can rearm normally.
                std::ifstream panelState("/sys/class/drm/card0-DSI-1/dpms");
                std::string power;
                if (panelState >> power && power == "Off") {
                    quit = true;
                    break;
                }
                command();
                if (!video.active || !publishedRecording)
                    publish();
                publishedRecording = video.active;
                lastPublish = ns();
            }
            if (video.active && !measuringPreview) {
                recordRate.reset(videoDenoise);
                measuringPreview = true;
                recordPreviewStart = ns();
                recordPreviewFrames = renderedFrames;
                recordPreviewUploads = uploadedPreviewFrames;
            }
            if (!video.active && measuringPreview) {
                std::cout << "RECORD_PREVIEW frames=" << renderedFrames - recordPreviewFrames
                          << " unique_uploads=" << uploadedPreviewFrames - recordPreviewUploads
                          << " seconds=" << double(ns() - recordPreviewStart) / 1e9 << std::endl;
                measuringPreview = false;
            }
            uint64_t viewPeriod = diagnosticPreviewInterval ? diagnosticPreviewInterval
                                  : wantFast()              ? 41666667ULL
                                                            : 80000000ULL;
            if (!diagnosticPreviewInterval && video.active && engine && engine->isFast())
                viewPeriod = recordRate.interval(ns(), video.dropped.load() + video.duplicates.load());
            if (engine)
                engine->previewInterval = viewPeriod;
            auto renderNow = ns();
            if ((!paused || !fatal.empty()) && !quit && renderNow - lastRender >= viewPeriod) {
                lastRender = renderNow;
                render(lamp.state());
            }
            SDL_Delay(paused ? 60 : 2);
        }
        if (nextMode && !interrupted && fatal.empty()) {
            // The unprivileged launcher can map its progress window while
            // SDL still owns the foreground. No new camera session is started here.
            publish();
        }
        pause();
        while (writer.busy || video.busy)
            SDL_Delay(20);
        quit = true;
        publish();
        if (nextMode && !interrupted && fatal.empty()) waitForCurtain();
        return fatal.empty() ? (interrupted?0:nextMode) : 2;
    }
};
int main(int argc, char **argv) {
    std::setlocale(LC_CTYPE, "");
    std::setlocale(LC_MESSAGES, "");
    bind_textdomain_codeset("daisy", "UTF-8");
    try {
        if (argc == 2 && std::string(argv[1]) == "--light-worker")
            return camera_light::worker();
        if (argc == 2 && std::string(argv[1]) == "--verify-light-session") {
            camera_light::Device dev;
            check(dev.available(), "local seat/torch unavailable");
            camera_light::Client channel;
            channel.start();
            bool answered = false;
            for (int i = 0; !answered && i < 200; ++i) {
                channel.drain([&](camera_light::Light, char reply) { if (reply == '?') answered = true; });
                if (!answered) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            check(answered && camera_light::lit(channel.state()) == dev.read().on, "worker handshake");
            channel.closeLink();
            std::cout << "LIGHT_SEAT_PASS worker=ok read_only=1 on=" << dev.read().on << std::endl;
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "--verify-light-ui") {
            UI layout("", ".", ".");
            return layout.checkLayout();
        }
        if (argc == 2 && std::string(argv[1]) == "--verify-hd-conversion") {
            verifyNv12();
            verifyArea();
            verifyDenoise();
            verifyPreview();
            verifyDisplay();
            return 0;
        }
        check(argc == 4, "Usage: daisy-camera SENSOR PHOTOS STATE");
        signal(SIGPIPE, SIG_IGN);
        signal(SIGINT, signalHandler);
        signal(SIGTERM, signalHandler);
        UI ui(argv[1], argv[2], argv[3]);
        return ui.run();
    } catch (const std::exception &e) {
        std::cerr << "Daisy camera: " << e.what() << std::endl;
        return 2;
    }
}
