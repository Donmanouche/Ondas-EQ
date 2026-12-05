// Ondas EQ — EQ matching: spectra of a reference and of the input on a fine log grid, and the curve that turns
// the input's spectrum into the reference's. JUCE-free.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>

#include <array>
#include <vector>

#include "dsp/Smart.h"

namespace ondas::match {

// 4096 points, f_i = 20 * 1000^(i / 4095) Hz (20 Hz .. 20 kHz), the grid of imported analysis files
inline constexpr int kPoints = 4096;
double gridHz(int i);
// value of a grid curve at f (interpolated in log f, held flat outside the grid)
double curveAt(const std::vector<double>& c, double f);

// Spectra on the grid are amplitudes, defined like the imported analysis files (so both compare directly):
// - FFT of 16384 samples, Hann window, amplitude |X| * 2 / N per bin (a sine of amplitude A reads A / 2);
// - each frame in natural log, with a floor of 1e-10;
// - average: mean of the log frames whose loudest bin reaches 1e-4 (-80 dB; quieter frames are skipped);
// - maximum: the largest 0.3 s moving average of the log frames (every frame, from the first one);
// - back to linear, then to the grid: below the point where the grid gets coarser than the FFT bins,
//   interpolation in log between bins (Catmull-Rom on local peaks); above, the loudest bin of each band.
// The frame hop is 1024 samples (statistically equivalent to a finer hop for these two statistics).
// Channel 0 = Mid (or Left), 1 = Side (or Right).
using Spectrum = std::vector<double>;
struct Analysis {
    bool defined = false;
    std::array<Spectrum, 2> avg, max;   // long-term average; maximum of the 0.3 s average
    double seconds = 0;
};

// FFT bins -> grid, for one FFT size and sample rate
class GridMap {
public:
    void setup(int fftSize, double sampleRate);
    // `bins`: linear values of the N/2+1 bins
    void apply(const std::vector<double>& bins, Spectrum& out) const;

private:
    std::vector<double> pos;   // fractional bin index of each grid point
    int interpolated = 0;      // grid points below this one are interpolated
    int usedBins = 0;
};

class Analyzer {
public:
    explicit Analyzer(double sampleRate = 48000.0);
    void setSampleRate(double sampleRate);
    void reset();
    // two signals already in the matching domain (Mid/Side or Left/Right); ch1 may be null (mono)
    void push(const float* ch0, const float* ch1, int n);
    [[nodiscard]] bool hasData() const { return frames > 0; }
    [[nodiscard]] double seconds() const { return static_cast<double>(frames) * kHop / rate; }
    [[nodiscard]] Analysis result() const;
    // short-term spectrum for dynamic matching: exponential average (in log) with time constant `tauSeconds`
    void setShortTermTau(double tauSeconds) { shortTau = tauSeconds; }
    [[nodiscard]] Analysis shortTerm() const;

    static constexpr int kFft = 16384, kHop = 1024, kBins = kFft / 2 + 1;
    static constexpr double kFloor = 1e-10, kGate = 1e-4, kMaxSeconds = 0.3;

private:
    void frame();
    double rate;
    double shortTau = 2.0;
    std::vector<double> window, re, im;
    std::array<std::vector<double>, 2> buffer, sumLog, ringSum, peak, recent;
    std::array<std::vector<float>, 2> ring;   // the last `ringSize` log frames
    std::array<long, 2> kept{};               // frames counted in the average
    int ringSize = 1, ringPos = 0, ringCount = 0;
    GridMap map;
    int fill = 0;
    long frames = 0;
};

struct Range {
    double minHz = 0.0, maxHz = 0.0;   // 0 = no limit
    bool operator==(const Range&) const = default;
};

// The matching curve follows the file-writing tool's own engine:
//  1. each spectrum = (1 - x) * average + x * maximum (amplitudes; x = Average vs. Max);
//  2. Gaussian smoothing along the grid, width W = min(4096 * smoothness, 4096) points
//     (weights exp(-(2k/W)^2), k = -ceil(W)..ceil(W), edges extended), still in amplitude; Analytical smoothing
//     a blends it with the analytical smoother, max_k exp(-(2k/W)^2) * x[i + k]: (1 - a) * standard + a * that;
//  3. (no level normalisation here: see 8);
//  4. to dB (floor 1e-10);
//  5. Shift (semitones, 34.2505 grid points each) moves the reference up or down; Auto shift adds the upward
//     shift (0..12 semitones) that minimises the mean absolute difference with the input;
//  6. curve = reference - input; its level difference is its mean over grid points 128..3967;
//  7. outside the frequency range the curve is held at its value at the limit (the side channel uses the mid
//     limits when its own are off);
//  8. levels aligned: the first channel's level difference is removed from both channels (only the shapes are
//     compared; the second channel keeps its level relative to the first);
//  9. soft-limited to Gain limit (softLimit), then scaled by Amount (dry/wet).
// Unlike the tool, a level difference never enters the curve (it would only use up the Gain limit); the reference's
// loudness can be reached after the correction instead (Settings::matchLevel, applied by the plug-in).
struct Settings {
    double smoothness = 10.0;    // 0..20 %
    double analyticalSmoothing = 0.0;   // 0..100 %: blend towards a Gaussian-weighted maximum (keeps peaks)
    double avgVsMax = 0.0;       // 0..100 %
    int quality = 4;             // 1..8: FIR length only
    double shiftSemitones = 0.0; // -24..24
    bool autoShift = false;
    // the curve never carries the level difference of the two spectra (only their shapes are compared); matchLevel
    // then adds, after the correction, the gain that brings the input to the reference's loudness (see loudnessDb)
    bool matchLevel = false;
    double gainLimitDb = 36.0;   // 0..36, a soft limit (softLimit)
    double amount = 100.0;       // 0..200 %
    bool individualReference = true, individualInput = true;   // else channel 0 is used for both
    std::array<Range, 2> range{};   // per channel; side limits at 0 follow the mid ones
    bool operator==(const Settings&) const = default;
};

inline constexpr double kPointsPerSemitone = 34.25052395110187;
inline constexpr int kMaxAutoShiftPoints = 411;   // 12 semitones

// Filter size for the quality (1..8) at a sample rate: the power of two nearest to 512 * 2^quality * rate / 48000
// (8192 at quality 4, 48 kHz).
int kernelLength(int quality, double sampleRate);

// The filter for a matching curve, designed as the file-writing tool's engine does:
//  - curve -> FFT bins: below the point where the grid gets coarser than the bins, each bin takes the last grid
//    point inside it; above, linear interpolation between grid points; flat beyond the grid;
//  - minimum phase (n samples): magnitudes in the real-FFT "Perm" layout with real = imaginary = magnitude,
//    inverse FFT, halves swapped, real cepstrum over 2n points (zero-padded), first n samples, x 0.70795
//    (the sqrt 2 of the layout);
//  - linear phase (2n samples, latency n): the impulse response of the tool's STFT (Hann / Hann, hop n/16)
//    applying the real gains: h0[d mod n] * T(d), T the normalised window autocorrelation.
std::vector<float> designFilter(const std::vector<double>& curveDb, double sampleRate, int n, bool minimumPhase);

struct MatchResult {
    std::array<std::vector<double>, 2> curve;   // dB on the grid, per channel
    int shiftPoints = 0;                        // shift applied to the reference (channel 0), grid points
    int autoShiftPoints = 0;                    // part found by Auto shift
};

// The matching curves. A channel missing in either analysis gets a flat curve.
MatchResult match(const Analysis& reference, const Analysis& input, const Settings& s);
// compatibility helper: the curves only
inline std::array<std::vector<double>, 2> matchCurves(const Analysis& reference, const Analysis& input, const Settings& s) {
    return match(reference, input, s).curve;
}

// Blend of the average and maximum spectra of one channel, in dB (display).
std::vector<double> blendDb(const Analysis& a, int channel, double avgVsMax);

// Smart-profile spectrum of an analysis: band power (dB) on the profile grid, from the channel-0 average read as a
// power density (each band integrates it over its width), as the smart analyser measures a track
smart::Curve profileSpectrum(const Analysis& a);

// Loudness of an analysis (dB, both channels' power summed, K-weighted as in BS.1770), optionally through a correction
// curve per channel (dB on the grid). Differences of it compare two analyses' loudness.
double loudnessDb(const Analysis& a, const std::array<std::vector<double>, 2>* curvesDb = nullptr);

// The gain limit as a soft knee: a correction up to kSoftKnee of the limit passes unchanged, beyond it eases into the
// limit (never reached, no change of slope at the knee) instead of being clipped flat.
inline constexpr double kSoftKnee = 0.6;
inline double softLimit(double v, double limit) {
    if (limit <= 0.0) return 0.0;
    const double k = kSoftKnee * limit, a = std::abs(v);
    if (a <= k) return v;
    const double out = k + (limit - k) * std::tanh((a - k) / (limit - k));
    return v < 0.0 ? -out : out;
}

// The reverse: a reference analysis whose profile spectrum is `target` (band power on the profile grid), levelled on
// `input` (same mean level over the matched range) and with the input's peak-to-average spread. In the Mid/Side
// domain the profile shapes the Mid only: the Side reference is the input's (a flat Side curve).
Analysis profileReference(const smart::Curve& target, const Analysis& input, bool midSide);

} // namespace ondas::match
