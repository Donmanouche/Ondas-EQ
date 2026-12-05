// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dsp/LinearPhase.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ondas {

int linearPhaseLatency(double sampleRate, int lengthFactor) {
    // power of two closest to 2048 * sr / 48k (1024 at 22-33 kHz, 2048 at 44.1/48, 4096 at 88.2/96 ...)
    const double target = 2048.0 * sampleRate / 48000.0;
    int n = 256;
    while (n * 1.5 < target) n *= 2;
    return n * std::max(1, lengthFactor);
}

std::vector<double> kernelResponseDb(const std::vector<float>& h, double sampleRate, const std::vector<double>& freqs) {
    size_t n = 1;
    while (n < 4 * h.size() && n < (size_t{1} << 20)) n <<= 1;   // zero-padded: bins fine enough for the low end
    std::vector<double> re(n, 0.0), im(n, 0.0);
    for (size_t i = 0; i < h.size() && i < n; ++i) re[i] = h[i];
    fft(re, im, false);
    std::vector<double> out(freqs.size());
    for (size_t i = 0; i < freqs.size(); ++i) {
        const double x = std::clamp(freqs[i] * static_cast<double>(n) / sampleRate, 0.0, static_cast<double>(n / 2 - 1));
        const auto k = static_cast<size_t>(x);
        auto magDb = [&](size_t j) { return 10.0 * std::log10(std::max(re[j] * re[j] + im[j] * im[j], 1e-30)); };
        out[i] = magDb(k) + (x - static_cast<double>(k)) * (magDb(k + 1) - magDb(k));
    }
    return out;
}

void fft(std::vector<double>& re, std::vector<double>& im, bool inverse) {
    const size_t n = re.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * std::numbers::pi / static_cast<double>(len) * (inverse ? 1.0 : -1.0);
        const double wr = std::cos(ang), wi = std::sin(ang);
        for (size_t i = 0; i < n; i += len) {
            double cr = 1.0, ci = 0.0;
            for (size_t k = 0; k < len / 2; ++k) {
                const size_t a = i + k, b = a + len / 2;
                const double xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr; im[b] = im[a] - xi;
                re[a] += xr; im[a] += xi;
                const double t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
    if (inverse)
        for (size_t i = 0; i < n; ++i) { re[i] /= static_cast<double>(n); im[i] /= static_cast<double>(n); }
}

std::vector<float> kernelFromMagnitude(const std::vector<double>& mag, size_t n) {
    std::vector<double> re(n, 0.0), im(n, 0.0);
    for (size_t k = 0; k <= n / 2; ++k) {
        // linear phase: delay of n/2 samples = (-1)^k
        const double v = mag[k] * ((k & 1) ? -1.0 : 1.0);
        re[k] = v;
        if (k != 0 && k != n / 2) re[n - k] = v;
    }
    fft(re, im, true);
    std::vector<float> h(n);
    for (size_t i = 0; i < n; ++i) {
        const double x = static_cast<double>(i) / static_cast<double>(n);
        const double w = 0.42 - 0.5 * std::cos(2.0 * std::numbers::pi * x) + 0.08 * std::cos(4.0 * std::numbers::pi * x);
        h[i] = static_cast<float>(re[i] * w);
    }
    return h;
}

LinearPhaseKernels designLinearPhase(const std::array<BandParams, kNumBands>& bands, double sampleRate,
                                     const smart::Curve* extraDb, int lengthFactor) {
    const auto n = static_cast<size_t>(2 * linearPhaseLatency(sampleRate, lengthFactor));
    std::vector<double> freqs(n / 2 + 1), midDb(n / 2 + 1, 0.0), sideDb(n / 2 + 1, 0.0), tmp(n / 2 + 1);
    for (size_t k = 0; k <= n / 2; ++k)
        freqs[k] = std::max(1.0, static_cast<double>(k) * sampleRate / static_cast<double>(n));
    for (const auto& b : bands) {
        if (!b.on) continue;
        Equalizer::bandMagnitudeDb(b, sampleRate, freqs, tmp);
        for (size_t k = 0; k <= n / 2; ++k) {
            if (b.mode != ChannelMode::Side) midDb[k] += tmp[k];
            if (b.mode != ChannelMode::Mid) sideDb[k] += tmp[k];
        }
    }
    if (extraDb)
        for (size_t k = 0; k <= n / 2; ++k) {
            const double e = smart::curveAt(*extraDb, freqs[k]);
            midDb[k] += e;
            sideDb[k] += e;
        }
    auto toLin = [](std::vector<double> db) {
        for (auto& v : db) v = std::pow(10.0, std::max(v, -200.0) / 20.0);
        return db;
    };
    return {kernelFromMagnitude(toLin(midDb), n), kernelFromMagnitude(toLin(sideDb), n)};
}

} // namespace ondas
