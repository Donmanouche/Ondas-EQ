// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/SpectrumTap.h"

namespace ondas {

SpectrumTap::SpectrumTap()
    : ring(static_cast<size_t>(fifo.getTotalSize())), frame(kSize), window(kSize), work(2 * kSize), power(kSize / 2 + 1) {
    double sum = 0;
    for (int i = 0; i < kSize; ++i) {
        window[static_cast<size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / kSize));
        sum += window[static_cast<size_t>(i)];
    }
    for (auto& w : window) w = static_cast<float>(w * 2.0 / sum);   // a full-scale sine reads 0 dB
}

void SpectrumTap::push(const float* left, const float* right, int n) noexcept {
    if (!enabled.load(std::memory_order_relaxed)) return;
    const auto scope = fifo.write(n);   // dropped when the editor is late
    const float sign = side.load(std::memory_order_relaxed) ? -1.f : 1.f;
    auto copy = [&](int start, int size, int offset) {
        for (int i = 0; i < size; ++i) {
            const int k = offset + i;
            ring[static_cast<size_t>(start + i)] = right ? 0.5f * (left[k] + sign * right[k]) : (sign > 0 ? left[k] : 0.f);
        }
    };
    if (scope.blockSize1 > 0) copy(scope.startIndex1, scope.blockSize1, 0);
    if (scope.blockSize2 > 0) copy(scope.startIndex2, scope.blockSize2, scope.blockSize1);
}

void SpectrumTap::setEnabled(bool on) {
    if (on && !enabled.load()) {
        fifo.reset();
        frameFill = 0;
        havePower = false;
    }
    enabled = on;
}

bool SpectrumTap::update(double sampleRate) {
    rate = sampleRate > 0 ? sampleRate : 48000.0;
    bool changed = false;
    if (side.load() != analysedSide) {   // another channel: its own average, from scratch
        analysedSide = side.load();
        havePower = false;
        frameFill = 0;
    }
    const double hopSeconds = (kSize / 2) / rate;
    const float a = static_cast<float>(1.0 - std::exp(-hopSeconds / 0.3));
    while (fifo.getNumReady() > 0) {
        const int want = std::min(fifo.getNumReady(), kSize - frameFill);
        const auto scope = fifo.read(want);
        if (scope.blockSize1 > 0) std::copy_n(ring.begin() + scope.startIndex1, scope.blockSize1, frame.begin() + frameFill);
        if (scope.blockSize2 > 0)
            std::copy_n(ring.begin() + scope.startIndex2, scope.blockSize2, frame.begin() + frameFill + scope.blockSize1);
        frameFill += want;
        if (frameFill < kSize) break;
        for (int i = 0; i < kSize; ++i) work[static_cast<size_t>(i)] = frame[static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
        std::fill(work.begin() + kSize, work.end(), 0.f);
        fft.performFrequencyOnlyForwardTransform(work.data(), true);
        for (int k = 0; k <= kSize / 2; ++k) {
            const float p = work[static_cast<size_t>(k)] * work[static_cast<size_t>(k)];
            power[static_cast<size_t>(k)] = havePower ? power[static_cast<size_t>(k)] + a * (p - power[static_cast<size_t>(k)]) : p;
        }
        havePower = true;
        changed = true;
        std::copy(frame.begin() + kSize / 2, frame.end(), frame.begin());   // 50 % overlap
        frameFill = kSize / 2;
    }
    if (changed) {
        smoothedDb.resize(power.size());
        for (size_t k = 0; k < power.size(); ++k) smoothedDb[k] = 10.f * std::log10(std::max(power[k], 1e-14f));
    }
    return changed;
}

} // namespace ondas
