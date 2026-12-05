// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dsp/Smart.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include "dsp/LinearPhase.h"   // fft()

namespace ondas::smart {
namespace {
constexpr double kScaleC = 2270.0, kLowHz = 26.0, kHighHz = 18600.0;
double toZ(double f) { return f / (kScaleC + f); }
double fromZ(double z) { return kScaleC * z / (1.0 - z); }

Curve makeGrid() {
    Curve g{};
    const double z0 = toZ(kLowHz), z1 = toZ(kHighHz);
    for (int i = 0; i < kGridSize; ++i) g[i] = fromZ(z0 + (z1 - z0) * i / (kGridSize - 1));
    return g;
}

Curve smooth(const Curve& v, int width) {
    Curve out{};
    const int h = width / 2;
    for (int i = 0; i < kGridSize; ++i) {
        double s = 0;
        for (int k = -h; k <= h; ++k) s += v[std::clamp(i + k, 0, kGridSize - 1)];
        out[i] = s / (2 * h + 1);
    }
    return out;
}

void removeMean(Curve& c) {
    double m = 0;
    for (double v : c) m += v;
    m /= kGridSize;
    for (double& v : c) v -= m;
}
} // namespace

const Curve& grid() {
    static const Curve g = makeGrid();
    return g;
}
double gridHz(int i) { return grid()[static_cast<size_t>(i)]; }

Profile pinkProfile() {
    Profile p;
    p.id = "ondas.pink";
    p.name = "Neutral | Pink";
    const auto& g = grid();
    // band power of pink noise ∝ log(f_hi / f_lo) of each band
    for (int i = 0; i < kGridSize; ++i) {
        const double lo = i == 0 ? g[0] * g[0] / g[1] : g[i - 1], hi = i == kGridSize - 1 ? g[i] * g[i] / g[i - 1] : g[i + 1];
        p.target[i] = 10.0 * std::log10(0.5 * std::log(hi / lo));
        p.maxBoost[i] = 12.0;
        p.maxCut[i] = -12.0;
        p.spreadUp[i] = p.spreadDown[i] = 1.5;
    }
    removeMean(p.target);
    return p;
}

Analyzer::Analyzer(double sampleRate) : rate(sampleRate) { setSampleRate(sampleRate); }

void Analyzer::setSampleRate(double sampleRate) {
    rate = sampleRate;
    window.resize(kFft);
    for (int i = 0; i < kFft; ++i) window[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / kFft);
    buffer.assign(kFft, 0.0);
    // band edges: geometric midpoints between grid points
    const auto& g = grid();
    binBand.assign(kFft / 2 + 1, -1);
    for (int k = 0; k <= kFft / 2; ++k) {
        const double f = k * rate / kFft;
        for (int i = 0; i < kGridSize; ++i) {
            const double lo = i == 0 ? g[0] / std::sqrt(g[1] / g[0]) : std::sqrt(g[i - 1] * g[i]);
            const double hi = i == kGridSize - 1 ? g[i] * std::sqrt(g[i] / g[i - 1]) : std::sqrt(g[i] * g[i + 1]);
            if (f >= lo && f < hi) { binBand[static_cast<size_t>(k)] = i; break; }
        }
    }
    reset();
}

void Analyzer::reset() {
    fill = 0;
    frames = 0;
    power.fill(0.0);
    recent.clear();
    std::fill(buffer.begin(), buffer.end(), 0.0);
}

void Analyzer::push(const float* mono, int n) {
    for (int i = 0; i < n; ++i) {
        buffer[static_cast<size_t>(fill++)] = mono[i];
        if (fill == kFft) {
            frame();
            std::copy(buffer.begin() + kHop, buffer.end(), buffer.begin());
            fill = kFft - kHop;
        }
    }
}

void Analyzer::frame() {
    std::vector<double> re(kFft), im(kFft, 0.0);
    for (int i = 0; i < kFft; ++i) re[i] = buffer[static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
    fft(re, im, false);
    Curve p{};
    for (int k = 0; k <= kFft / 2; ++k) {
        const int b = binBand[static_cast<size_t>(k)];
        if (b >= 0) p[b] += re[k] * re[k] + im[k] * im[k];
    }
    for (int i = 0; i < kGridSize; ++i) power[i] += p[i];
    ++frames;
    if (recent.size() >= 256) recent.erase(recent.begin());
    recent.push_back(p);
}

void Analyzer::drainFrames(std::vector<Curve>& out) {
    out.insert(out.end(), recent.begin(), recent.end());
    recent.clear();
}

Curve Analyzer::spectrumDb() const {
    Curve out{};
    for (int i = 0; i < kGridSize; ++i)
        out[i] = 10.0 * std::log10(std::max(power[i] / std::max<long>(frames, 1), 1e-20));
    // bands narrower than one FFT bin (none at 44.1 kHz and above) take their neighbour's level
    for (int i = 1; i < kGridSize; ++i) if (power[i] == 0.0 && frames > 0) out[i] = out[i - 1];
    return out;
}

Curve correction(const Profile& p, const Curve& spectrumDb) {
    Curve d{};
    for (int i = 0; i < kGridSize; ++i) d[i] = p.target[i] - spectrumDb[i];
    d = smooth(d, 9);
    removeMean(d);
    for (int i = 0; i < kGridSize; ++i) d[i] = std::clamp(p.scale * d[i], p.maxCut[i], p.maxBoost[i]);
    removeMean(d);
    return d;
}

Profile profileFromSpectra(const std::string& id, const std::string& name, const std::vector<Curve>& spectra) {
    Profile p = pinkProfile();
    p.id = id;
    p.name = name;
    p.target.fill(0.0);
    for (const auto& s : spectra) {
        Curve c = s;
        removeMean(c);   // tracks of any loudness weigh the same
        for (int i = 0; i < kGridSize; ++i) p.target[i] += c[i] / static_cast<double>(spectra.size());
    }
    return p;
}

double weightWindow(const Weight& w, double freq) {
    const double d = std::log2(freq / w.freq);
    const double slope = d < 0 ? w.slopeLow : w.slopeHigh;
    const double s = 0.10 + 0.18 * std::exp(-slope / 1.6);
    const double h = 1.30 + 0.049 * w.width;
    return 1.0 / (1.0 + std::exp(-(h - std::fabs(d)) / s));
}

Curve applyWeights(const Curve& correctionDb, const Weight* weights, int count) {
    Curve out{};
    bool any = false;
    for (int k = 0; k < count; ++k) any |= weights[k].on && weights[k].mode != WeightMode::Group;
    if (!any) {
        for (int i = 0; i < kGridSize; ++i) out[i] = kDefaultFactor * correctionDb[i];
        return out;
    }
    std::array<double, kGridSize> factor{};
    for (int k = 0; k < count; ++k) {
        const auto& w = weights[k];
        if (!w.on || w.mode == WeightMode::Group) continue;
        // smoothing widens the frequency averaging of the correction (≈ 33 grid points at 100)
        const int width = 1 + 2 * static_cast<int>(std::round(16.0 * (w.smoothing / 100.0) * (w.smoothing / 100.0)));
        const Curve sm = smooth(correctionDb, width);
        for (int i = 0; i < kGridSize; ++i) {
            const double f = w.strength / 100.0 * weightWindow(w, gridHz(i));
            if (std::fabs(f) > std::fabs(factor[i])) {   // the strongest zone wins
                factor[i] = f;
                out[i] = f * sm[i];
            }
        }
    }
    return out;
}

Curve applyGroupWeights(const Curve& groupDb, const Weight* weights, int count) {
    bool any = false;
    for (int k = 0; k < count; ++k) any |= weights[k].on && weights[k].mode != WeightMode::Track;
    if (!any) return groupDb;
    Curve out{};
    for (int i = 0; i < kGridSize; ++i) {
        double best = 0;
        for (int k = 0; k < count; ++k) {
            const auto& w = weights[k];
            if (!w.on || w.mode == WeightMode::Track) continue;
            const double f = w.strength / 100.0 * weightWindow(w, gridHz(i));
            if (std::fabs(f) > std::fabs(best)) best = f;
        }
        out[i] = best * groupDb[i];
    }
    return out;
}

double weightFactor(const Weight* weights, int count, double freq, double fallback) {
    int winner = -1;
    return weightFactor(weights, count, freq, fallback, winner);
}

double weightFactor(const Weight* weights, int count, double freq, double fallback, int& winner) {
    bool any = false;
    double best = 0.0;
    winner = -1;
    for (int k = 0; k < count; ++k) {
        const auto& w = weights[k];
        if (!w.on || w.mode == WeightMode::Group) continue;
        any = true;
        const double f = w.strength / 100.0 * weightWindow(w, freq);
        if (winner < 0 || std::fabs(f) > std::fabs(best)) {
            best = f;
            winner = k;
        }
    }
    return any ? best : fallback;
}

Curve adaptiveResponseDb(const Profile& p, const Curve& x) {
    Curve out{};
    double sum = 0.0;
    for (double v : x) sum += v;
    if (!(sum > 0.0)) return out;   // nothing heard: no change
    // the target as a share of the total power (the reference's profiles are stored that way already)
    double tp = 0.0;
    for (double v : p.target) tp += std::pow(10.0, v / 10.0);
    const double toUnit = 10.0 * std::log10(tp);
    std::array<double, kGridSize> r{};
    for (int i = 0; i < kGridSize; ++i) {
        const double d = 10.0 * std::log10(x[i] / sum + 1.17549435e-38) - (p.target[i] - toUnit);
        const double a = d < 0.0 ? p.spreadDown[i] : p.spreadUp[i];
        const double s = d < 0.0 ? p.maxCut[i] : p.maxBoost[i];
        const double y = s != 0.0 ? s * std::tanh(d / s) : 0.0;
        r[i] = std::pow(10.0, 0.25 * y * (1.0 / std::max(a, 1e-6) - 1.0));
    }
    std::array<double, kGridSize> sm{};
    double logSum = 0.0;
    for (int i = 0; i < kGridSize; ++i) {
        const int lo = std::max(0, i - 1), hi = std::min(kGridSize - 1, i + 1);
        double a = 0.0;
        for (int k = lo; k <= hi; ++k) a += r[k];
        sm[i] = a / (hi - lo + 1);
        logSum += std::log(sm[i]);
    }
    const double gm = std::exp(logSum / kGridSize);
    for (int i = 0; i < kGridSize; ++i) out[i] = 10.0 * std::log10(sm[i] / gm);   // amplitude: sqrt of the power ratio
    return out;
}

double adaptiveBlend(double adaptive) {
    return 0.4342944819032518 * std::pow(std::clamp(adaptive, 0.0, 100.0) / 100.0, 1.3);
}

double curveAt(const Curve& c, double f) {
    const auto& g = grid();
    if (f <= g[0]) return c[0];
    if (f >= g[kGridSize - 1]) return c[kGridSize - 1];
    const auto it = std::upper_bound(g.begin(), g.end(), f);
    const auto i = static_cast<size_t>(it - g.begin());
    const double t = std::log(f / g[i - 1]) / std::log(g[i] / g[i - 1]);
    return c[i - 1] + t * (c[i] - c[i - 1]);
}

std::vector<float> minimumPhaseKernel(const Curve& curveDb, double sampleRate, int n) {
    return minimumPhaseKernel([&](double f) { return curveAt(curveDb, f); }, sampleRate, n);
}

std::vector<float> minimumPhaseKernel(const std::function<double(double)>& dbAt, double sampleRate, int n) {
    const auto un = static_cast<size_t>(n);
    // log magnitude on the full FFT circle
    std::vector<double> re(un), im(un, 0.0);
    for (size_t k = 0; k <= un / 2; ++k) {
        const double f = static_cast<double>(k) * sampleRate / n;
        const double lm = dbAt(std::max(f, 1.0)) * std::log(10.0) / 20.0;
        re[k] = lm;
        if (k != 0 && k != un / 2) re[un - k] = lm;
    }
    // real cepstrum, folded to make it causal (minimum phase)
    fft(re, im, true);
    for (size_t k = 1; k < un / 2; ++k) { re[k] *= 2.0; im[k] *= 2.0; }
    for (size_t k = un / 2 + 1; k < un; ++k) { re[k] = 0.0; im[k] = 0.0; }
    fft(re, im, false);
    // complex exponential, back to time
    for (size_t k = 0; k < un; ++k) {
        const double m = std::exp(re[k]);
        re[k] = m * std::cos(im[k]);
        im[k] = m * std::sin(im[k]);
    }
    fft(re, im, true);
    std::vector<float> h(un);
    for (size_t i = 0; i < un; ++i) {
        // half-Hann fade over the last quarter keeps the truncation clean
        const double tail = i < 3 * un / 4 ? 1.0 : 0.5 + 0.5 * std::cos(std::numbers::pi * (i - 3.0 * un / 4) / (un / 4.0));
        h[i] = static_cast<float>(re[i] * tail);
    }
    return h;
}

} // namespace ondas::smart
