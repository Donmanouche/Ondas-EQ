// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dsp/Match.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include "dsp/LinearPhase.h"   // fft()

namespace ondas::match {
namespace {
const double kLogSpan = std::log(1000.0);             // natural-log width of the grid



} // namespace

double gridHz(int i) { return 20.0 * std::pow(1000.0, static_cast<double>(i) / (kPoints - 1)); }

double curveAt(const std::vector<double>& c, double f) {
    if (c.size() != static_cast<size_t>(kPoints)) return 0.0;
    const double x = std::log(std::max(f, 1e-3) / 20.0) / kLogSpan * (kPoints - 1);
    if (x <= 0.0) return c.front();
    if (x >= kPoints - 1) return c.back();
    const auto i = static_cast<size_t>(x);
    const double t = x - static_cast<double>(i);
    return c[i] + t * (c[i + 1] - c[i]);
}

void GridMap::setup(int fftSize, double sampleRate) {
    pos.resize(kPoints);
    const double nyquist = (sampleRate - 2.0) * 0.5;
    for (int i = 0; i < kPoints; ++i)
        pos[static_cast<size_t>(i)] = static_cast<float>(std::min(gridHz(i), nyquist) * fftSize / sampleRate);
    interpolated = kPoints;
    for (int i = 1; i < kPoints; ++i)
        if (pos[static_cast<size_t>(i)] - pos[static_cast<size_t>(i - 1)] > 1.0) {   // the grid gets coarser than the bins
            interpolated = i;
            break;
        }
    usedBins = std::min(static_cast<int>(pos.back()) + 2, fftSize / 2 + 1);
}

void GridMap::apply(const std::vector<double>& bins, Spectrum& out) const {
    out.assign(kPoints, 0.0);
    const int nb = std::min(usedBins, static_cast<int>(bins.size()));
    std::vector<double> v(static_cast<size_t>(nb));
    for (int k = 0; k < nb; ++k) v[static_cast<size_t>(k)] = std::log(bins[static_cast<size_t>(k)] + 1e-15);
    // fine region: interpolation in log between bins, Catmull-Rom when one of the two bins is a local peak
    for (int i = 0; i < interpolated; ++i) {
        const double p = pos[static_cast<size_t>(i)];
        const int k = std::clamp(static_cast<int>(p), 0, nb - 2);
        const double t = p - k;
        const double p1 = v[static_cast<size_t>(k)], p2 = v[static_cast<size_t>(k + 1)];
        double y = p1 + t * (p2 - p1);
        if (k > 0 && k < nb - 2) {
            const double p0 = v[static_cast<size_t>(k - 1)], p3 = v[static_cast<size_t>(k + 2)];
            if ((p2 < p1 && p0 < p1) || (p1 < p2 && p3 < p2))
                y = t * (p2 - p0) * 0.5 + t * t * t * (p3 + (p1 - p2) * 3.0 - p0) * 0.5
                    + t * t * (-(0.5 * (p1 * 5.0 + p3)) + p2 * 2.0 + p0) + p1;
        }
        out[static_cast<size_t>(i)] = std::exp(y);
    }
    // coarse region: the loudest bin of each band (int(pos[i-1]) .. int(pos[i]) - 1)
    for (int i = std::max(interpolated, 1); i < kPoints; ++i) {
        const int lo = static_cast<int>(pos[static_cast<size_t>(i - 1)]), hi = std::min(static_cast<int>(pos[static_cast<size_t>(i)]), nb);
        if (hi <= lo) break;   // past the top of the spectrum: the rest stays 0
        double m = bins[static_cast<size_t>(lo)];
        for (int k = lo + 1; k < hi; ++k) m = std::max(m, bins[static_cast<size_t>(k)]);
        out[static_cast<size_t>(i)] = m;
    }
}

Analyzer::Analyzer(double sampleRate) : rate(sampleRate) { setSampleRate(sampleRate); }

void Analyzer::setSampleRate(double sampleRate) {
    rate = sampleRate;
    window.resize(kFft);
    for (int i = 0; i < kFft; ++i) window[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / kFft);
    re.assign(kFft, 0.0);
    im.assign(kFft, 0.0);
    // the 0.3 s moving average of the maximum, in frames of this hop
    ringSize = std::max(1, static_cast<int>(std::lround(kMaxSeconds * sampleRate / kHop)));
    map.setup(kFft, sampleRate);
    reset();
}

void Analyzer::reset() {
    fill = 0;
    frames = 0;
    ringPos = ringCount = 0;
    kept = {};
    for (size_t c = 0; c < 2; ++c) {
        buffer[c].assign(kFft, 0.0);
        for (auto* v : {&sumLog, &ringSum, &recent}) (*v)[c].assign(kBins, 0.0);
        peak[c].assign(kBins, std::log(kFloor));
        ring[c].assign(static_cast<size_t>(ringSize) * kBins, 0.f);
    }
}

void Analyzer::push(const float* ch0, const float* ch1, int n) {
    for (int i = 0; i < n; ++i) {
        buffer[0][static_cast<size_t>(fill)] = ch0[i];
        buffer[1][static_cast<size_t>(fill)] = ch1 ? ch1[i] : ch0[i];
        if (++fill == kFft) {
            frame();
            for (auto& b : buffer) std::copy(b.begin() + kHop, b.end(), b.begin());
            fill = kFft - kHop;
        }
    }
}

void Analyzer::frame() {
    // both channels in one complex FFT: X = FFT(a + i b), A_k = (X_k + conj X_-k) / 2, B_k = (X_k - conj X_-k) / 2i
    for (int i = 0; i < kFft; ++i) {
        const auto ui = static_cast<size_t>(i);
        re[ui] = buffer[0][ui] * window[ui];
        im[ui] = buffer[1][ui] * window[ui];
    }
    fft(re, im, false);
    const double norm = 2.0 / kFft;
    const double aShort = 1.0 - std::exp(-(kHop / rate) / std::max(shortTau, kHop / rate));
    const double logFloor = std::log(kFloor), gate = std::log(kGate);
    std::array<std::vector<double>, 2> lg{std::vector<double>(kBins), std::vector<double>(kBins)};
    std::array<double, 2> loudest{logFloor, logFloor};
    for (int k = 0; k < kBins; ++k) {
        const auto uk = static_cast<size_t>(k), um = static_cast<size_t>((kFft - k) % kFft);
        const double ar = 0.5 * (re[uk] + re[um]), ai = 0.5 * (im[uk] - im[um]);
        const double br = 0.5 * (im[uk] + im[um]), bi = -0.5 * (re[uk] - re[um]);
        const double amp[2] = {std::sqrt(ar * ar + ai * ai) * norm, std::sqrt(br * br + bi * bi) * norm};
        for (size_t c = 0; c < 2; ++c) {
            lg[c][uk] = std::max(std::log(std::max(amp[c], 1e-300)), logFloor);
            loudest[c] = std::max(loudest[c], lg[c][uk]);
        }
    }
    const int slot = ringPos;
    ringPos = (ringPos + 1) % ringSize;
    ringCount = std::min(ringCount + 1, ringSize);
    for (size_t c = 0; c < 2; ++c) {
        const bool counted = loudest[c] >= gate;   // the average skips (near-)silent frames
        if (counted) ++kept[c];
        float* old = ring[c].data() + static_cast<size_t>(slot) * kBins;
        for (size_t k = 0; k < static_cast<size_t>(kBins); ++k) {
            const double x = lg[c][k];
            if (counted) sumLog[c][k] += x;
            ringSum[c][k] += x - old[k];   // the slot still holds the frame leaving the window (0 at the start)
            old[k] = static_cast<float>(x);
            peak[c][k] = std::max(peak[c][k], ringSum[c][k] / ringCount);
            recent[c][k] = frames == 0 ? x : recent[c][k] + aShort * (x - recent[c][k]);
        }
    }
    ++frames;
}

Analysis Analyzer::result() const {
    Analysis a;
    if (frames == 0) return a;
    a.defined = true;
    a.seconds = seconds();
    std::vector<double> lin(kBins);
    for (size_t c = 0; c < 2; ++c) {
        for (size_t k = 0; k < lin.size(); ++k) lin[k] = kept[c] > 0 ? std::exp(sumLog[c][k] / kept[c]) : kFloor;
        map.apply(lin, a.avg[c]);
        for (size_t k = 0; k < lin.size(); ++k) lin[k] = std::exp(peak[c][k]);
        map.apply(lin, a.max[c]);
    }
    return a;
}

Analysis Analyzer::shortTerm() const {
    Analysis a;
    if (frames == 0) return a;
    a.defined = true;
    a.seconds = std::min(seconds(), shortTau);
    std::vector<double> lin(kBins);
    for (size_t c = 0; c < 2; ++c) {
        for (size_t k = 0; k < lin.size(); ++k) lin[k] = std::exp(recent[c][k]);
        map.apply(lin, a.avg[c]);
        a.max[c] = a.avg[c];
    }
    return a;
}

int kernelLength(int quality, double sampleRate) {
    const int target = static_cast<int>(std::lround((512 << std::clamp(quality, 1, 8)) * sampleRate / 48000.0));
    int upper = 1;
    while (upper < target) upper *= 2;
    const int lower = std::max(1, upper / 2);
    return (upper - target) < (target - lower) ? upper : lower;   // ties: the smaller one
}

std::vector<float> designFilter(const std::vector<double>& curveDb, double sampleRate, int n, bool minimumPhase) {
    std::vector<float> out(static_cast<size_t>(n), 0.f);
    if (curveDb.size() != static_cast<size_t>(kPoints) || n < 8) {
        out[minimumPhase ? 0 : static_cast<size_t>(n / 2)] = 1.f;
        return out;
    }
    // grid -> bins (dB)
    const int half = n / 2;
    std::vector<double> pos(kPoints), bins(static_cast<size_t>(half + 1), curveDb[0]);
    const double nyquist = (sampleRate - 2.0) * 0.5;
    for (int i = 0; i < kPoints; ++i)
        pos[static_cast<size_t>(i)] = static_cast<float>(std::min(gridHz(i), nyquist) * n / sampleRate);
    int k = 0;
    for (; k < kPoints && (k == 0 || pos[static_cast<size_t>(k)] - 1.0 <= pos[static_cast<size_t>(k - 1)]); ++k) {
        const int b = static_cast<int>(pos[static_cast<size_t>(k)]);
        if (b <= half) bins[static_cast<size_t>(b)] = curveDb[static_cast<size_t>(k)];
    }
    for (int j = std::max(k, 1); j < kPoints; ++j) {
        const double p0 = pos[static_cast<size_t>(j - 1)], p1 = pos[static_cast<size_t>(j)];
        if (p1 == p0) break;
        const double slope = (curveDb[static_cast<size_t>(j)] - curveDb[static_cast<size_t>(j - 1)]) / (p1 - p0);
        for (int b = static_cast<int>(p0); b <= std::min(static_cast<int>(p1), half); ++b)
            bins[static_cast<size_t>(b)] = slope * (b - p0) + curveDb[static_cast<size_t>(j - 1)];
    }
    for (int b = static_cast<int>(pos.back()); b <= half; ++b) bins[static_cast<size_t>(b)] = curveDb.back();
    for (auto& v : bins) v = std::exp(v * std::log(10.0) / 20.0);
    constexpr double kScale = 0.70795;
    if (!minimumPhase) {
        // the tool's linear-phase mode: an STFT (frames of n, Hann analysis and synthesis windows, hop n/16)
        // multiplying each frame's spectrum by the real gains. Its impulse response, exactly time-invariant at
        // that overlap: h0[d mod n] * T(d) for |d| < n, latency n, where h0 = inverse FFT of the gains and
        // T(d) = sum w(p) w(p + |d|) / sum w^2.
        std::vector<double> re(static_cast<size_t>(n), 0.0), im(static_cast<size_t>(n), 0.0);
        re[0] = bins[1];
        re[static_cast<size_t>(half)] = bins[static_cast<size_t>(half - 1)];
        for (int b = 1; b < half; ++b) re[static_cast<size_t>(b)] = re[static_cast<size_t>(n - b)] = bins[static_cast<size_t>(b)];
        fft(re, im, true);
        std::vector<double> w(static_cast<size_t>(n));
        double w2 = 0.0;
        for (int i = 0; i < n; ++i) {
            w[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / n);
            w2 += w[static_cast<size_t>(i)] * w[static_cast<size_t>(i)];
        }
        std::vector<double> ar(static_cast<size_t>(2 * n), 0.0), ai(static_cast<size_t>(2 * n), 0.0);   // window autocorrelation
        std::copy(w.begin(), w.end(), ar.begin());
        fft(ar, ai, false);
        for (size_t i = 0; i < ar.size(); ++i) {
            ar[i] = ar[i] * ar[i] + ai[i] * ai[i];
            ai[i] = 0.0;
        }
        fft(ar, ai, true);
        std::vector<float> lin(static_cast<size_t>(2 * n), 0.f);
        for (int d = -(n - 1); d < n; ++d) {
            const double t = ar[static_cast<size_t>(std::abs(d))] / w2;
            lin[static_cast<size_t>(n + d)] = static_cast<float>(re[static_cast<size_t>(((d % n) + n) % n)] * t);
        }
        return lin;
    }
    // minimum phase: "Perm" layout with real = imaginary = magnitude, inverse FFT, halves swapped
    std::vector<double> re(static_cast<size_t>(n), 0.0), im(static_cast<size_t>(n), 0.0);
    re[0] = bins[1];
    re[static_cast<size_t>(half)] = bins[static_cast<size_t>(half - 1)];
    for (int b = 1; b < half; ++b) {
        re[static_cast<size_t>(b)] = bins[static_cast<size_t>(b)];
        im[static_cast<size_t>(b)] = bins[static_cast<size_t>(b)];
        re[static_cast<size_t>(n - b)] = bins[static_cast<size_t>(b)];
        im[static_cast<size_t>(n - b)] = -bins[static_cast<size_t>(b)];
    }
    fft(re, im, true);
    std::vector<double> h(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) h[static_cast<size_t>(i)] = re[static_cast<size_t>((i + half) % n)];   // halves swapped
    // minimum phase: real cepstrum over 2n points
    const int m = 2 * n;
    std::vector<double> xr(static_cast<size_t>(m), 0.0), xi(static_cast<size_t>(m), 0.0);
    std::copy(h.begin(), h.end(), xr.begin());
    fft(xr, xi, false);
    for (int i = 0; i < m; ++i) {
        const auto ui = static_cast<size_t>(i);
        xr[ui] = std::log(std::max(std::hypot(xr[ui], xi[ui]), 1e-10));
        xi[ui] = 0.0;
    }
    fft(xr, xi, true);
    for (int i = 1; i < m / 2; ++i) {
        xr[static_cast<size_t>(i)] *= 2.0;
        xi[static_cast<size_t>(i)] *= 2.0;
    }
    for (int i = m / 2; i < m; ++i) xr[static_cast<size_t>(i)] = xi[static_cast<size_t>(i)] = 0.0;
    fft(xr, xi, false);
    for (int i = 0; i < m; ++i) {
        const auto ui = static_cast<size_t>(i);
        const double e = std::exp(xr[ui]);
        xr[ui] = e * std::cos(xi[ui]);
        xi[ui] = e * std::sin(xi[ui]);
    }
    fft(xr, xi, true);
    for (int i = 0; i < n; ++i) out[static_cast<size_t>(i)] = static_cast<float>(kScale * xr[static_cast<size_t>(i)]);
    return out;
}

namespace {
bool hasChannel(const Analysis& a, size_t c) { return a.defined && a.avg[c].size() == static_cast<size_t>(kPoints); }

// (1 - x) * average + x * maximum, in amplitude
std::vector<double> blend(const Analysis& a, size_t c, double x) {
    std::vector<double> out(kPoints);
    const bool hasMax = a.max[c].size() == static_cast<size_t>(kPoints);
    for (size_t i = 0; i < out.size(); ++i) out[i] = (1.0 - x) * a.avg[c][i] + x * (hasMax ? a.max[c][i] : a.avg[c][i]);
    return out;
}

// Gaussian smoothing along the grid: width W points, weights exp(-(2k/W)^2) for |k| <= ceil(W), normalised,
// edges extended with the first and last values
void smoothGaussian(std::vector<double>& v, double width) {
    width = std::max(width, 1.0);
    const int r = static_cast<int>(std::ceil(width));
    std::vector<double> w(static_cast<size_t>(2 * r + 1));
    double sum = 0.0;
    for (int k = -r; k <= r; ++k) {
        const double x = 2.0 * k / width;
        w[static_cast<size_t>(k + r)] = std::exp(-x * x);
        sum += w[static_cast<size_t>(k + r)];
    }
    for (auto& x : w) x /= sum;
    const int n = static_cast<int>(v.size());
    std::vector<double> padded(static_cast<size_t>(n + 2 * r));
    for (int i = 0; i < n + 2 * r; ++i) padded[static_cast<size_t>(i)] = v[static_cast<size_t>(std::clamp(i - r, 0, n - 1))];
    for (int i = 0; i < n; ++i) {
        double acc = 0.0;
        const double* p = padded.data() + i;
        for (int k = 0; k <= 2 * r; ++k) acc += w[static_cast<size_t>(k)] * p[k];
        v[static_cast<size_t>(i)] = acc;
    }
}

// the "analytical" smoother: Gaussian-weighted maximum (weights with a peak of 1), edges extended
void smoothAnalytical(std::vector<double>& v, double width) {
    width = std::max(width, 1.0);
    const int r = static_cast<int>(std::ceil(width));
    std::vector<double> w(static_cast<size_t>(2 * r + 1));
    for (int k = -r; k <= r; ++k) {
        const double x = 2.0 * k / width;
        w[static_cast<size_t>(k + r)] = std::exp(-x * x);
    }
    const int n = static_cast<int>(v.size());
    std::vector<double> padded(static_cast<size_t>(n + 2 * r));
    for (int i = 0; i < n + 2 * r; ++i) padded[static_cast<size_t>(i)] = v[static_cast<size_t>(std::clamp(i - r, 0, n - 1))];
    for (int i = 0; i < n; ++i) {
        double m = -std::numeric_limits<double>::infinity();
        const double* p = padded.data() + i;
        for (int k = 0; k <= 2 * r; ++k) m = std::max(m, w[static_cast<size_t>(k)] * p[k]);
        v[static_cast<size_t>(i)] = m;
    }
}

void smooth(std::vector<double>& v, double width, double analytical) {
    if (analytical < 1e-8) {
        smoothGaussian(v, width);
    } else if (analytical > 0.99999999) {
        smoothAnalytical(v, width);
    } else {
        auto a = v;
        smoothGaussian(v, width);
        smoothAnalytical(a, width);
        for (size_t i = 0; i < v.size(); ++i) v[i] = (1.0 - analytical) * v[i] + analytical * a[i];
    }
}

void toDecibels(std::vector<double>& v) {
    for (auto& x : v) x = 20.0 / std::log(10.0) * std::log(std::max(x, 1e-10) + 1e-15);
}

// Auto shift: the lag u >= 0 minimising mean |input[u + k] - reference[k]| over the overlap, both spectra
// extended by 2048 edge values on each side (8192 points)
int autoShift(const std::vector<double>& inputDb, const std::vector<double>& referenceDb) {
    constexpr int pad = 2048, n = kPoints + 2 * pad;
    auto extend = [&](const std::vector<double>& v) {
        std::vector<double> e(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) e[static_cast<size_t>(i)] = v[static_cast<size_t>(std::clamp(i - pad, 0, kPoints - 1))];
        return e;
    };
    const auto a = extend(inputDb), b = extend(referenceDb);
    int best = 0;
    double bestValue = 0.0;
    for (int u = 0; u < n; ++u) {
        const int len = n - u;
        double acc = 0.0;
        for (int k = 0; k < len; ++k) acc += std::abs(a[static_cast<size_t>(u + k)] - b[static_cast<size_t>(k)]);
        const double mean = acc / len;
        if (u == 0 || mean < bestValue) {
            bestValue = mean;
            best = u;
        }
    }
    return best <= kMaxAutoShiftPoints ? best : 0;
}

// moves v up (shift > 0: v'[i] = v[i - shift]) or down, extending the edge value
void shiftGrid(std::vector<double>& v, int shift) {
    if (shift == 0) return;
    const std::vector<double> src = v;
    const int n = static_cast<int>(v.size());
    for (int i = 0; i < n; ++i) v[static_cast<size_t>(i)] = src[static_cast<size_t>(std::clamp(i - shift, 0, n - 1))];
}
} // namespace

std::vector<double> blendDb(const Analysis& a, int channel, double avgVsMax) {
    const auto c = static_cast<size_t>(channel);
    if (!hasChannel(a, c)) return std::vector<double>(kPoints, -300.0);
    auto v = blend(a, c, std::clamp(avgVsMax / 100.0, 0.0, 1.0));
    toDecibels(v);
    return v;
}

MatchResult match(const Analysis& ref, const Analysis& in, const Settings& s) {
    MatchResult r;
    for (auto& c : r.curve) c.assign(kPoints, 0.0);
    if (!ref.defined || !in.defined) return r;
    const double x = std::clamp(s.avgVsMax / 100.0, 0.0, 1.0);
    const double width = std::min(4096.0 * std::clamp(s.smoothness, 0.0, 20.0) / 100.0, 4096.0);
    std::array<bool, 2> matched{false, false};
    std::array<double, 2> levelOf{0.0, 0.0};
    for (size_t c = 0; c < 2; ++c) {
        const size_t cr = s.individualReference ? c : 0, ci = s.individualInput ? c : 0;
        if (!hasChannel(ref, cr) || !hasChannel(in, ci)) continue;
        auto refDb = blend(ref, cr, x), inDb = blend(in, ci, x);
        for (auto* v : {&refDb, &inDb}) {
            smooth(*v, width, std::clamp(s.analyticalSmoothing, 0.0, 100.0) / 100.0);
            toDecibels(*v);
        }
        // shift: found on channel 0; the other channel reuses it rounded to whole semitones
        int shift;
        if (c == 0) {
            r.autoShiftPoints = s.autoShift ? autoShift(inDb, refDb) : 0;
            shift = static_cast<int>(std::lround(s.shiftSemitones * kPointsPerSemitone)) + r.autoShiftPoints;
            r.shiftPoints = shift;
        } else {
            shift = static_cast<int>(std::lround(std::lround(r.shiftPoints / kPointsPerSemitone) * kPointsPerSemitone));
        }
        shiftGrid(refDb, shift);
        auto& curve = r.curve[c];
        for (size_t i = 0; i < curve.size(); ++i) curve[i] = refDb[i] - inDb[i];
        {   // its level difference, before the frequency range holds anything
            double sum = 0.0;
            for (int i = 128; i < 128 + 3840; ++i) sum += curve[static_cast<size_t>(i)];
            levelOf[c] = sum / 3840.0;
        }
        // frequency range: hold the curve at its value at the limits
        Range range = s.range[c];
        if (c == 1) {
            if (range.minHz <= 0.0) range.minHz = s.range[0].minHz;
            if (range.maxHz <= 0.0) range.maxHz = s.range[0].maxHz;
        }
        if (range.minHz > 0.0) {
            int lo = kPoints - 1;
            for (int i = 0; i < kPoints; ++i)
                if (range.minHz - 1e-10 <= gridHz(i)) { lo = i; break; }
            std::fill(curve.begin(), curve.begin() + lo, curve[static_cast<size_t>(lo)]);
        }
        if (range.maxHz > 0.0) {
            int hi = 0;
            for (int i = kPoints - 1; i >= 0; --i)
                if (gridHz(i) - 1e-10 <= range.maxHz) { hi = i; break; }
            std::fill(curve.begin() + hi, curve.end(), curve[static_cast<size_t>(hi)]);
        }
        matched[c] = true;
    }
    // levels aligned: one offset for both channels, the first channel's mean over the measured points, taken before
    // the frequency range holds the curve (only the
    // shapes differ; the second channel keeps its level relative to the first, e.g. the reference's Side to Mid)
    const size_t lead = matched[0] ? 0 : 1;
    const double offset = matched[lead] ? levelOf[lead] : 0.0;
    const double limit = std::clamp(s.gainLimitDb, 0.0, 36.0), amount = std::clamp(s.amount, 0.0, 200.0) / 100.0;
    for (size_t c = 0; c < 2; ++c) {
        if (!matched[c]) continue;
        for (auto& v : r.curve[c]) v = amount * softLimit(v - offset, limit);
    }
    return r;
}

double loudnessDb(const Analysis& a, const std::array<std::vector<double>, 2>* curvesDb) {
    // power density P(f) on a log-uniform grid: band power ~ P(f) f; K weighting: a high pass near 38 Hz and a
    // +4 dB shelf above about 1.7 kHz (the BS.1770 pre-filter, as magnitudes)
    double sum = 0.0;
    for (size_t c = 0; c < 2; ++c) {
        if (!hasChannel(a, c)) continue;
        const auto& curve = curvesDb ? (*curvesDb)[c] : std::vector<double>();
        for (int i = 0; i < kPoints; ++i) {
            const double f = gridHz(i);
            if (f < 20.0 || f > 20000.0) continue;
            const double amp = a.avg[c][static_cast<size_t>(i)];
            double p = amp * amp * f;
            const double hp = std::pow(f / 38.0, 4.0) / (1.0 + std::pow(f / 38.0, 4.0));
            const double shelf = std::pow(10.0, 0.4 / (1.0 + std::pow(1681.0 / f, 2.0)));
            p *= hp * shelf;
            if (curve.size() == static_cast<size_t>(kPoints)) p *= std::pow(10.0, curve[static_cast<size_t>(i)] / 10.0);
            sum += p;
        }
    }
    return 10.0 * std::log10(std::max(sum, 1e-30));
}

smart::Curve profileSpectrum(const Analysis& a) {
    smart::Curve out{};
    if (!a.defined || a.avg[0].size() != static_cast<size_t>(kPoints)) return out;
    std::vector<double> db(a.avg[0]);
    toDecibels(db);
    const auto& g = smart::grid();
    for (int i = 0; i < smart::kGridSize; ++i) {
        // the smart analyser's band edges: geometric midpoints between grid points
        const double lo = i == 0 ? g[0] / std::sqrt(g[1] / g[0]) : std::sqrt(g[i - 1] * g[i]);
        const double hi = i == smart::kGridSize - 1 ? g[i] * std::sqrt(g[i] / g[i - 1]) : std::sqrt(g[i] * g[i + 1]);
        constexpr int kSteps = 32;   // integral of the density over [lo, hi], in log f: P(f) f dln f
        double sum = 0.0;
        for (int k = 0; k < kSteps; ++k) {
            const double f = lo * std::pow(hi / lo, (k + 0.5) / kSteps);
            sum += std::pow(10.0, curveAt(db, f) / 10.0) * f;
        }
        out[static_cast<size_t>(i)] = 10.0 * std::log10(std::max(sum * std::log(hi / lo) / kSteps, 1e-30));
    }
    return out;
}

Analysis profileReference(const smart::Curve& target, const Analysis& input, bool midSide) {
    Analysis r;
    if (!input.defined) return r;
    // power density of each profile band (dB): band power over its width, P(f) f dln f
    const auto& g = smart::grid();
    smart::Curve density{};
    for (int i = 0; i < smart::kGridSize; ++i) {
        const double lo = i == 0 ? g[0] / std::sqrt(g[1] / g[0]) : std::sqrt(g[i - 1] * g[i]);
        const double hi = i == smart::kGridSize - 1 ? g[i] * std::sqrt(g[i] / g[i - 1]) : std::sqrt(g[i] * g[i + 1]);
        density[static_cast<size_t>(i)] = target[static_cast<size_t>(i)] - 10.0 * std::log10(g[i] * std::log(hi / lo));
    }
    std::vector<double> shape(kPoints);
    for (int i = 0; i < kPoints; ++i) shape[static_cast<size_t>(i)] = smart::curveAt(density, gridHz(i));
    r = input;
    for (size_t c = 0; c < 2; ++c) {
        if (input.avg[c].size() != static_cast<size_t>(kPoints) || (midSide && c == 1)) continue;
        std::vector<double> inDb(input.avg[c]);
        toDecibels(inDb);
        double offset = 0.0;   // levels: same mean (dB) over the points the curve is measured on
        for (int i = 128; i < 3968; ++i) offset += inDb[static_cast<size_t>(i)] - shape[static_cast<size_t>(i)];
        offset /= 3968 - 128;
        for (size_t i = 0; i < static_cast<size_t>(kPoints); ++i) {
            const double avg = std::pow(10.0, (shape[i] + offset) / 20.0);
            const double spread = input.max[c].size() == static_cast<size_t>(kPoints) && input.avg[c][i] > 0.0
                                      ? input.max[c][i] / input.avg[c][i] : 1.0;
            r.avg[c][i] = avg;
            if (r.max[c].size() == static_cast<size_t>(kPoints)) r.max[c][i] = avg * spread;
        }
    }
    return r;
}

} // namespace ondas::match
