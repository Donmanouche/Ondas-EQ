// Ondas EQ — output Mid/Side stage: balance, side pan, solo (JUCE-free).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace ondas {

enum class MsSolo : int { None, Mid, Side };

struct MidSideSettings {
    double balance = 50.0;   // 0 = side only .. 50 = neutral .. 100 = mid only
    double sidePan = 0.0;    // -100 .. 100: moves the side signal toward one channel
    MsSolo solo = MsSolo::None;
    bool operator==(const MidSideSettings&) const = default;
};

class MidSideStage {
public:
    void set(const MidSideSettings& s) { target = s; }
    void reset() { current = gains(target); }
    // in-place stereo; gains ramp linearly over the block
    void process(float* left, float* right, int numSamples);
    [[nodiscard]] bool isNeutral() const;

private:
    struct Gains {
        double mid = 1, side = 1, sideL = 1, sideR = 1;
        bool operator==(const Gains&) const = default;
    };
    static Gains gains(const MidSideSettings& s);
    MidSideSettings target;
    Gains current;
};

} // namespace ondas
