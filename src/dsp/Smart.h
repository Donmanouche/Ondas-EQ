// Ondas EQ — smart filter: long-term spectrum analysis on the profile grid, profiles, correction model,
// minimum-phase kernel design. JUCE-free.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace ondas::smart {

// 128 points uniform on z = f / (2270 + f) (a Bark-like scale), 26 Hz .. 18.6 kHz
inline constexpr int kGridSize = 128;
using Curve = std::array<double, kGridSize>;
double gridHz(int i);
const Curve& grid();

struct Profile {
    std::string id, name;          // name uses " | " for categories, e.g. "Mixes | Ambient"
    Curve target{};                // target band level (dB, band power on the grid)
    Curve maxBoost{}, maxCut{};    // limits of the correction (dB, cut negative); also the adaptive soft limits
    // adaptive spreads (>= 1) above and below the target: how strongly a live deviation turns into correction
    Curve spreadUp{}, spreadDown{};
    double scale = 1.0;            // model gain for this profile
};

// A neutral profile: pink spectrum (equal power per octave), limits +-12 dB.
Profile pinkProfile();

// Long-term average spectrum (band power on the grid) of a mono signal; not real-time (FFT 8192, hop 4096).
class Analyzer {
public:
    explicit Analyzer(double sampleRate = 48000.0);
    void setSampleRate(double sampleRate);
    void reset();
    void push(const float* mono, int numSamples);
    [[nodiscard]] double seconds() const { return static_cast<double>(frames) * kHop / rate; }
    [[nodiscard]] bool hasData() const { return frames > 0; }
    [[nodiscard]] long frameCount() const { return frames; }   // frames analysed since reset (frame k is centred on
                                                               // sample (k - 1) * kHop + kFft / 2 of the pushed audio)
    [[nodiscard]] Curve spectrumDb() const;   // mean band power, dB
    // band power of each frame analysed since the last call (at most the last 256), oldest first
    void drainFrames(std::vector<Curve>& out);

    static constexpr int kFft = 8192, kHop = 4096;

private:
    void frame();
    double rate;
    std::vector<double> window, buffer;
    int fill = 0;
    long frames = 0;
    Curve power{};
    std::vector<Curve> recent;
    std::vector<int> binBand;   // FFT bin -> grid band (-1 = outside)
};

// Correction curve (dB) for a spectrum and a profile: limits(scale * smooth(target - spectrum)), mean removed.
Curve correction(const Profile& p, const Curve& spectrumDb);

// Profile target learnt from tracks: mean of their spectra, normalised to 0 dB mean.
Profile profileFromSpectra(const std::string& id, const std::string& name, const std::vector<Curve>& spectra);

// Minimum-phase FIR (length n, power of two) with the magnitude of `curveDb` (on the grid, interpolated in log f,
// flat extension outside), via the real cepstrum.
std::vector<float> minimumPhaseKernel(const Curve& curveDb, double sampleRate, int n);
// Same from any magnitude response, `dbAt(f)` in dB.
std::vector<float> minimumPhaseKernel(const std::function<double(double)>& dbAt, double sampleRate, int n);

// Smart weights: frequency zones that set how much of the correction is applied.
enum class WeightMode : int { Track, Group, TrackAndGroup };
struct Weight {
    bool on = false;
    double freq = 600.0;      // Hz, centre of the zone
    double width = 70.0;      // 0..100
    double strength = 60.0;   // -100..100 (% of the correction; negative inverts it)
    double slopeLow = 2.0, slopeHigh = 2.0;   // 0..10, steepness of the zone edges
    double smoothing = 25.0;  // 0..100, frequency smoothing of the correction inside the zone
    double adaptive = 0.0;    // 0..100 (stored; not modelled yet)
    WeightMode mode = WeightMode::Group;
    bool operator==(const Weight&) const = default;
};
inline constexpr double kDefaultFactor = 0.6;   // applied part of the correction when no track weight is active

// Zone gain (0..1) at a frequency: logistic in octaves from the centre, half-width 1.30 + 0.049 * width octaves.
double weightWindow(const Weight& w, double freq);
// Applied curve for the track: correction x (active track weights ? the strongest weighted zone : kDefaultFactor).
Curve applyWeights(const Curve& correctionDb, const Weight* weights, int count);
// Group response shaped by the group-mode zones (Group, Track + Group); unchanged when there are none.
Curve applyGroupWeights(const Curve& groupDb, const Weight* weights, int count);

// Share of the correction applied at a frequency: the strongest active track zone, 0 outside every zone, or
// `fallback` when no track zone is active.
double weightFactor(const Weight* weights, int count, double freq, double fallback);

// Same, and the index of the winning zone (-1: none, fallback applied).
double weightFactor(const Weight* weights, int count, double freq, double fallback, int& winner);

// Adaptive zones. The live response (dB, on the grid) of a live band-power spectrum (linear, mean of recent frames)
// against a profile, per band: d = 10 log10(x / sum x) - target (target normalised to unit total power);
// (a, s) = d >= 0 ? (spreadUp, maxBoost) : (spreadDown, maxCut); y = s tanh(d / s);
// power ratio 10^(0.25 y (1/a - 1)); 3-band moving average; geometric mean brought to 1; as an amplitude in dB.
Curve adaptiveResponseDb(const Profile& p, const Curve& livePower);
// Share of the way from the correction to the live response at an Adaptive setting (0..100): log10(e) (a/100)^1.3.
double adaptiveBlend(double adaptive);

// Magnitude (dB) of a grid curve at any frequency (log-frequency interpolation, flat outside).
double curveAt(const Curve& curveDb, double freq);

} // namespace ondas::smart
