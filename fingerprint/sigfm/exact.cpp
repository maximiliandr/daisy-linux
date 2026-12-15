// SPDX-License-Identifier: LGPL-2.1-or-later
// Daisy scoring worker, adapted for standalone builds on 2026-12-13.
#include "matcher.hpp"
#include <cstdio>
#include <csignal>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

static void read_image(cv::Mat& img) {
    img.create(daisy::height, daisy::width, CV_8U);
    if (std::fread(img.data, 1, img.total(), stdin) != img.total())
        throw std::runtime_error("incomplete image");
}

int main() try {
    using namespace daisy;
    rlimit lim{0, 0};
    if (setrlimit(RLIMIT_CORE, &lim) || prctl(PR_SET_DUMPABLE, 0) ||
        prctl(PR_SET_PDEATHSIG, SIGTERM))
        return 1;
    alarm(12);
    cv::setNumThreads(1);
    int nt = std::getchar(), nq = std::getchar();
    int na = std::getchar(), profile = std::getchar();
    if (nt < 1 || nt > 40 || nq < 1 || nq > 64 || na != 5 || profile != 0)
        return 2;

    std::vector<cv::Mat> imgs(nt);
    for (auto& m : imgs) read_image(m);
    std::vector<Info> refs(nt);
    parallel(nt, [&](int i) { refs[i] = extract(imgs[i], 0); });
    for (auto& m : imgs) m.setTo(0);
    imgs.clear();
    if (std::puts("READY") < 0 || std::fflush(stdout)) return 3;

    for (int q = 0; q < nq; ++q) {
        alarm(12);
        cv::Mat img;
        read_image(img);
        std::vector<Info> test(na);
        parallel(na, [&](int j) { test[j] = extract(img, angles[j]); });
        img.setTo(0);
        std::vector<int> scores(nt * na);
        parallel(nt * na, [&](int j) {
            int s = fastscore(*test[j % na], *refs[j / na]);
            if (s < 0 || s > 240) throw std::runtime_error("invalid score");
            scores[j] = s;
        });
        for (auto& f : test) f->descriptors.setTo(0);
        if (std::printf("%d", q) < 0) return 4;
        for (int s : scores)
            if (std::printf(" %d", s) < 0) return 4;
        if (std::puts("") < 0 || std::fflush(stdout)) return 4;
    }
    for (auto& f : refs) f->descriptors.setTo(0);
    if (std::getchar() != EOF || std::ferror(stdin)) return 5;
    return 0;
} catch (...) {
    return 6;
}
