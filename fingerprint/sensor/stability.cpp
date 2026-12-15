// SPDX-License-Identifier: LGPL-2.1-or-later
// Per-process temporal stability for a single contact. No stored templates.
#include "matcher.hpp"

namespace {
daisy::Info previous;
void clear() {
    if (previous) previous->descriptors.setTo(0);
    previous.reset();
}
}

// Called only by the single-threaded capture loop. Passing null resets it.
extern "C" int daisy_step(const unsigned char *pixels, size_t count) noexcept {
    try {
        if (!pixels && !count) {
            clear();
            return 0;
        }
        if (!pixels || count != daisy::width * daisy::height) return -1;
        cv::setNumThreads(1);
        cv::Mat view(daisy::height, daisy::width, CV_8U, const_cast<unsigned char *>(pixels));
        auto current = daisy::extract(view, 0);
        int score = previous ? daisy::fastscore(*previous, *current) : 0;
        clear();
        previous = std::move(current);
        return score;
    } catch (...) {
        return -1;
    }
}
