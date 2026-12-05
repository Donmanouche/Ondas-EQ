// Ondas EQ — equalizer core (JUCE-free, real-time safe after prepare()).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <memory>
#include <span>

namespace ondas {

enum class BandType : int { Bell, FlatTop, LowCut, HighCut, LowShelf, HighShelf, Tilt };
inline constexpr int kNumBandTypes = 7;

enum class ChannelMode : int { Stereo, Mid, Side };

inline constexpr int kNumBands = 24;

struct BandParams {
    bool on = false;
    BandType type = BandType::Bell;
    double freq = 1000.0;   // Hz
    double gainDb = 0.0;    // dB (ignored by the cuts)
    double q = 0.7;
    ChannelMode mode = ChannelMode::Stereo;
    int slopeDbOct = 12;    // cuts only: 6..96 dB/oct
    // dynamic section: the band gain moves by up to rangeDb (sign = direction) as the band level passes threshold
    bool dynOn = false;
    double thresholdDb = -24.0, ratio = 2.0, attackMs = 15.0, releaseMs = 250.0, rangeDb = 0.0;
    bool operator==(const BandParams&) const = default;
};

class Equalizer {
public:
    Equalizer();
    ~Equalizer();

    void prepare(double sampleRate, int maxBlockSize);
    void reset();

    // Call from the audio thread before process(); changes are smoothed by the filters.
    void setBand(int index, const BandParams& params);
    [[nodiscard]] const BandParams& getBand(int index) const;
    void setOutputGainDb(double db);
    // current dynamic gain offset of a band (dB), for display; written by the audio thread
    [[nodiscard]] double getDynamicGainDb(int index) const;

    // In-place stereo processing; right may be nullptr for mono (Mid/Side bands then act as Stereo / nothing).
    void process(float* left, float* right, int numSamples);

    // Magnitude (dB) of one band at the given frequencies, from the analog prototype (display, tests).
    static void bandMagnitudeDb(const BandParams& params, double sampleRate, std::span<const double> freqs,
                                std::span<double> outDb);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace ondas
