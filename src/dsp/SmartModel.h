// Ondas EQ — the trained smart model: from the statistics of a track's analysis frames and a profile, the
// correction curve (dB on the profile grid, mean removed). Inference of tools/ondas_train's network (convolutions
// along the bands with a global context channel), added to the rule-based correction it was trained on top of.
// JUCE-free; the weights are loaded by the plug-in from the open model file.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

#include "dsp/Smart.h"

namespace ondas::smart {

// per band, over the frames, of 10 log10(band power): mean, standard deviation, 10th and 90th percentiles
struct FrameStats {
    Curve mean{}, std{}, p10{}, p90{};
    bool valid = false;
};
FrameStats frameStats(const std::vector<Curve>& framesPower);

class Model {
public:
    struct Conv {   // weights [out][in][kernel], bias [out]
        int out = 0, in = 0, k = 0;
        std::vector<float> w, b;
    };
    int width = 32;
    double ruleK = 0.5;
    bool residual = true;
    Conv c1, c2, c3, o;
    std::string description;

    [[nodiscard]] bool valid() const;
    // the correction for these statistics and this profile (dB, mean removed)
    [[nodiscard]] Curve correction(const FrameStats& s, const Profile& p) const;
};

} // namespace ondas::smart
