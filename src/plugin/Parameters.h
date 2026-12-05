// Ondas EQ — host parameters (ids, ranges, mappings).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "dsp/Equalizer.h"
#include "dsp/Smart.h"

namespace ondas::params {

// band parameter ids: "bNN_<name>", NN = 01..24
juce::String bandId(int band, const char* name);
// smart weight parameter ids: "swN_<name>", N = 1..2
juce::String weightId(int weight, const char* name);
inline constexpr int kNumWeights = 2;

inline constexpr const char* kOutput = "output_gain";
inline constexpr const char* kBypass = "bypass";
inline constexpr const char* kAutoGain = "auto_gain";
inline constexpr const char* kLinearPhase = "linear_phase";
inline constexpr const char* kLinearLength = "linear_length";   // 0 Normal, 1 High, 2 Very high (kLinearLengthFactors)
inline constexpr const char* kMsBalance = "ms_balance";
inline constexpr const char* kSidePan = "side_pan";
inline constexpr const char* kMsSolo = "ms_solo";
inline constexpr const char* kSmartOn = "smart_on";
inline constexpr const char* kSmartAmount = "smart_amount";
inline constexpr const char* kSmartLearn = "smart_learn";
inline constexpr const char* kSmartProfile = "smart_profile";
inline constexpr const char* kSmartTarget = "smart_target";
inline constexpr const char* kSmartModel = "smart_model";   // use the trained model when one is installed   // 0 = profile, 1 = references
inline constexpr const char* kGroupOn = "group_on";
inline constexpr const char* kGroupId = "group_id";
inline constexpr const char* kGroupLayer = "group_layer";
inline constexpr const char* kGroupImpact = "group_impact";
inline constexpr const char* kGroupDynamic = "group_dynamic";
inline constexpr const char* kGroupDepth = "group_depth";     // the group's depth (%), the same on every member
inline constexpr const char* kGroupListen = "group_listen";   // hear what this track gives up to the group   // the cut follows the protected tracks' activity
// EQ matching
inline constexpr const char* kMatchDynamic = "match_dynamic";
inline constexpr const char* kMatchSpeed = "match_speed";
inline constexpr const char* kMatchMs = "match_ms";
inline constexpr const char* kMatchIndivRef = "match_indiv_ref";
inline constexpr const char* kMatchIndivInput = "match_indiv_input";
inline constexpr const char* kMatchSmooth = "match_smooth";
inline constexpr const char* kMatchAnalytical = "match_analytical";
inline constexpr const char* kMatchAvgMax = "match_avgmax";
inline constexpr const char* kMatchQuality = "match_quality";
inline constexpr const char* kMatchShift = "match_shift";
inline constexpr const char* kMatchAutoShift = "match_autoshift";
inline constexpr const char* kMatchRefLevel = "match_ref_level";   // reference loudness after the correction
inline constexpr const char* kMatchMinPhase = "match_minphase";
inline constexpr const char* kMatchFMin = "match_fmin";
inline constexpr const char* kMatchFMax = "match_fmax";
inline constexpr const char* kMatchFMinSide = "match_fmin_side";
inline constexpr const char* kMatchFMaxSide = "match_fmax_side";

juce::AudioProcessorValueTreeState::ParameterLayout createLayout(const juce::StringArray& profileNames);

// Reads the raw parameter values of one band.
struct BandRefs {
    std::atomic<float>* on;
    std::atomic<float>* type;
    std::atomic<float>* freq;
    std::atomic<float>* gain;
    std::atomic<float>* q;
    std::atomic<float>* mode;
    std::atomic<float>* slope;
    // dynamic section
    std::atomic<float>* dynOn;
    std::atomic<float>* threshold;
    std::atomic<float>* ratio;
    std::atomic<float>* attack;
    std::atomic<float>* release;
    std::atomic<float>* range;

    void bind(juce::AudioProcessorValueTreeState& s, int band);
    [[nodiscard]] BandParams read() const;
};

// Reads one smart weight.
struct WeightRefs {
    std::atomic<float>* on;
    std::atomic<float>* freq;
    std::atomic<float>* width;
    std::atomic<float>* strength;
    std::atomic<float>* slopeLow;
    std::atomic<float>* slopeHigh;
    std::atomic<float>* smoothing;
    std::atomic<float>* adaptive;
    std::atomic<float>* mode;
    void bind(juce::AudioProcessorValueTreeState& s, int weight);
    [[nodiscard]] smart::Weight read() const;
};

inline constexpr std::array<int, 8> kSlopes = {6, 12, 18, 24, 36, 48, 72, 96};

} // namespace ondas::params
