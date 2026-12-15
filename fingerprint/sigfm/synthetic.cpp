// SPDX-License-Identifier: LGPL-2.1-or-later
// All test fixtures are generated in memory from geometry and integer arithmetic.
#include "matcher.hpp"
#include <array>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>

using namespace daisy;

static void check(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}

static uint32_t step(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static cv::Mat texture(uint32_t seed) {
    cv::Mat img(height, width, CV_8U, cv::Scalar(40));
    for (int i = 0; i < 30; ++i) {
        int x = 5 + step(seed) % (width - 10);
        int y = 5 + step(seed) % (height - 10);
        cv::rectangle(img, cv::Rect(x, y, 4, 4), cv::Scalar(90 + i*5), -1);
    }
    return img;
}

static void unit_tests() {
    std::array<unsigned char, 128> a{}, b{};
    b.fill(255);
    check(dist128(a.data(), b.data()) == 128 * 255 * 255, "maximum distance");
    uint32_t seed = 41;
    for (int i = 0; i < 256; ++i) {
        int expected = 0;
        for (size_t j = 0; j < a.size(); ++j) {
            a[j] = step(seed) & 255;
            b[j] = step(seed) & 255;
            int d = int(a[j]) - int(b[j]);
            expected += d*d;
        }
        check(dist128(a.data(), b.data()) == expected, "descriptor distance");
    }
    Two tied;
    tied.push(5, 0);
    tied.push(5, 1);
    check(tied.result(0).queryIdx == -1, "equal distances");

    SigfmImgInfo shape, line;
    shape.descriptors = cv::Mat::zeros(5, 128, CV_8U);
    for (int i = 0; i < 5; ++i) {
        shape.descriptors.at<unsigned char>(i, i) = 80;
        shape.keypoints.emplace_back(8 + 11*i, 9 + (i % 2)*25, 2.6f);
        line.keypoints.emplace_back(8 + 11*i, 9, 2.6f);
    }
    line.descriptors = shape.descriptors;
    check(fastscore(shape, shape) == 5, "distinctive points");
    check(fastscore(line, line) == 0, "collinear points");
    auto shifted = shape;
    for (auto& pt : shifted.keypoints) pt.pt += cv::Point2f(3, -2);
    check(fastscore(shifted, shape) == 5, "translated points");
    shifted.keypoints.back().pt.y += 15;
    check(fastscore(shifted, shape) == 4, "outlier exclusion");
    auto stretched = shape;
    for (auto& pt : stretched.keypoints) pt.pt *= 1.3f;
    check(fastscore(stretched, shape) == 0, "scale exclusion");
    bool caught = false;
    try {
        extract(cv::Mat::zeros(height-1, width, CV_8U), 0);
    } catch (const std::invalid_argument&) {
        caught = true;
    }
    check(caught, "invalid dimensions");
}

struct Fixtures {
    cv::Mat pattern = texture(0x7812);
    cv::Mat blank = cv::Mat::zeros(height, width, CV_8U);
    cv::Mat other = texture(0xb289);
    std::array<cv::Mat, 3> references{pattern, blank, other};
    std::array<cv::Mat, 4> probes{pattern, other, blank, pattern};
};

static void emit(const Fixtures& f) {
    std::cout.put(char(f.references.size())).put(char(f.probes.size())).put(5).put(0);
    auto write = [](const cv::Mat& img) {
        std::cout.write(reinterpret_cast<const char*>(img.data), img.total());
    };
    for (auto& m : f.references) write(m);
    for (auto& m : f.probes) write(m);
    check(bool(std::cout.flush()), "write failed");
}

static void verify(const Fixtures& f) {
    std::string line;
    check(bool(std::getline(std::cin, line)) && line == "READY", "missing READY");
    for (size_t i = 0; i < f.probes.size(); ++i) {
        check(bool(std::getline(std::cin, line)), "missing score line");
        std::istringstream row(line);
        size_t index;
        check(bool(row >> index) && index == i, "query index");
        for (const auto& reference : f.references) {
            auto ref = extract(reference, 0);
            for (int angle : angles) {
                int actual;
                check(bool(row >> actual), "missing score");
                auto test = extract(f.probes[i], angle);
                check(actual == fastscore(*test, *ref), "worker score or ordering");
                if (f.probes[i].data == f.blank.data || reference.data == f.blank.data)
                    check(actual == 0, "blank control");
                else if (angle == 0 && f.probes[i].data == reference.data)
                    check(actual >= 4, "self comparison");
            }
        }
        std::string extra;
        check(!(row >> extra), "extra score");
    }
    check(!std::getline(std::cin, line) && std::cin.eof(), "extra output");
}

int main(int argc, char** argv) try {
    if (argc != 2) return 2;
    cv::setNumThreads(1);
    Fixtures f;
    std::string mode(argv[1]);
    if (mode == "--emit") {
        emit(f);
    } else if (mode == "--verify") {
        unit_tests();
        verify(f);
        std::cout << "PASS  synthetic geometry and 60 ordered worker scores\n";
    } else {
        return 2;
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL  " << e.what() << '\n';
    return 1;
}
