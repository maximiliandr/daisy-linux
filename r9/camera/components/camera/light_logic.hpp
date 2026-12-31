// SPDX-License-Identifier: GPL-2.0-only
// Single-channel rear LED. Only logind SetBrightness, never the camera strobe.
// Kept independent of libcamera so the arbitration and capture gates are testable.
#pragma once
#include <cstdint>
#include <string>
#include <sstream>
#include <limits>
#include <utility>

namespace camera_light {
struct Sample {
    uint32_t serial = 0;
    bool valid = false, on = false, usable = false;
};

inline Sample parse(const std::string &s) {
    // Unknown fields can be added to the driver in future builds.
    std::istringstream in(s);
    std::string token;
    unsigned keys = 0;
    uint32_t v[6] = {};
    const char *names[] = {"serial", "ready", "on", "asleep", "blocked", "idle"};
    while (in >> token) {
        auto div = token.find('=');
        if (div == std::string::npos) return {};
        for (unsigned i = 0; i < 6; ++i) {
            if (token.compare(0, div, names[i]) != 0) continue;
            if (div + 1 == token.size() || (keys & (1U << i))) return {};
            keys |= 1U << i;
            for (auto j = div + 1; j < token.size(); ++j) {
                unsigned digit = unsigned(token[j] - '0');
                if (digit > 9 || v[i] > (UINT32_MAX - digit) / 10U) return {};
                v[i] = v[i] * 10U + digit;
            }
            if (i && v[i] > 1) return {};
        }
    }
    if (keys != 63) return {};
    return {v[0], true, bool(v[2]), bool(v[1] && !v[3] && !v[4] && (v[2] || v[5]))};
}

enum class Light : char { Unavailable = 'X', Off = '0', Owned = '1', Other = '2' };
inline bool lit(Light v) { return v == Light::Owned || v == Light::Other; }
inline bool command(char c) { return c == '+' || c == '-' || c == '~'; }

class Lease {
    uint32_t serial = 0;
    bool own = false;
public:
    Light update(Sample s) {
        if (!s.valid) return Light::Unavailable;
        if (s.serial != serial || !s.on) own = false; // panel override, fault, suspend
        if (s.on) return own ? Light::Owned : Light::Other;
        return s.usable ? Light::Off : Light::Unavailable;
    }
    // '+' may borrow an existing light. '-' is an explicit user request.
    // '~' is an implicit release on pause, shot completion, EOF or exit.
    template<class Device>
    Light apply(char op, Device &device) {
        auto before = device.read();
        auto state = update(before);
        if (!command(op) || !before.valid || (op == '~' && !own)) return state;
        bool turnOn = op == '+';
        if (turnOn == before.on || (turnOn && !before.usable)) return state;
        auto after = device.change(turnOn, before.serial);
        if (turnOn && after.submitted) {
            // Keep the expected sequence for cleanup even if the readback was transiently lost.
            serial = before.serial + 1U;
            own = true;
        }
        return update(after.value);
    }
    bool held() const { return own; }
};
struct Result { Sample value; bool submitted; };

// A still uses continuous light during metering, focus and sensor readout.
// Deliberately wait *before* request() locks exposure. No extension to video.
class Shot {
    enum Stage { Idle, Lighting, Metering, Capturing };
    Stage stage = Idle;
    unsigned first = 0;
    uint64_t start = 0;
    int angle = 90;
    bool full = true;
public:
    enum Next { Wait, Cancel, Finished };
    bool pending() const { return stage != Idle; }
    bool waiting() const { return stage == Lighting || stage == Metering; }
    void clear() { stage = Idle; }
    void begin(int orientation, bool hiRes, uint64_t now) {
        start = now;
        angle = orientation;
        full = hiRes;
        stage = Lighting;
    }
    template<class Request>
    Next advance(uint64_t now, Light lamp, bool answered, unsigned frames,
                 bool ready, bool cameraBusy, Request request, bool synchronousBusy=false) {
        if (!pending()) return Wait;
        auto done = [&](Next n) { clear(); return n; };
        if (stage == Capturing) {
            // request() sets an atomic flag; the capture thread consumes it on
            // a later frame. Never mistake this gap for the end of a photo.
            if (cameraBusy) capturedBusy = true;
            if (capturedBusy && !cameraBusy) return done(Finished);
            if (!capturedBusy && now - start > 2000000000ULL) return done(Cancel);
            return Wait;
        }
        if (now - start > 3500000000ULL) return done(Cancel);
        if (stage == Lighting) {
            if (!answered) return Wait;
            if (!lit(lamp)) return done(Cancel);
            first = frames;
            stage = Metering;
        }
        if (!lit(lamp)) return done(Cancel);
        if (frames - first < 12 || !ready || cameraBusy) return Wait;
        if (!request(angle, full)) return done(Cancel);
        start = now;
        // ISP request() raises busy before returning. A locked still can be
        // finished before the UI samples busy again. RAW arms asynchronously.
        capturedBusy = synchronousBusy;
        stage = Capturing;
        return Wait;
    }
private:
    bool capturedBusy = false;
};
} // namespace camera_light
