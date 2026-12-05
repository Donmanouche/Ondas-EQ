// Ondas EQ — dynamic unmasking: a track's group cut follows, band by band, how much the tracks it gives way to play
// at each moment, instead of staying in place.
// - Every member measures its activity: in kActivityBands octave bands, its level against the band's recent loud
//   level (0 = silent there, 1 = playing as loud as lately), and sends it to the group about 30 times a second.
// - The leader gives each member its cut with, per band, the share due to each protected track (Derived sources).
// - The member turns its cut into a few EQ bands (bells and shelves); each band's gain is its static gain times the
//   strongest share x activity of the protected tracks at its frequency. A protected track not heard counts as
//   playing (the static cut).
// JUCE-free.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <optional>
#include <vector>

#include "dsp/Equalizer.h"
#include "group/Protocol.h"

namespace ondas::group {

// Audio thread: octave-band envelopes (dBFS, power, fast attack, release about 80 ms) of a track.
class ActivityMeter {
public:
    void prepare(double sampleRate);
    void reset();
    void process(const float* left, const float* right, int n);   // right may be null
    [[nodiscard]] std::array<float, kActivityBands> levelsDb() const;

private:
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double run(double x) {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
    std::array<Biquad, kActivityBands> filter{};
    std::array<double, kActivityBands> env{};
    double attack = 0.0, release = 0.0;
    std::array<std::atomic<float>, kActivityBands> level{};
};

// The activity of a band: its level against its recent loud level `refDb` (0 when 24 dB or more below it or under
// -75 dBFS, 1 within 6 dB of it, smooth in between).
float activityOf(double levelDb, double refDb);

// Worker thread: levels -> activity, with each band's recent loud level (rises at once, falls by 1.5 dB a second).
class ActivityTracker {
public:
    std::array<float, kActivityBands> update(const std::array<float, kActivityBands>& levelsDb, double dtSeconds);
    void reset() { ref.fill(-200.0); }

private:
    std::array<double, kActivityBands> ref = [] {
        std::array<double, kActivityBands> r{};
        r.fill(-200.0);
        return r;
    }();
};

// A member's cut as EQ bands, each with the shares of the protected tracks at its frequency.
struct DynamicCutPlan {
    struct Band {
        BandParams params;                  // static gain (dB, <= 0)
        std::vector<std::pair<Uuid, float>> shares;   // protected track, share 0..1 at this band
    };
    std::vector<Band> bands;
    [[nodiscard]] bool empty() const { return bands.empty(); }
};

// The plan for a cut (dB on the smart grid) and its sources; at most `maxBands` bands.
DynamicCutPlan planDynamicCut(const smart::Curve& cutDb, const std::vector<CutSource>& sources, double sampleRate, int maxBands = 8);

// Each band's gain factor (0..1) for the protected tracks' activities (`activity(uuid)`: nothing = not heard,
// counted as playing).
template <typename ActivityOf>
std::vector<float> dynamicFactors(const DynamicCutPlan& plan, ActivityOf activity) {
    std::vector<float> f(plan.bands.size(), 0.f);
    for (size_t k = 0; k < plan.bands.size(); ++k) {
        const int band = activityBandOf(plan.bands[k].params.freq);
        float most = 0.f;
        for (const auto& [track, share] : plan.bands[k].shares) {
            const std::optional<std::array<float, kActivityBands>> a = activity(track);
            most = std::max(most, share * (a ? (*a)[static_cast<size_t>(band)] : 1.f));
        }
        f[k] = plan.bands[k].shares.empty() ? 1.f : most;
    }
    return f;
}

} // namespace ondas::group
