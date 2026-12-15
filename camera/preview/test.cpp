// Replay cumulative frame losses without a camera or a clock.
#include <cstdint>
#include <cstdlib>
#include <iostream>

using std::uint64_t;
#include "pace.inc"

namespace {
constexpr uint64_t window = 800000000;
constexpr uint64_t fps10 = 100000000;
constexpr uint64_t fps12_5 = 80000000;
constexpr uint64_t fps15 = 66666667;
constexpr uint64_t fps20 = 50000000;
unsigned checks = 0;

void expect(DisplayRate& rate, uint64_t now, unsigned losses, uint64_t expected)
{
    const auto period = rate.interval(now, losses);
    ++checks;
    if (period != expected) {
        std::cerr << "Check " << checks << " expected " << expected
                  << " ns, got " << period << " ns\n";
        std::exit(EXIT_FAILURE);
    }
}
} // namespace

int main()
{
    DisplayRate rate;
    // A clean window with denoising allows 15 fps. Test the exact boundary.
    rate.reset(true);
    expect(rate, 1, 0, fps12_5);
    expect(rate, window, 0, fps12_5);
    expect(rate, window + 1, 0, fps15);
    expect(rate, 2 * window + 1, 0, fps15);

    // Losses in adjacent windows lower the ceiling for this recording.
    expect(rate, 3 * window + 1, 1, fps15);
    expect(rate, 4 * window + 1, 2, fps12_5);
    expect(rate, 5 * window + 1, 2, fps12_5);
    expect(rate, 6 * window + 1, 5, fps10);
    expect(rate, 7 * window + 1, 7, fps10);
    expect(rate, 8 * window + 1, 7, fps10);

    // Another recording starts with a fresh budget. One isolated loss
    // does not lower the rate, but a burst does.
    rate.reset(false);
    expect(rate, 1, 0, fps15);
    expect(rate, window + 1, 0, fps20);
    expect(rate, 2 * window + 1, 1, fps20);
    expect(rate, 3 * window + 1, 1, fps20);
    expect(rate, 4 * window + 1, 3, fps15);
    for (unsigned i = 5; i <= 75; ++i)
        expect(rate, i * window + 1, 3, fps15);

    rate.reset(true);
    expect(rate, 1, 0, fps12_5);
    std::cout << checks << " preview checks passed\n";
}
