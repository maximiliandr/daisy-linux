// SPDX-License-Identifier: LGPL-2.1-or-later
// Adapted for Daisy on 2026-12-13. See README.md for source revisions.
// This header is private to the five-angle scoring worker and its tests.
// SIGFM algorithm for libfprint

// Copyright (C) 2022 Matthieu CHARETTE
// Copyright (c) 2022 Natasha England-Elbro
// Copyright (c) 2022 Timur Mangliev

// This library is free software; you can redistribute it and/or
// modify it under the terms of the GNU Lesser General Public
// License as published by the Free Software Foundation; either
// version 2.1 of the License, or (at your option) any later version.

// This library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
// Lesser General Public License for more details.

// You should have received a copy of the GNU Lesser General Public
// License along with this library; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
//
#pragma once

#include <opencv2/features2d.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <tuple>
#include <vector>

#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(DAISY_SCALAR)
#include <arm_neon.h>
#endif

namespace daisy {

constexpr int width = 78, height = 62;
constexpr int angles[] = {0, -12, 12, -6, 6};

// Adapted from libfprint/sigfm/img-info.hpp. Only in-memory features are used.
struct SigfmImgInfo {
    std::vector<cv::KeyPoint> keypoints;
    cv::Mat descriptors;
};
using Info = std::unique_ptr<SigfmImgInfo>;

template<class F> void parallel(int n, F task) {
    std::atomic<int> next{0};
    std::atomic<bool> bad{false};
    auto worker = [&]() {
        try {
            for (;;) {
                int j = next++;
                if (j >= n || bad) break;
                task(j);
            }
        } catch (...) {
            bad = true;
        }
    };
    std::vector<std::thread> threads;
    threads.reserve(3);
    try {
        for (int j = 1; j < std::min(n, 4); ++j) threads.emplace_back(worker);
    } catch (const std::system_error&) {
        // Already started threads and the caller can finish this batch.
    }
    worker();
    for (auto& t : threads) t.join();
    if (bad) throw std::runtime_error("scoring worker failed");
}

// One descriptor per corner. Keep two distances for the nearest-neighbour
// ratio test, including ties. An ambiguous nearest match is rejected.
struct Two {
    int first = INT_MAX, second = INT_MAX, idx = -1;
    void push(int d, int j) {
        if (d < first) {
            second = first;
            first = d;
            idx = j;
        } else if (d < second) {
            second = d;
        }
    }
    cv::DMatch result(int j) const {
        float d = std::sqrt(float(first));
        return idx >= 0 && second != INT_MAX && d < .75 * std::sqrt(float(second))
            ? cv::DMatch(j, idx, d) : cv::DMatch(-1, -1, 0);
    }
};

// Squared L2 distance over 128 byte coefficients. The maximum is 8,323,200.
inline int dist128(const unsigned char* a, const unsigned char* b) {
#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(DAISY_SCALAR)
    uint32x4_t lo = vdupq_n_u32(0), hi = vdupq_n_u32(0);
    for (int k = 0; k < 128; k += 16) {
        uint8x16_t d = vabdq_u8(vld1q_u8(a+k), vld1q_u8(b+k));
        uint8x8_t l = vget_low_u8(d);
        lo = vpadalq_u16(lo, vmull_u8(l, l));
        hi = vpadalq_u16(hi, vmull_high_u8(d, d));
    }
    return int(vaddvq_u32(vaddq_u32(lo, hi)));
#else
    int sum = 0;
    for (int k = 0; k < 128; ++k) {
        int d = int(a[k]) - int(b[k]);
        sum += d*d;
    }
    return sum;
#endif
}

inline Info extract(const cv::Mat& img, int angle) {
    if (img.size() != cv::Size(width, height) || img.type() != CV_8UC1)
        throw std::invalid_argument("expected a 78 x 62 grayscale input");

    std::vector<cv::Point2f> corners;
    cv::goodFeaturesToTrack(img, corners, 240, .008, 2.1, cv::Mat(), 3);
    std::vector<cv::KeyPoint> pts;
    for (auto p : corners) pts.emplace_back(p, 2.6f, angle);
    auto sift = cv::SIFT::create(0, 3, .035, 16, 1.6);
    cv::Mat descriptors;
    if (!pts.empty()) sift->compute(img, pts, descriptors);
    if (!descriptors.empty()) {
        if (descriptors.type() != CV_32F || descriptors.cols != 128 ||
            int(pts.size()) != descriptors.rows)
            throw std::runtime_error("unexpected descriptor shape");
        cv::Mat quant, test;
        descriptors.convertTo(quant, CV_8U);
        quant.convertTo(test, CV_32F);
        if (cv::norm(descriptors, test, cv::NORM_INF) != 0)
            throw std::runtime_error("lossy descriptor conversion");
        for (size_t i = 0; i < pts.size(); ++i)
            for (size_t j = 0; j < i; ++j) {
                auto d = pts[i].pt - pts[j].pt;
                if (d.dot(d) < 4.) throw std::runtime_error("duplicate corner");
            }
        descriptors = quant;
    }
    return Info(new SigfmImgInfo{pts, descriptors});
}

// Both inputs must come from extract(). The returned count is not a probability.
inline int fastscore(const SigfmImgInfo& frame, const SigfmImgInfo& enrolled) {
    const auto& a = frame.descriptors;
    const auto& b = enrolled.descriptors;
    if (a.rows < 2 || b.rows < 2) return 0;
    std::vector<Two> af(a.rows), bf(b.rows);
    for (int i = 0; i < a.rows; ++i) {
        const auto* p = a.ptr<unsigned char>(i);
        for (int j = 0; j < b.rows; ++j) {
            int d = dist128(p, b.ptr<unsigned char>(j));
            af[i].push(d, j);
            bf[j].push(d, i);
        }
    }

    std::vector<cv::DMatch> candidates;
    for (int i = 0; i < a.rows; ++i) {
        const auto m = af[i].result(i);
        if (m.queryIdx < 0) continue;
        const auto r = bf.at(m.trainIdx).result(m.trainIdx);
        if (r.queryIdx < 0 || cv::norm(frame.keypoints.at(m.queryIdx).pt -
                                       frame.keypoints.at(r.trainIdx).pt) >= 2)
            continue;
        candidates.push_back(m);
    }
    std::sort(candidates.begin(), candidates.end(), [](const auto& x, const auto& y) {
        return std::tie(x.distance, x.queryIdx, x.trainIdx) <
               std::tie(y.distance, y.queryIdx, y.trainIdx);
    });

    struct Pair { cv::Point2d a, b; };
    std::vector<Pair> matches;
    for (const auto& m : candidates) {
        Pair p{frame.keypoints.at(m.queryIdx).pt, enrolled.keypoints.at(m.trainIdx).pt};
        bool duplicate = false;
        for (const auto& q : matches) {
            if (cv::norm(p.a-q.a) < 2 || cv::norm(p.b-q.b) < 2) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) matches.push_back(p);
        if (matches.size() == 256) break;
    }

    // Every sufficiently separated pair proposes a similarity transform.
    // Count inliers in both coordinate systems and require spatial coverage.
    if (matches.size() < 4) return 0;
    int best = 0;
    for (size_t i = 0; i < matches.size(); ++i) {
        for (size_t j = i + 1; j < matches.size(); ++j) {
            auto da = matches[j].a - matches[i].a;
            auto db = matches[j].b - matches[i].b;
            double denom = da.dot(da);
            if (denom < 64 || db.dot(db) < 64) continue;
            double u = da.dot(db) / denom;
            double v = (da.x*db.y - da.y*db.x) / denom;
            double scale = std::hypot(u, v);
            if (scale < .85 || scale > 1.15) continue;
            auto transform = [u,v](cv::Point2d p) {
                return cv::Point2d(u*p.x - v*p.y, v*p.x + u*p.y);
            };
            auto translation = matches[i].b - transform(matches[i].a);
            std::vector<cv::Point2f> src, dst;
            for (const auto& p : matches) {
                double error = cv::norm(transform(p.a) + translation - p.b);
                if (error <= 2 && error/scale <= 2) {
                    src.push_back(p.a);
                    dst.push_back(p.b);
                }
            }

            if (int(src.size()) <= best || src.size() < 4) continue;
            std::vector<cv::Point2f> ha, hb;
            cv::convexHull(src, ha);
            cv::convexHull(dst, hb);
            constexpr double min_area = width * height * .025;
            if (cv::contourArea(ha) < min_area || cv::contourArea(hb) < min_area) continue;
            auto ra = cv::boundingRect(src), rb = cv::boundingRect(dst);
            if (ra.width < 10 || ra.height < 10 || rb.width < 10 || rb.height < 10) continue;
            best = int(src.size());
        }
    }
    return best;
}
} // namespace daisy
