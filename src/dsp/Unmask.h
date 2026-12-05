// Ondas EQ — group unmasking: a track yields (cuts) where a higher-priority track of its group is strong and
// overlaps it. JUCE-free.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <vector>

#include "dsp/Smart.h"

namespace ondas::unmask {

enum class Layer : int { Front, Middle, Back };

struct Member {
    smart::Curve spectrumDb{};   // long-term band power on the smart grid (absolute level, dB)
    Layer layer = Layer::Middle;
};

struct Settings {
    double impact = 100.0;   // 0..100 % of the computed response
    double maxCutDb = 9.0;   // deepest cut a track takes for its group
};

// Impact (0..100 %) to response scale: (impact / 100)^1.5.
double impactFactor(double impactPercent);

// Priority of `other` over `self`: 1 when it is in front, 0.5 on the same layer (both yield a little), 0 behind.
double priority(Layer self, Layer other);

// Group response (dB, <= 0) of `self` against the other members.
smart::Curve groupResponse(const Member& self, const std::vector<Member>& others, const Settings& s = {});

} // namespace ondas::unmask
