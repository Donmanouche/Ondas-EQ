// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/Channels.h"

#include <cmath>

namespace ondas {
using namespace juce;

std::vector<Slot> slotsFor(const AudioChannelSet& set) {
    using CT = AudioChannelSet::ChannelType;
    static const std::pair<CT, CT> partners[] = {
        {AudioChannelSet::left, AudioChannelSet::right},
        {AudioChannelSet::leftSurround, AudioChannelSet::rightSurround},
        {AudioChannelSet::leftSurroundSide, AudioChannelSet::rightSurroundSide},
        {AudioChannelSet::leftSurroundRear, AudioChannelSet::rightSurroundRear},
        {AudioChannelSet::leftCentre, AudioChannelSet::rightCentre},
        {AudioChannelSet::wideLeft, AudioChannelSet::wideRight},
    };
    const int n = set.size();
    std::vector<Slot> slots;
    if (n <= 0) return slots;
    if (n <= 2 || set.isDiscreteLayout()) {   // mono, stereo, or channels without roles: consecutive pairs
        for (int c = 0; c < n; c += 2) slots.push_back({c, c + 1 < n ? c + 1 : -1, 1.f, 1.f});
        if (n > 2) for (auto& s : slots) s.toLeft = s.toRight = std::sqrt(0.5f);
        return slots;
    }
    std::vector<bool> used(static_cast<size_t>(n), false);
    const float half = std::sqrt(0.5f);
    for (int c = 0; c < n; ++c) {
        if (used[static_cast<size_t>(c)]) continue;
        const auto type = set.getTypeOfChannel(c);
        int partner = -1;
        bool front = false;
        for (const auto& [lt, rt] : partners)
            if (type == lt) {
                partner = set.getChannelIndexForType(rt);
                front = lt == AudioChannelSet::left;
            }
        used[static_cast<size_t>(c)] = true;
        if (partner >= 0 && !used[static_cast<size_t>(partner)]) {
            used[static_cast<size_t>(partner)] = true;
            slots.push_back({c, partner, front ? 1.f : half, 0.f});   // left goes left, right goes right
        } else {
            const float w = type == AudioChannelSet::LFE || type == AudioChannelSet::LFE2 ? 0.f : half;
            slots.push_back({c, -1, w, w});
        }
    }
    return slots;
}

void downmix(const std::vector<Slot>& slots, const float* const* chans, int n, float* l, float* r) {
    std::fill(l, l + n, 0.f);
    std::fill(r, r + n, 0.f);
    for (const auto& s : slots) {
        const float* a = chans[s.ch0];
        if (s.ch1 >= 0) {   // pair: left side to left, right side to right
            const float* b = chans[s.ch1];
            const float g = s.toLeft;
            for (int i = 0; i < n; ++i) {
                l[i] += g * a[i];
                r[i] += g * b[i];
            }
        } else if (s.toLeft != 0.f || s.toRight != 0.f) {
            for (int i = 0; i < n; ++i) {
                l[i] += s.toLeft * a[i];
                r[i] += s.toRight * a[i];
            }
        }
    }
}

} // namespace ondas
