// Ondas EQ — linear-phase processing: Mid/Side FIR kernels redesigned on a worker thread, run by JUCE's
// zero-latency partitioned convolution (the kernels carry the fixed latency).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_dsp/juce_dsp.h>

#include <functional>

#include "dsp/LinearPhase.h"
#include "plugin/SlotConvolution.h"

namespace ondas {

class LinearPhaseEngine : private juce::Thread {
public:
    using BandReader = std::function<std::array<BandParams, kNumBands>()>;   // must be thread-safe (atomics)

    using CurveReader = std::function<smart::Curve()>;      // smart curve to include (thread-safe)

    LinearPhaseEngine(BandReader reader, CurveReader curve);
    ~LinearPhaseEngine() override;

    void prepare(double sampleRate, int maxBlock, int slots = 1);
    void release();
    void reset();
    [[nodiscard]] int getLatency() const { return latency.load(); }
    // filter length (kLinearLengthFactors: 1, 4, 16); the worker redesigns, the latency follows with the new kernel
    void setLengthFactor(int f) { lengthFactor = f; }

    // in-place on one slot's L/R (right may be nullptr)
    void process(int slot, float* left, float* right, int numSamples);

private:
    void run() override;
    void designNow();

    BandReader readBands;
    CurveReader readCurve;
    smart::Curve designedCurve{};
    SlotConvolution convolution;
    juce::AudioBuffer<float> ms;
    double sampleRate = 48000.0;
    std::atomic<int> latency{2048}, lengthFactor{1};
    int designedFactor = 1;
    std::array<BandParams, kNumBands> designed{};
    std::atomic<bool> prepared{false};
};

} // namespace ondas
