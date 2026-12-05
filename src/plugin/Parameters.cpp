// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/Parameters.h"

namespace ondas::params {
using namespace juce;
using APF = AudioParameterFloat;
using APB = AudioParameterBool;
using APC = AudioParameterChoice;
using API = AudioParameterInt;

String bandId(int band, const char* name) { return "b" + String(band + 1).paddedLeft('0', 2) + "_" + name; }
String weightId(int w, const char* name) { return "sw" + String(w + 1) + "_" + name; }

namespace {
// frequency 20 Hz .. 20 kHz, logarithmic: f = 20 * 1000^v
NormalisableRange<float> freqRange() {
    return {20.f, 20000.f,
            [](float a, float b, float v) { return a * std::pow(b / a, v); },
            [](float a, float b, float f) { return std::log(f / a) / std::log(b / a); },
            [](float, float, float f) { return f; }};
}
// Q 0.01 .. 20, cubic: q = 0.01 + 19.99 v^3
NormalisableRange<float> qRange() {
    return {0.01f, 20.f,
            [](float a, float b, float v) { return a + (b - a) * v * v * v; },
            [](float a, float b, float q) { return std::cbrt((q - a) / (b - a)); },
            [](float, float, float q) { return q; }};
}
String hz(float f, int) { return f < 1000.f ? String(f, f < 100.f ? 1 : 0) + " Hz" : String(f / 1000.f, 2) + " kHz"; }
String db(float v, int) { return String(v, 1) + " dB"; }
String ms(float v, int) { return String(v, 0) + " ms"; }

AudioParameterFloatAttributes attrs(String (*fn)(float, int)) { return AudioParameterFloatAttributes().withStringFromValueFunction(fn); }
} // namespace

AudioProcessorValueTreeState::ParameterLayout createLayout(const StringArray& profileNames) {
    AudioProcessorValueTreeState::ParameterLayout layout;
    const StringArray types = {"Bell", "Flat Top", "Low Cut", "High Cut", "Low Shelf", "High Shelf", "Tilt"};
    const StringArray modes = {"Stereo", "Mid", "Side"};
    StringArray slopes;
    for (int s : kSlopes) slopes.add(String(s) + " dB/oct");

    for (int b = 0; b < kNumBands; ++b) {
        const String n = "Band " + String(b + 1) + " ";
        auto group = std::make_unique<AudioProcessorParameterGroup>("band" + String(b + 1), "Band " + String(b + 1), " | ");
        group->addChild(std::make_unique<APB>(ParameterID{bandId(b, "on"), 1}, n + "On", false));
        group->addChild(std::make_unique<APC>(ParameterID{bandId(b, "type"), 1}, n + "Type", types, 0));
        group->addChild(std::make_unique<APF>(ParameterID{bandId(b, "freq"), 1}, n + "Frequency", freqRange(), 1000.f, attrs(hz)));
        group->addChild(std::make_unique<APF>(ParameterID{bandId(b, "gain"), 1}, n + "Gain", NormalisableRange<float>(-24.f, 24.f), 0.f, attrs(db)));
        group->addChild(std::make_unique<APF>(ParameterID{bandId(b, "q"), 1}, n + "Q", qRange(), 0.7f,
                                              AudioParameterFloatAttributes().withStringFromValueFunction([](float q, int) { return String(q, 2); })));
        group->addChild(std::make_unique<APC>(ParameterID{bandId(b, "mode"), 1}, n + "Channel", modes, 0));
        group->addChild(std::make_unique<APC>(ParameterID{bandId(b, "slope"), 1}, n + "Slope", slopes, 1));
        group->addChild(std::make_unique<APB>(ParameterID{bandId(b, "dyn"), 1}, n + "Dynamic", false));
        group->addChild(std::make_unique<APF>(ParameterID{bandId(b, "thresh"), 1}, n + "Threshold", NormalisableRange<float>(-80.f, 0.f), -24.f, attrs(db)));
        group->addChild(std::make_unique<APF>(ParameterID{bandId(b, "ratio"), 1}, n + "Ratio", NormalisableRange<float>(1.f, 10.f), 2.f,
                                              AudioParameterFloatAttributes().withStringFromValueFunction([](float r, int) { return String(r, 1) + ":1"; })));
        group->addChild(std::make_unique<APF>(ParameterID{bandId(b, "attack"), 1}, n + "Attack", NormalisableRange<float>(0.f, 300.f), 15.f, attrs(ms)));
        group->addChild(std::make_unique<APF>(ParameterID{bandId(b, "release"), 1}, n + "Release", NormalisableRange<float>(0.f, 2500.f), 250.f, attrs(ms)));
        group->addChild(std::make_unique<APF>(ParameterID{bandId(b, "range"), 1}, n + "Dynamic Range", NormalisableRange<float>(-24.f, 24.f), 0.f, attrs(db)));
        layout.add(std::move(group));
    }
    layout.add(std::make_unique<APF>(ParameterID{kOutput, 1}, "Output Gain", NormalisableRange<float>(-24.f, 24.f), 0.f, attrs(db)));
    layout.add(std::make_unique<APB>(ParameterID{kBypass, 1}, "Bypass", false));
    layout.add(std::make_unique<APB>(ParameterID{kAutoGain, 1}, "Auto Gain", false));
    layout.add(std::make_unique<APB>(ParameterID{kLinearPhase, 1}, "Linear Phase", false));
    layout.add(std::make_unique<APC>(ParameterID{kLinearLength, 1}, "Linear Phase Length", StringArray{"Normal", "High", "Very high"}, 0));
    layout.add(std::make_unique<APF>(ParameterID{kMsBalance, 1}, "Mid/Side Balance", NormalisableRange<float>(0.f, 100.f), 50.f,
                                     AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) {
                                         if (std::abs(v - 50.f) < 0.5f) return String("Centre");
                                         return (v < 50.f ? "Side +" : "Mid +") + String(std::abs(v - 50.f) * 2.f, 0) + " %";
                                     })));
    layout.add(std::make_unique<APF>(ParameterID{kSidePan, 1}, "Side Pan", NormalisableRange<float>(-100.f, 100.f), 0.f,
                                     AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) {
                                         if (std::abs(v) < 0.5f) return String("Centre");
                                         return (v < 0.f ? "L " : "R ") + String(std::abs(v), 0);
                                     })));
    layout.add(std::make_unique<APC>(ParameterID{kMsSolo, 1}, "Mid/Side Solo", StringArray{"None", "Mid", "Side"}, 0));
    layout.add(std::make_unique<APB>(ParameterID{kSmartOn, 1}, "Smart", false));
    layout.add(std::make_unique<APF>(ParameterID{kSmartAmount, 1}, "Smart Amount", NormalisableRange<float>(0.f, 200.f), 60.f,
                                     AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) { return String(v, 0) + " %"; })));
    layout.add(std::make_unique<APB>(ParameterID{kSmartLearn, 1}, "Learn", false));
    layout.add(std::make_unique<APC>(ParameterID{kSmartProfile, 1}, "Profile", profileNames, 0));
    layout.add(std::make_unique<APC>(ParameterID{kSmartTarget, 1}, "Smart Target", StringArray{"Profile", "Reference"}, 0));
    layout.add(std::make_unique<APB>(ParameterID{kSmartModel, 1}, "Smart Trained Model", true));
    layout.add(std::make_unique<APB>(ParameterID{kGroupOn, 1}, "Group On", false));
    layout.add(std::make_unique<APB>(ParameterID{kGroupDynamic, 1}, "Group Dynamic", true));
    layout.add(std::make_unique<APF>(ParameterID{kGroupDepth, 1}, "Group Depth", NormalisableRange<float>(0.f, 200.f), 100.f,
                                     AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) { return String(v, 0) + " %"; })));
    layout.add(std::make_unique<APB>(ParameterID{kGroupListen, 1}, "Group Listen", false));
    layout.add(std::make_unique<APC>(ParameterID{kGroupId, 1}, "Group", StringArray{"A", "B", "C", "D", "E", "F", "G", "H"}, 0));
    layout.add(std::make_unique<APC>(ParameterID{kGroupLayer, 1}, "Layer", StringArray{"Front", "Middle", "Back"}, 1));
    layout.add(std::make_unique<APF>(ParameterID{kGroupImpact, 1}, "Group Impact", NormalisableRange<float>(0.f, 100.f), 100.f,
                                     AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) { return String(v, 0) + " %"; })));
    auto num = [](int decimals) {
        return AudioParameterFloatAttributes().withStringFromValueFunction([decimals](float v, int) { return String(v, decimals); });
    };
    {   // EQ matching
        auto g = std::make_unique<AudioProcessorParameterGroup>("match", "Match", " | ");
        auto pct = AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) { return String(v, 0) + " %"; });
        auto pct1 = AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) { return String(v, 1) + " %"; });
        auto limitHz = [](bool isMin) {
            return AudioParameterFloatAttributes().withStringFromValueFunction([isMin](float v, int) {
                if (isMin ? v <= 20.01f : v >= 19999.f) return String("Off");
                return v < 1000.f ? String(v, 1) + " Hz" : String(v / 1000.f, 2) + " kHz";
            });
        };
        g->addChild(std::make_unique<APB>(ParameterID{kMatchDynamic, 1}, "Smart Dynamic", false));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchSpeed, 1}, "Smart Dynamic Time", NormalisableRange<float>(0.5f, 10.f, 0.f, 0.5f), 3.f,
                                          AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) { return String(v, 1) + " s"; })));
        g->addChild(std::make_unique<APB>(ParameterID{kMatchMs, 1}, "Smart Mid/Side", true));
        g->addChild(std::make_unique<APB>(ParameterID{kMatchIndivRef, 1}, "Smart Individual Channels for Reference", true));
        g->addChild(std::make_unique<APB>(ParameterID{kMatchIndivInput, 1}, "Smart Individual Channels for Input", true));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchSmooth, 1}, "Smart Smoothness", NormalisableRange<float>(0.f, 20.f), 2.f, pct1));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchAnalytical, 1}, "Smart Analytical Smoothing", NormalisableRange<float>(0.f, 100.f), 0.f, pct));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchAvgMax, 1}, "Smart Average vs. Max", NormalisableRange<float>(0.f, 100.f), 0.f, pct));
        g->addChild(std::make_unique<API>(ParameterID{kMatchQuality, 1}, "Smart Quality", 1, 8, 4));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchShift, 1}, "Smart Shift", NormalisableRange<float>(-24.f, 24.f), 0.f,
                                          AudioParameterFloatAttributes().withStringFromValueFunction(
                                              [](float v, int) { return (v > 0.f ? "+" : "") + String(v, 2) + " st"; })));
        g->addChild(std::make_unique<APB>(ParameterID{kMatchAutoShift, 1}, "Smart Auto Shift", false));
        g->addChild(std::make_unique<APB>(ParameterID{kMatchRefLevel, 1}, "Smart Reference Level", false));
        g->addChild(std::make_unique<APB>(ParameterID{kMatchMinPhase, 1}, "Smart Minimum Phase", true));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchFMin, 1}, "Smart Frequency Min", freqRange(), 20.f, limitHz(true)));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchFMax, 1}, "Smart Frequency Max", freqRange(), 20000.f, limitHz(false)));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchFMinSide, 1}, "Smart Frequency Min Side", freqRange(), 20.f, limitHz(true)));
        g->addChild(std::make_unique<APF>(ParameterID{kMatchFMaxSide, 1}, "Smart Frequency Max Side", freqRange(), 20000.f, limitHz(false)));
        layout.add(std::move(g));
    }
    for (int w = 0; w < kNumWeights; ++w) {
        const String n = "Smart Weight " + String(w + 1) + " ";
        auto group = std::make_unique<AudioProcessorParameterGroup>("sw" + String(w + 1), "Smart Weight " + String(w + 1), " | ");
        group->addChild(std::make_unique<APB>(ParameterID{weightId(w, "on"), 1}, n + "On", false));
        group->addChild(std::make_unique<APF>(ParameterID{weightId(w, "freq"), 1}, n + "Frequency", freqRange(), 600.f, attrs(hz)));
        group->addChild(std::make_unique<APF>(ParameterID{weightId(w, "width"), 1}, n + "Width", NormalisableRange<float>(0.f, 100.f), 70.f, num(0)));
        group->addChild(std::make_unique<APF>(ParameterID{weightId(w, "strength"), 1}, n + "Strength", NormalisableRange<float>(-100.f, 100.f), 60.f, num(0)));
        group->addChild(std::make_unique<APF>(ParameterID{weightId(w, "slope_lo"), 1}, n + "Slope Lower", NormalisableRange<float>(0.f, 10.f), 2.f, num(1)));
        group->addChild(std::make_unique<APF>(ParameterID{weightId(w, "slope_hi"), 1}, n + "Slope Upper", NormalisableRange<float>(0.f, 10.f), 2.f, num(1)));
        group->addChild(std::make_unique<APF>(ParameterID{weightId(w, "smoothing"), 1}, n + "Smoothing", NormalisableRange<float>(0.f, 100.f), 25.f, num(0)));
        group->addChild(std::make_unique<APF>(ParameterID{weightId(w, "adaptive"), 1}, n + "Adaptive", NormalisableRange<float>(0.f, 100.f), 0.f, num(0)));
        group->addChild(std::make_unique<APC>(ParameterID{weightId(w, "mode"), 1}, n + "Mode", StringArray{"Track", "Group", "Track + Group"}, 1));
        layout.add(std::move(group));
    }
    return layout;
}

void WeightRefs::bind(AudioProcessorValueTreeState& s, int w) {
    auto get = [&](const char* name) { return s.getRawParameterValue(weightId(w, name)); };
    on = get("on"); freq = get("freq"); width = get("width"); strength = get("strength"); slopeLow = get("slope_lo");
    slopeHigh = get("slope_hi"); smoothing = get("smoothing"); adaptive = get("adaptive"); mode = get("mode");
}

smart::Weight WeightRefs::read() const {
    smart::Weight w;
    w.on = on->load() > 0.5f;
    w.freq = freq->load(); w.width = width->load(); w.strength = strength->load();
    w.slopeLow = slopeLow->load(); w.slopeHigh = slopeHigh->load(); w.smoothing = smoothing->load(); w.adaptive = adaptive->load();
    w.mode = static_cast<smart::WeightMode>(std::clamp(static_cast<int>(mode->load()), 0, 2));
    return w;
}

void BandRefs::bind(AudioProcessorValueTreeState& s, int b) {
    auto get = [&](const char* name) { return s.getRawParameterValue(bandId(b, name)); };
    on = get("on"); type = get("type"); freq = get("freq"); gain = get("gain"); q = get("q"); mode = get("mode");
    slope = get("slope"); dynOn = get("dyn"); threshold = get("thresh"); ratio = get("ratio"); attack = get("attack");
    release = get("release"); range = get("range");
}

BandParams BandRefs::read() const {
    BandParams p;
    p.on = on->load() > 0.5f;
    p.type = static_cast<BandType>(std::clamp(static_cast<int>(type->load()), 0, kNumBandTypes - 1));
    p.freq = freq->load();
    p.gainDb = gain->load();
    p.q = q->load();
    p.mode = static_cast<ChannelMode>(std::clamp(static_cast<int>(mode->load()), 0, 2));
    p.dynOn = dynOn->load() > 0.5f;
    p.thresholdDb = threshold->load();
    p.ratio = ratio->load();
    p.attackMs = attack->load();
    p.releaseMs = release->load();
    p.rangeDb = range->load();
    p.slopeDbOct = kSlopes[static_cast<size_t>(std::clamp(static_cast<int>(slope->load()), 0, static_cast<int>(kSlopes.size()) - 1))];
    return p;
}

} // namespace ondas::params
