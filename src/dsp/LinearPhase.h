// Ondas EQ — linear-phase kernel design (JUCE-free).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <vector>

#include "dsp/Equalizer.h"
#include "dsp/Smart.h"

namespace ondas {

// Latency of the linear-phase mode: 2048 samples at 48 kHz, scaled with the rate, times the length factor (1, 4 or
// 16: the Normal, High and Very high lengths; longer filters are accurate lower down).
int linearPhaseLatency(double sampleRate, int lengthFactor = 1);
inline constexpr int kLinearLengthFactors[3] = {1, 4, 16};

// Two linear-phase FIR kernels (length 2 * latency, centred on `latency`) for the Mid and Side signals.
// Stereo bands act on both, Mid / Side bands on their own signal (the chain is linear, so the order does not matter).
struct LinearPhaseKernels {
    std::vector<float> mid, side;
};

// `extraDb` (optional): a grid curve added to both signals (the smart filter).
LinearPhaseKernels designLinearPhase(const std::array<BandParams, kNumBands>& bands, double sampleRate,
                                     const smart::Curve* extraDb = nullptr, int lengthFactor = 1);

// Magnitude (dB) of a filter kernel at the given frequencies: zero-padded FFT, interpolated between bins. What a
// designed filter really does, for drawing it.
std::vector<double> kernelResponseDb(const std::vector<float>& h, double sampleRate, const std::vector<double>& freqs);

// Zero-phase magnitude (linear, on the n/2+1 bins of an n-point FFT) → real kernel of length n centred at n/2
// (latency n/2), Blackman window.
std::vector<float> kernelFromMagnitude(const std::vector<double>& mag, size_t n);

// In-place radix-2 complex FFT (n = power of two); inverse when `inverse` (scaled by 1/n).
void fft(std::vector<double>& re, std::vector<double>& im, bool inverse);

} // namespace ondas
