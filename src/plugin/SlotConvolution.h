// Ondas EQ — one partitioned convolution per channel slot, all loading the same impulse response, with a single
// background loader for the set.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_dsp/juce_dsp.h>

#include <memory>
#include <vector>

namespace ondas {

class SlotConvolution {
public:
    // message thread (or a stopped audio thread): one convolution per slot
    void prepare(double sampleRate, int maxBlock, int slots) {
        convs.clear();
        for (int k = 0; k < slots; ++k) {
            convs.push_back(std::make_unique<juce::dsp::Convolution>(juce::dsp::Convolution::Latency{0}, queue));
            convs.back()->prepare({sampleRate, static_cast<juce::uint32>(maxBlock), 2});
        }
        rate = sampleRate;
    }
    void reset() {
        for (auto& c : convs) c->reset();
    }
    // any thread but the audio thread; every slot gets the same response
    void load(const juce::AudioBuffer<float>& ir, bool stereo) {
        for (auto& c : convs) {
            juce::AudioBuffer<float> copy(ir);
            c->loadImpulseResponse(std::move(copy), rate, stereo ? juce::dsp::Convolution::Stereo::yes : juce::dsp::Convolution::Stereo::no,
                                   juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
        }
    }
    [[nodiscard]] int slots() const { return static_cast<int>(convs.size()); }
    void process(int slot, float* left, float* right, int n) {
        if (slot < 0 || slot >= slots()) return;
        float* chans[2] = {left, right ? right : left};
        juce::dsp::AudioBlock<float> block(chans, right ? 2 : 1, static_cast<size_t>(n));
        convs[static_cast<size_t>(slot)]->process(juce::dsp::ProcessContextReplacing<float>(block));
    }

private:
    juce::dsp::ConvolutionMessageQueue queue;
    std::vector<std::unique_ptr<juce::dsp::Convolution>> convs;
    double rate = 48000.0;
};

} // namespace ondas
