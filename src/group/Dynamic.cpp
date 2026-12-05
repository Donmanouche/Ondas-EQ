// SPDX-License-Identifier: AGPL-3.0-or-later
#include "group/Dynamic.h"

#include <algorithm>
#include <cmath>

#include "dsp/BandFit.h"
#include "dsp/Match.h"

namespace ondas::group {

void ActivityMeter::prepare(double sampleRate) {
    const double sr = sampleRate > 0 ? sampleRate : 48000.0;
    for (int b = 0; b < kActivityBands; ++b) {   // band-pass, about one octave wide (RBJ, 0 dB peak)
        const double f0 = std::min(activityBandHz(b), 0.45 * sr);
        const double w = 2.0 * M_PI * f0 / sr, q = 1.41, alpha = std::sin(w) / (2.0 * q), a0 = 1.0 + alpha;
        auto& f = filter[static_cast<size_t>(b)];
        f.b0 = alpha / a0;
        f.b1 = 0.0;
        f.b2 = -alpha / a0;
        f.a1 = -2.0 * std::cos(w) / a0;
        f.a2 = (1.0 - alpha) / a0;
    }
    attack = 1.0 - std::exp(-1.0 / (0.005 * sr));
    release = 1.0 - std::exp(-1.0 / (0.080 * sr));
    reset();
}

void ActivityMeter::reset() {
    for (auto& f : filter) f.z1 = f.z2 = 0.0;
    env.fill(0.0);
    for (auto& l : level) l.store(-200.f);
}

void ActivityMeter::process(const float* left, const float* right, int n) {
    for (int b = 0; b < kActivityBands; ++b) {
        auto& f = filter[static_cast<size_t>(b)];
        double e = env[static_cast<size_t>(b)];
        for (int i = 0; i < n; ++i) {
            const double x = right ? 0.5 * (static_cast<double>(left[i]) + right[i]) : left[i];
            const double y = f.run(x), p = y * y;
            e += (p > e ? attack : release) * (p - e);
        }
        if (!std::isfinite(e)) {
            e = 0.0;
            f.z1 = f.z2 = 0.0;
        }
        env[static_cast<size_t>(b)] = e;
        level[static_cast<size_t>(b)].store(static_cast<float>(10.0 * std::log10(std::max(2.0 * e, 1e-20))));
    }
}

std::array<float, kActivityBands> ActivityMeter::levelsDb() const {
    std::array<float, kActivityBands> out{};
    for (int b = 0; b < kActivityBands; ++b) out[static_cast<size_t>(b)] = level[static_cast<size_t>(b)].load();
    return out;
}

float activityOf(double levelDb, double refDb) {
    if (levelDb < -75.0) return 0.f;
    const double x = std::clamp((levelDb - (refDb - 24.0)) / 18.0, 0.0, 1.0);
    return static_cast<float>(x * x * (3.0 - 2.0 * x));
}

std::array<float, kActivityBands> ActivityTracker::update(const std::array<float, kActivityBands>& levelsDb, double dt) {
    std::array<float, kActivityBands> a{};
    for (int b = 0; b < kActivityBands; ++b) {
        auto& r = ref[static_cast<size_t>(b)];
        const double l = levelsDb[static_cast<size_t>(b)];
        r = std::max(l, r - 1.5 * std::max(dt, 0.0));
        a[static_cast<size_t>(b)] = activityOf(l, r);
    }
    return a;
}

DynamicCutPlan planDynamicCut(const smart::Curve& cutDb, const std::vector<CutSource>& sources, double sampleRate, int maxBands) {
    DynamicCutPlan plan;
    double deepest = 0.0;
    for (double v : cutDb) deepest = std::min(deepest, v);
    if (deepest > -0.2) return plan;   // nothing worth a band
    std::vector<double> curve(match::kPoints);
    for (int i = 0; i < match::kPoints; ++i) curve[static_cast<size_t>(i)] = smart::curveAt(cutDb, match::gridHz(i));
    for (const auto& p : bandfit::bandsForCurve(curve, sampleRate, maxBands, ChannelMode::Stereo)) {
        DynamicCutPlan::Band band{p, {}};
        for (const auto& s : sources) {
            const double share = std::clamp(smart::curveAt(s.share, p.freq), 0.0, 1.0);
            if (share > 0.05) band.shares.emplace_back(s.track, static_cast<float>(share));
        }
        plan.bands.push_back(band);
    }
    return plan;
}

} // namespace ondas::group
