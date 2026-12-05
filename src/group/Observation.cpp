// SPDX-License-Identifier: AGPL-3.0-or-later
#include "group/Observation.h"

#include <algorithm>
#include <cmath>

namespace ondas::group {
using smart::kGridSize;

void ObservationBuilder::push(const smart::Curve& p, double timeMs) {
    ringTimes[static_cast<size_t>(head)] = timeMs;
    float* row = ring.data() + static_cast<size_t>(head) * kGridSize;
    for (int i = 0; i < kGridSize; ++i) row[i] = static_cast<float>(std::pow(std::max(p[i], 0.0), kCompression));
    head = (head + 1) % kObservationFrames;
    count = std::min(count + 1, kObservationFrames);
}

void ObservationBuilder::reset() {
    head = count = 0;
}

Observation ObservationBuilder::snapshot() const {
    Observation o;
    o.frames = count;
    o.values.resize(static_cast<size_t>(count * kGridSize));
    o.times.resize(static_cast<size_t>(count));
    const int first = (head - count + kObservationFrames) % kObservationFrames;
    for (int f = 0; f < count; ++f) {
        o.times[static_cast<size_t>(f)] = ringTimes[static_cast<size_t>((first + f) % kObservationFrames)];
        const float* row = ring.data() + static_cast<size_t>((first + f) % kObservationFrames) * kGridSize;
        std::copy_n(row, kGridSize, o.values.begin() + static_cast<long>(f) * kGridSize);
    }
    return o;
}

Observation observationFromSpectrum(const smart::Curve& spectrumDb) {
    Observation o;
    o.frames = 1;
    o.values.resize(kGridSize);
    for (int i = 0; i < kGridSize; ++i)
        o.values[static_cast<size_t>(i)] = static_cast<float>(std::pow(std::pow(10.0, spectrumDb[i] / 10.0), kCompression));
    return o;
}

void applyGainDb(Observation& o, const smart::Curve& gainDb) {
    std::array<float, kGridSize> k{};
    for (int i = 0; i < kGridSize; ++i) k[static_cast<size_t>(i)] = static_cast<float>(std::pow(10.0, kCompression * gainDb[static_cast<size_t>(i)] / 10.0));
    for (int f = 0; f < o.frames; ++f)
        for (int i = 0; i < kGridSize; ++i) o.values[static_cast<size_t>(f * kGridSize + i)] *= k[static_cast<size_t>(i)];
}

smart::Curve meanSpectrumDb(const Observation& o) {
    smart::Curve out{};
    if (o.empty()) {
        out.fill(-200.0);
        return out;
    }
    for (int f = 0; f < o.frames; ++f)
        for (int i = 0; i < kGridSize; ++i)
            out[i] += std::pow(static_cast<double>(o.values[static_cast<size_t>(f * kGridSize + i)]), 1.0 / kCompression);
    for (int i = 0; i < kGridSize; ++i) out[i] = 10.0 * std::log10(std::max(out[i] / o.frames, 1e-20));
    return out;
}

} // namespace ondas::group
