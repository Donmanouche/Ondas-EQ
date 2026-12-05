// Ondas EQ — equalizer core. Filters: ZLEqualizer 2 (AGPL-3.0), prototype-matched TDF sections.
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dsp/Equalizer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <vector>

#include "dsp/filter/iir_filter/tdf/tdf.hpp"
#include "dsp/filter/ideal_filter/ideal.hpp"

namespace ondas {
namespace zf = zldsp::filter;

namespace {
constexpr size_t kMaxSections = 16;

size_t cutOrder(const BandParams& p) { return static_cast<size_t>(std::clamp(p.slopeDbOct / 6, 1, 16)); }
bool isCut(const BandParams& p) { return p.type == BandType::LowCut || p.type == BandType::HighCut; }
// an odd cut order above 1: the second-order sections cover order - 1, a first-order section (the band's second
// stage) the rest; the sections' design only builds even orders
bool oddCut(const BandParams& p) { return isCut(p) && cutOrder(p) >= 3 && cutOrder(p) % 2 == 1; }

zf::FilterParameters design(const BandParams& p) {
    const size_t order = oddCut(p) ? cutOrder(p) - 1 : cutOrder(p);
    // order 3 as Butterworth: its second-order pole pair has Q 1 (= 0.707 x sqrt 2) for the default Q
    const double cutQ = oddCut(p) && order == 2 ? p.q * std::numbers::sqrt2 : p.q;
    switch (p.type) {
    case BandType::Bell: return {zf::kPeak, 2, p.freq, p.gainDb, p.q};
    case BandType::FlatTop: return {zf::kPeak, 8, p.freq, p.gainDb, p.q};   // band shelf: a plateau
    case BandType::LowCut: return {zf::kHighPass, order, p.freq, 0.0, cutQ};
    case BandType::HighCut: return {zf::kLowPass, order, p.freq, 0.0, cutQ};
    case BandType::LowShelf: return {zf::kLowShelf, 2, p.freq, p.gainDb, p.q};
    case BandType::HighShelf: return {zf::kHighShelf, 2, p.freq, p.gainDb, p.q};
    // tilt: -gain below fc, +gain above = high shelf (+gain) here, plus a low shelf (-gain) in the second section
    case BandType::Tilt: return {zf::kHighShelf, 2, p.freq, p.gainDb, p.q};
    }
    return {zf::kPeak, 2, p.freq, 0.0, p.q};
}

// second stage of a band: tilt's low shelf, an odd cut's first-order section, else kFlatGain 0 dB = identity
zf::FilterParameters design2(const BandParams& p) {
    if (p.type == BandType::Tilt) return {zf::kLowShelf, 2, p.freq, -p.gainDb, p.q};
    if (oddCut(p)) return {p.type == BandType::LowCut ? zf::kHighPass : zf::kLowPass, 1, p.freq, 0.0, p.q};
    return {zf::kFlatGain, 2, p.freq, 0.0, p.q};
}
bool hasSecond(const BandParams& p) { return p.type == BandType::Tilt || oddCut(p); }

double clampFreq(double f, double sr) { return std::clamp(f, 10.0, 0.499 * sr); }

bool isDynamic(const BandParams& p) {
    return p.dynOn && p.rangeDb != 0.0 && p.type != BandType::LowCut && p.type != BandType::HighCut;
}

// static gain computer (hard knee): downward when range < 0, upward when range > 0
double dynamicTarget(const BandParams& p, double levelDb) {
    const double over = std::max(0.0, levelDb - p.thresholdDb) * (1.0 - 1.0 / std::max(1.0, p.ratio));
    return p.rangeDb < 0.0 ? std::max(p.rangeDb, -over) : std::min(p.rangeDb, over);
}

constexpr size_t kDynChunk = 32;   // gain update period (samples)
} // namespace

struct Equalizer::Impl {
    double sampleRate = 48000.0;
    int maxBlock = 0;
    std::array<zf::TDF<double, kMaxSections>, kNumBands> filters;
    std::array<zf::TDF<double, 2>, kNumBands> second;   // tilt's low shelf
    // dynamics: band-pass detector at the band frequency / Q, power smoothed over 10 ms, gain smoothed in dB
    std::array<zf::TDF<double, 2>, kNumBands> detector;
    std::array<double, kNumBands> detPower{}, dynGain{};
    std::array<std::atomic<double>, kNumBands> dynGainOut{};
    std::vector<double> det;
    std::array<BandParams, kNumBands> params{};
    std::vector<double> a, b;
    double gainTarget = 1.0, gainCurrent = 1.0;

    void apply(int i, const BandParams& p, bool force) {
        auto d = design(p), d2 = design2(p);
        d.freq = d2.freq = clampFreq(d.freq, sampleRate);
        const zf::FilterParameters dd{zf::kBandPass, 2, d.freq, 0.0, p.q};
        if (force || !isDynamic(p)) {
            detector[i].forceUpdate(dd);
            if (!isDynamic(p)) { dynGain[i] = 0.0; detPower[i] = 0.0; }
        } else {
            detector[i].updateParas(dd);
        }
        if (isDynamic(p)) d.gain = gainWithDynamics(p, dynGain[i]);
        if (force) {
            filters[i].forceUpdate(d);
            filters[i].reset();
            second[i].forceUpdate(d2);
            second[i].reset();
        } else {
            filters[i].updateParas(d);
            second[i].updateParas(d2);
        }
    }

    static double gainWithDynamics(const BandParams& p, double dyn) { return p.gainDb + dyn; }

    void runDynamicBand(int i, std::span<double*> chans, size_t n) {
        const auto& p = params[i];
        const double fsc = sampleRate / static_cast<double>(kDynChunk);
        const double pc = std::exp(-1.0 / (0.010 * sampleRate));
        const double ac = std::exp(-1.0 / (std::max(0.5 * p.attackMs * 1e-3, 0.010) * fsc));
        const double rc = std::exp(-1.0 / (std::max(0.7 * p.releaseMs * 1e-3, 0.005) * fsc));
        for (size_t start = 0; start < n; start += kDynChunk) {
            const size_t m = std::min(kDynChunk, n - start);
            // detector input: channel average of this band's domain
            for (size_t k = 0; k < m; ++k) {
                double v = 0.0;
                for (double* c : chans) v += c[start + k];
                det[k] = v / static_cast<double>(chans.size());
            }
            std::array<double*, 1> dch{det.data()};
            detector[i].process(dch, m);
            double pw = detPower[i];
            for (size_t k = 0; k < m; ++k) pw = pc * pw + (1.0 - pc) * det[k] * det[k];
            detPower[i] = pw;
            // RMS level of a full-scale sine = -3 dBFS, as the reference detector
            const double levelDb = 10.0 * std::log10(std::max(pw, 1e-20));
            const double target = dynamicTarget(p, levelDb);
            const double c = std::fabs(target) > std::fabs(dynGain[i]) ? ac : rc;
            dynGain[i] = c * dynGain[i] + (1.0 - c) * target;
            filters[i].setGain(gainWithDynamics(p, dynGain[i]));
            if (hasSecond(p)) second[i].setGain(-gainWithDynamics(p, dynGain[i]));
            std::array<double*, 2> sub{};
            for (size_t ch = 0; ch < chans.size(); ++ch) sub[ch] = chans[ch] + start;
            filters[i].process(std::span<double*>(sub.data(), chans.size()), m);
            if (hasSecond(p)) second[i].process(std::span<double*>(sub.data(), chans.size()), m);
        }
        dynGainOut[i].store(dynGain[i], std::memory_order_relaxed);
    }

    void runBands(ChannelMode mode, std::span<double*> chans, size_t n) {
        for (int i = 0; i < kNumBands; ++i) {
            if (!params[i].on || params[i].mode != mode) continue;
            if (isDynamic(params[i])) {
                runDynamicBand(i, chans, n);
                continue;
            }
            filters[i].process(chans, n);
            if (hasSecond(params[i])) second[i].process(chans, n);
        }
    }
};

Equalizer::Equalizer() : impl(std::make_unique<Impl>()) {}
Equalizer::~Equalizer() = default;

void Equalizer::prepare(double sampleRate, int maxBlockSize) {
    impl->sampleRate = sampleRate;
    impl->maxBlock = maxBlockSize;
    impl->a.assign(static_cast<size_t>(maxBlockSize), 0.0);
    impl->b.assign(static_cast<size_t>(maxBlockSize), 0.0);
    impl->det.assign(kDynChunk, 0.0);
    for (int i = 0; i < kNumBands; ++i) {
        impl->filters[i].prepare(sampleRate, 2, static_cast<size_t>(maxBlockSize));
        impl->second[i].prepare(sampleRate, 2, static_cast<size_t>(maxBlockSize));
        impl->detector[i].prepare(sampleRate, 1, kDynChunk);
        impl->dynGain[i] = 0.0;
        impl->detPower[i] = 0.0;
        impl->apply(i, impl->params[i], true);
    }
    impl->gainCurrent = impl->gainTarget;
}

void Equalizer::reset() {
    for (auto& f : impl->filters) f.reset();
    for (auto& f : impl->second) f.reset();
    for (auto& f : impl->detector) f.reset();
    impl->detPower.fill(0.0);
    impl->dynGain.fill(0.0);
}

void Equalizer::setBand(int index, const BandParams& p) {
    auto& cur = impl->params[index];
    if (cur == p) return;
    // a band that starts, changes type or channel domain begins from a clean state; other changes are smoothed
    const bool force = (p.on && !cur.on) || p.type != cur.type || p.mode != cur.mode || p.slopeDbOct != cur.slopeDbOct;
    cur = p;
    impl->apply(index, p, force);
}

const BandParams& Equalizer::getBand(int index) const { return impl->params[index]; }

double Equalizer::getDynamicGainDb(int index) const { return impl->dynGainOut[index].load(std::memory_order_relaxed); }

void Equalizer::setOutputGainDb(double db) { impl->gainTarget = std::pow(10.0, db / 20.0); }

void Equalizer::process(float* left, float* right, int numSamples) {
    auto& m = *impl;
    for (int start = 0; start < numSamples; start += m.maxBlock) {
        const auto n = static_cast<size_t>(std::min(m.maxBlock, numSamples - start));
        float* l = left + start;
        float* r = right ? right + start : nullptr;
        double* a = m.a.data();
        double* b = m.b.data();
        for (size_t k = 0; k < n; ++k) a[k] = l[k];
        if (r) for (size_t k = 0; k < n; ++k) b[k] = r[k];

        std::array<double*, 2> lr{a, b};
        m.runBands(ChannelMode::Stereo, std::span<double*>(lr.data(), r ? 2 : 1), n);

        if (r) {
            bool ms = false;
            for (const auto& p : m.params) ms |= p.on && p.mode != ChannelMode::Stereo;
            if (ms) {
                for (size_t k = 0; k < n; ++k) {
                    const double mid = 0.5 * (a[k] + b[k]), side = 0.5 * (a[k] - b[k]);
                    a[k] = mid;
                    b[k] = side;
                }
                std::array<double*, 1> mid{a}, side{b};
                m.runBands(ChannelMode::Mid, mid, n);
                m.runBands(ChannelMode::Side, side, n);
                for (size_t k = 0; k < n; ++k) {
                    const double mid_ = a[k], side_ = b[k];
                    a[k] = mid_ + side_;
                    b[k] = mid_ - side_;
                }
            }
        } else {   // mono: the signal is all Mid
            std::array<double*, 1> mid{a};
            m.runBands(ChannelMode::Mid, mid, n);
        }

        // output gain, ramped over the block
        const double g0 = m.gainCurrent, g1 = m.gainTarget, step = (g1 - g0) / static_cast<double>(n);
        for (size_t k = 0; k < n; ++k) {
            const double g = g0 + step * static_cast<double>(k + 1);
            l[k] = static_cast<float>(a[k] * g);
            if (r) r[k] = static_cast<float>(b[k] * g);
        }
        m.gainCurrent = g1;
    }
}

void Equalizer::bandMagnitudeDb(const BandParams& p, double sampleRate, std::span<const double> freqs,
                                std::span<double> outDb) {
    zf::Ideal<double, kMaxSections> ideal;
    ideal.prepare(sampleRate);
    auto d = design(p);
    d.freq = clampFreq(d.freq, sampleRate);
    ideal.forceUpdate(d);
    std::vector<double> ws(freqs.size()), g(freqs.size());
    for (size_t i = 0; i < freqs.size(); ++i) ws[i] = 2.0 * std::numbers::pi * freqs[i] / sampleRate;
    ideal.updateMagnitudeSquare(ws, g);
    if (hasSecond(p)) {
        zf::Ideal<double, 2> ideal2;
        ideal2.prepare(sampleRate);
        auto d2 = design2(p);
        d2.freq = d.freq;
        ideal2.forceUpdate(d2);
        std::vector<double> g2(freqs.size());
        ideal2.updateMagnitudeSquare(ws, g2);
        for (size_t i = 0; i < g.size(); ++i) g[i] *= g2[i];
    }
    for (size_t i = 0; i < freqs.size(); ++i) outDb[i] = 10.0 * std::log10(std::max(g[i], 1e-30));
}

} // namespace ondas
