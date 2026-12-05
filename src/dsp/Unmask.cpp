// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dsp/Unmask.h"

#include <algorithm>
#include <cmath>

namespace ondas::unmask {
using smart::Curve;
using smart::kGridSize;

namespace {
double sigmoid(double x) { return 1.0 / (1.0 + std::exp(-x)); }

// how much a track is present in each band, from its own spectral shape (0..1): bands within ~15 dB of the
// track's loudest region count, quieter ones fade out
Curve presence(const Curve& s) {
    Curve sm{};
    for (int i = 0; i < kGridSize; ++i) {   // 5-point smoothing (≈ 1/3 octave in the mids)
        double a = 0;
        for (int k = -2; k <= 2; ++k) a += s[std::clamp(i + k, 0, kGridSize - 1)];
        sm[i] = a / 5.0;
    }
    const double peak = *std::max_element(sm.begin(), sm.end());
    Curve p{};
    for (int i = 0; i < kGridSize; ++i) p[i] = sigmoid((sm[i] - (peak - 15.0)) / 3.0);
    return p;
}
} // namespace

double impactFactor(double impactPercent) {
    const double x = std::clamp(impactPercent / 100.0, 0.0, 1.0);
    return x * std::sqrt(x);   // (impact / 100)^1.5, the reference's impact law
}

double priority(Layer self, Layer other) {
    const int d = static_cast<int>(self) - static_cast<int>(other);   // > 0: other is in front of self
    return d > 0 ? 1.0 : (d == 0 ? 0.5 : 0.0);
}

Curve groupResponse(const Member& self, const std::vector<Member>& others, const Settings& s) {
    Curve out{};
    if (others.empty() || s.impact <= 0.0) return out;
    const Curve ps = presence(self.spectrumDb);
    Curve mask{};
    for (const auto& o : others) {
        const double prio = priority(self.layer, o.layer);
        if (prio <= 0.0) continue;
        const Curve po = presence(o.spectrumDb);
        for (int i = 0; i < kGridSize; ++i) {
            // the other track masks this one where both are present and the other is at least as loud
            const double louder = sigmoid((o.spectrumDb[i] - self.spectrumDb[i] + 6.0) / 2.0);   // ≈ 1 from equal level up
            mask[i] = std::max(mask[i], prio * ps[i] * po[i] * louder);
        }
    }
    // spread over neighbouring bands so the cut is a smooth curve, not band-by-band notches
    for (int i = 0; i < kGridSize; ++i) {
        double a = 0, w = 0;
        for (int k = -4; k <= 4; ++k) {
            const double wk = 1.0 - std::abs(k) / 5.0;
            a += wk * mask[std::clamp(i + k, 0, kGridSize - 1)];
            w += wk;
        }
        out[i] = -s.maxCutDb * impactFactor(s.impact) * (a / w);
    }
    return out;
}

} // namespace ondas::unmask
