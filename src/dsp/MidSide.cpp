// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dsp/MidSide.h"

#include <algorithm>

namespace ondas {

MidSideStage::Gains MidSideStage::gains(const MidSideSettings& s) {
    Gains g;
    g.mid = std::clamp(s.balance / 50.0, 0.0, 1.0);
    g.side = std::clamp((100.0 - s.balance) / 50.0, 0.0, 1.0);
    if (s.solo == MsSolo::Mid) g.side = 0.0;
    if (s.solo == MsSolo::Side) g.mid = 0.0;
    g.sideL = std::clamp(1.0 - s.sidePan / 100.0, 0.0, 1.0);
    g.sideR = std::clamp(1.0 + s.sidePan / 100.0, 0.0, 1.0);
    return g;
}

bool MidSideStage::isNeutral() const { return current == Gains{} && gains(target) == Gains{}; }

void MidSideStage::process(float* left, float* right, int n) {
    if (right == nullptr || n <= 0) return;
    const Gains g1 = gains(target), g0 = current;
    if (g0 == Gains{} && g1 == Gains{}) return;
    const double inv = 1.0 / n;
    for (int i = 0; i < n; ++i) {
        const double t = (i + 1) * inv;
        const double gm = g0.mid + (g1.mid - g0.mid) * t, gs = g0.side + (g1.side - g0.side) * t;
        const double gl = g0.sideL + (g1.sideL - g0.sideL) * t, gr = g0.sideR + (g1.sideR - g0.sideR) * t;
        const double m = 0.5 * (left[i] + right[i]) * gm, s = 0.5 * (left[i] - right[i]) * gs;
        left[i] = static_cast<float>(m + gl * s);
        right[i] = static_cast<float>(m - gr * s);
    }
    current = g1;
}

} // namespace ondas
