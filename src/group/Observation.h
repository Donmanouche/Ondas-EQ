// Ondas EQ — what a group member tells its leader about its track: the band power of its last analysed frames
// (up to 256 frames x 128 grid bands), compressed as power^0.6. JUCE-free.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <vector>

#include "dsp/Smart.h"

namespace ondas::group {

inline constexpr int kObservationFrames = 256;
inline constexpr double kCompression = 0.6;   // values are band power^0.6

struct Observation {
    int frames = 0;              // valid frames, 0..kObservationFrames
    std::vector<float> values;   // frames x kGridSize, oldest frame first
    // when each frame was played: ms since the epoch (wall clock, shared by all processes) at the middle of its
    // analysis window; 0 when unknown. The leader pairs the frames of two tracks by these times.
    std::vector<double> times;
    [[nodiscard]] bool empty() const { return frames == 0; }
    bool operator==(const Observation&) const = default;
};

// Keeps the last kObservationFrames frames.
class ObservationBuilder {
public:
    void push(const smart::Curve& bandPower, double timeMs = 0.0);
    void reset();
    [[nodiscard]] int frames() const { return count; }
    [[nodiscard]] Observation snapshot() const;

private:
    std::vector<float> ring = std::vector<float>(static_cast<size_t>(kObservationFrames * smart::kGridSize));
    std::vector<double> ringTimes = std::vector<double>(static_cast<size_t>(kObservationFrames), 0.0);
    int head = 0, count = 0;
};

// One-frame observation of a long-term spectrum (for a track restored from a saved session).
Observation observationFromSpectrum(const smart::Curve& spectrumDb);

// The observation as heard through a filter of response `gainDb` (dB on the grid; every frame).
void applyGainDb(Observation& o, const smart::Curve& gainDb);

// Mean band power of the observation, in dB (the inverse of the compression, then averaged).
smart::Curve meanSpectrumDb(const Observation& o);

} // namespace ondas::group
