// Ondas EQ — spectrum analyser tap: the audio thread pushes the Mid (or Side) signal into a lock-free FIFO (only while an
// editor shows it); the message thread computes a smoothed spectrum (FFT 8192, Hann, 50 % overlap,
// exponential average in power with a ~300 ms time constant).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_dsp/juce_dsp.h>

#include <atomic>
#include <vector>

namespace ondas {

class SpectrumTap {
public:
    static constexpr int kOrder = 13, kSize = 1 << kOrder;

    SpectrumTap();

    // audio thread
    void push(const float* left, const float* right, int n) noexcept;

    // message thread
    void setEnabled(bool on);
    // analyse the Side (L - R) / 2 instead of the Mid (L + R) / 2; the average starts again
    void setSide(bool on) { side.store(on); }
    [[nodiscard]] bool isSide() const { return side.load(); }
    [[nodiscard]] bool isEnabled() const { return enabled.load(); }
    // reads what the audio thread pushed; true when the spectrum changed
    bool update(double sampleRate);
    // power per FFT bin (kSize / 2 + 1), dB re full-scale sine; empty until the first frame
    [[nodiscard]] const std::vector<float>& spectrumDb() const { return smoothedDb; }
    [[nodiscard]] double binHz() const { return rate / kSize; }

private:
    std::atomic<bool> enabled{false}, side{false};
    bool analysedSide = false;   // message thread: the channel of the current average
    juce::AbstractFifo fifo{1 << 15};
    std::vector<float> ring;
    std::vector<float> frame, window;
    int frameFill = 0;
    juce::dsp::FFT fft{kOrder};
    std::vector<float> work, power;
    std::vector<float> smoothedDb;
    double rate = 48000.0;
    bool havePower = false;
};

} // namespace ondas
