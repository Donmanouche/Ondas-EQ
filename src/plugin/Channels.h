// Ondas EQ — channel slots for multichannel buses (up to 7.1): each left/right partner pair (front, surround,
// rear, ...) is processed as a stereo pair with Mid/Side, every other channel (centre, LFE) as a mono slot.
// Analysis (smart filter, matching, groups, analyser) runs on a stereo downmix.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>

namespace ondas {

inline constexpr int kMaxChannels = 8;
inline constexpr int kMaxSlots = kMaxChannels;

struct Slot {
    int ch0 = 0, ch1 = -1;   // channel indices in the buffer; ch1 = -1: mono slot
    float toLeft = 1.f, toRight = 1.f;   // downmix weights of ch0 (mono slot: to both sides); ch1 mirrors them
};

// slots of a channel set, in buffer order; mono and stereo give one slot
std::vector<Slot> slotsFor(const juce::AudioChannelSet& set);

// stereo downmix of `numChannels` channels into l, r (n samples)
void downmix(const std::vector<Slot>& slots, const float* const* chans, int n, float* l, float* r);

} // namespace ondas
