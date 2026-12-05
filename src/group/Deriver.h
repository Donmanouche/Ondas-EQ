// Ondas EQ — the group leader's model: from the observations of all members (with their layers), the response
// of every member at once. The default model is the psychoacoustic MaskingDeriver; a trained network with
// the same inputs and outputs can replace it. Responses are at full impact; each member scales its own.
// JUCE-free.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <vector>

#include "dsp/Unmask.h"
#include "group/Observation.h"

namespace ondas::group {

struct DeriveInput {
    unmask::Layer layer = unmask::Layer::Middle;
    const Observation* observation = nullptr;
};

// A member's response and, for dynamic unmasking, the tracks it is for: per band, the share of the cut due to each
// protected member (1 for the track causing most of it).
struct DerivedSource {
    size_t member = 0;
    smart::Curve share{};
};
struct Derived {
    smart::Curve response{};
    std::vector<DerivedSource> sources;
};

class Deriver {
public:
    virtual ~Deriver() = default;
    // one response (dB) per input, in the same order
    virtual std::vector<smart::Curve> derive(const std::vector<DeriveInput>& members) = 0;
    // with the sources (a deriver that does not know them gives none: the cut is then static)
    virtual std::vector<Derived> deriveDetailed(const std::vector<DeriveInput>& members) {
        std::vector<Derived> out;
        for (auto& r : derive(members)) out.push_back({r, {}});
        return out;
    }
};

// Psychoacoustic unmasking (the default). For every frame and band, the masking threshold each track casts on the
// others (its band power spread along the Bark scale with Schroeder's spreading function, minus a masking index that
// depends on how tonal the masker is there: about 5.5 dB for a noise-like band, 14.5 dB + its Bark rate for a tonal
// peak, as in the classic psychoacoustic models); where a higher-priority track falls under that threshold, the
// masking track is cut by what brings the other back above it with a margin. Layers: a track yields fully to tracks
// in front of it and half to tracks of its own layer, never to tracks behind. The frames of two tracks are paired by
// the time they were played (the observations carry it), else from their ends. The cuts are averaged over the
// paired frames (a cut follows how often the clash happens), then combined (the strongest), smoothed and limited;
// each member's cut is given with the share due to each track it protects.
class MaskingDeriver final : public Deriver {
public:
    struct Settings {
        double maxCutDb = 9.0;      // deepest cut a track takes
        double marginDb = 8.0;      // how far above the masking threshold a protected track should be (clarity)
        double noiseIndexDb = 5.5;  // threshold below the spread excitation of a noise-like masker band
        double tonalIndexDb = 14.5; // ... of a tonal masker band (plus its Bark rate)
        double sameLayer = 0.5;     // share of the cut between tracks of the same layer
        double floorDb = 20.0;      // bands more than this below a track's frame peak do not need protection
        double presenceDb = 6.0;    // a track is cut only in bands where it is at most this below the protected one
        double levelShare = 0.5;    // share of the cut common to all bands that is removed (a level change, not a shape)
    };
    MaskingDeriver() = default;
    explicit MaskingDeriver(const Settings& s) : set(s) {}
    std::vector<smart::Curve> derive(const std::vector<DeriveInput>& members) override;
    std::vector<Derived> deriveDetailed(const std::vector<DeriveInput>& members) override;

private:
    Settings set;
};

// Frame pairs of two observations: by their times when both have them (within 60 % of a frame hop), else aligned
// from their ends.
std::vector<std::pair<size_t, size_t>> pairFrames(const Observation& a, const Observation& b);

class UnmaskDeriver final : public Deriver {
public:
    explicit UnmaskDeriver(double maxCutDb = 9.0) : maxCut(maxCutDb) {}
    std::vector<smart::Curve> derive(const std::vector<DeriveInput>& members) override;

private:
    double maxCut;
};

} // namespace ondas::group
