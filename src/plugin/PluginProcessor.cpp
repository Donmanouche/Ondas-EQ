// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/PluginProcessor.h"

#include "plugin/PluginEditor.h"
#include "dsp/Smart.h"
#include "dsp/BandFit.h"
#include "dsp/Match.h"

#include <BinaryData.h>
#include <complex>

namespace ondas {
using namespace juce;

OndasProcessor::OndasProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", AudioChannelSet::stereo(), true)
                         .withOutput("Output", AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "OndasEQ", params::createLayout(profileStore.names())),
      smartEngine(profileStore, [this] { return readSmart(); }),
      matchEngine([this] { return readMatch(); }),
      linear([this] { return readBands(); }, [this] { return smartEngine.appliedCurve(); }) {
    for (int b = 0; b < kNumBands; ++b) bands[static_cast<size_t>(b)].bind(state, b);
    output = state.getRawParameterValue(params::kOutput);
    bypass = state.getRawParameterValue(params::kBypass);
    linearPhase = state.getRawParameterValue(params::kLinearPhase);
    msBalance = state.getRawParameterValue(params::kMsBalance);
    sidePan = state.getRawParameterValue(params::kSidePan);
    msSolo = state.getRawParameterValue(params::kMsSolo);
    smartOn = state.getRawParameterValue(params::kSmartOn);
    smartAmount = state.getRawParameterValue(params::kSmartAmount);
    smartLearn = state.getRawParameterValue(params::kSmartLearn);
    smartProfile = state.getRawParameterValue(params::kSmartProfile);
    for (int w = 0; w < params::kNumWeights; ++w) weights[static_cast<size_t>(w)].bind(state, w);
    groupOn = state.getRawParameterValue(params::kGroupOn);
    groupId = state.getRawParameterValue(params::kGroupId);
    groupLayer = state.getRawParameterValue(params::kGroupLayer);
    groupImpact = state.getRawParameterValue(params::kGroupImpact);
    // the trained smart model, when one is installed
    auto m = std::make_shared<smart::Model>();
    String why;
    // the user's model file when there is one, else the model built into the plug-in
    if (ProfileStore::loadModel(ProfileStore::modelFile(), *m, why)
        || ProfileStore::loadModel(JSON::parse(String::fromUTF8(OndasData::smartmodel_json, OndasData::smartmodel_jsonSize)), *m, why)) {
        smartModel = m;
        smartEngine.setModel(smartModel);
    }
    audition = std::make_unique<Audition>();
    startTimerHz(10);
}

OndasProcessor::~OndasProcessor() { releaseAll(); }

bool OndasProcessor::modelInUse() const {
    smart::Curve c{};
    return smartModel && param(params::kSmartModel)->load() > 0.5f && param(params::kSmartTarget)->load() < 0.5f
           && (smartEngine.modelCorrection(c) || smartEngine.modelCorrection(c, true));
}

bool OndasProcessor::adaptiveWanted() const {
    if (smartOn->load() < 0.5f || param(params::kSmartTarget)->load() > 0.5f) return false;
    for (const auto& w : weights) {
        const auto x = w.read();
        if (x.on && x.adaptive > 0.0 && x.mode != smart::WeightMode::Group) return true;
    }
    return false;
}

SmartEngine::Settings OndasProcessor::readSmart() const {
    SmartEngine::Settings s;
    s.on = smartOn->load() > 0.5f;
    s.learning = smartLearn->load() > 0.5f;
    s.amount = smartAmount->load();
    s.profile = profileIndex();
    for (size_t w = 0; w < s.weights.size(); ++w) s.weights[w] = weights[w].read();
    s.correction = false;   // the profile target runs in the matching stage
    s.adaptive = adaptiveWanted();
    s.liveModel = s.on && smartModel && param(params::kSmartModel)->load() > 0.5f && param(params::kSmartTarget)->load() < 0.5f
                  && param(params::kMatchDynamic)->load() > 0.5f;
    s.liveSeconds = param(params::kMatchSpeed)->load();
    s.groupOn = groupOn->load() > 0.5f;
    s.group = static_cast<int>(groupId->load());
    s.layer = static_cast<int>(groupLayer->load());
    s.impact = groupImpact->load();
    s.groupDynamic = param(params::kGroupDynamic)->load() > 0.5f;
    s.depth = param(params::kGroupDepth)->load();
    s.groupListen = param(params::kGroupListen)->load() > 0.5f;
    return s;
}

MatchEngine::Settings OndasProcessor::readMatch() const {
    auto on = [this](const char* id) { return param(id)->load() > 0.5f; };
    auto val = [this](const char* id) { return static_cast<double>(param(id)->load()); };
    MatchEngine::Settings s;
    s.on = smartOn->load() > 0.5f;
    s.learn = smartLearn->load() > 0.5f;
    s.profileTarget = val(params::kSmartTarget) < 0.5;
    if (profileStore.size() > 0)
        s.profile = profileStore.get(profileIndex()).target;
    for (size_t w = 0; w < s.weights.size(); ++w) s.weights[w] = weights[w].read();
    if (s.profileTarget && smartModel && param(params::kSmartModel)->load() > 0.5f)
        s.modelValid = smartEngine.modelCorrection(s.modelDb, param(params::kMatchDynamic)->load() > 0.5f);
    if (s.profileTarget && adaptiveWanted() && profileStore.size() > 0) {
        smart::Curve livePower{};
        if (smartEngine.liveSpectrum(livePower)) {
            const auto prof = profileStore.get(profileIndex());
            s.adaptiveDb = smart::adaptiveResponseDb(prof, livePower);
            for (auto& v : s.adaptiveDb) v = std::round(v * 100.0) / 100.0;   // 0.01 dB steps: no redesign for noise
            s.adaptiveValid = true;
        }
    }
    s.dynamic = on(params::kMatchDynamic);
    s.dynamicSeconds = val(params::kMatchSpeed);
    s.midSide = on(params::kMatchMs);
    s.minimumPhase = on(params::kMatchMinPhase);
    auto& c = s.curve;
    c.smoothness = val(params::kMatchSmooth);
    c.analyticalSmoothing = val(params::kMatchAnalytical);
    c.avgVsMax = val(params::kMatchAvgMax);
    c.quality = static_cast<int>(val(params::kMatchQuality));
    c.shiftSemitones = val(params::kMatchShift);
    c.autoShift = on(params::kMatchAutoShift);
    c.matchLevel = on(params::kMatchRefLevel);
    // no Limit control since levels are aligned before matching: a fixed soft ceiling, only a safety for extreme
    // cases (a stem matched to a full mix)
    c.gainLimitDb = kMatchSafetyDb;
    c.amount = smartAmount->load();
    c.individualReference = on(params::kMatchIndivRef);
    c.individualInput = on(params::kMatchIndivInput);
    auto lo = [](double f) { return f <= 20.01 ? 0.0 : f; };
    auto hi = [](double f) { return f >= 19999.0 ? 0.0 : f; };
    c.range[0] = {lo(val(params::kMatchFMin)), hi(val(params::kMatchFMax))};
    c.range[1] = {lo(val(params::kMatchFMinSide)), hi(val(params::kMatchFMaxSide))};
    return s;
}

// RBJ biquads for listening to one band (direct form II transposed, per channel)
struct OndasProcessor::Audition {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    std::array<double, 2 * kMaxChannels> z{};
    void design(BandType t, double f, double q, double sr) {
        f = std::clamp(f, 10.0, 0.45 * sr);
        const double w = 2.0 * MathConstants<double>::pi * f / sr, cw = std::cos(w), sw = std::sin(w);
        // a bell (and a flat top, a tilt) is heard as a band-pass at its frequency and Q; a cut or a shelf as the part it acts on
        const bool lowPart = t == BandType::LowCut || t == BandType::LowShelf, highPart = t == BandType::HighCut || t == BandType::HighShelf;
        const double alpha = sw / (2.0 * (lowPart || highPart ? 0.7071 : std::clamp(q, 0.3, 20.0)));
        double nb0, nb1, nb2;
        if (lowPart) { nb0 = (1 - cw) / 2; nb1 = 1 - cw; nb2 = (1 - cw) / 2; }
        else if (highPart) { nb0 = (1 + cw) / 2; nb1 = -(1 + cw); nb2 = (1 + cw) / 2; }
        else { nb0 = alpha; nb1 = 0; nb2 = -alpha; }
        const double a0 = 1 + alpha;
        b0 = nb0 / a0; b1 = nb1 / a0; b2 = nb2 / a0; a1 = -2 * cw / a0; a2 = (1 - alpha) / a0;
    }
    float tick(int ch, float x) {
        auto& s1 = z[static_cast<size_t>(2 * ch)];
        auto& s2 = z[static_cast<size_t>(2 * ch + 1)];
        const double y = b0 * x + s1;
        s1 = b1 * x - a1 * y + s2;
        s2 = b2 * x - a2 * y;
        return static_cast<float>(y);
    }
};

int OndasProcessor::lengthFactor() const {
    return kLinearLengthFactors[std::clamp(static_cast<int>(param(params::kLinearLength)->load()), 0, 2)];
}

void OndasProcessor::writeDry(const AudioBuffer<float>& buffer, int n) {
    const int size = dryRing.getNumSamples();
    if (size == 0) return;
    const int chans = std::min(buffer.getNumChannels(), dryRing.getNumChannels());
    for (int c = 0; c < chans; ++c) {
        const int first = std::min(n, size - dryPos);
        dryRing.copyFrom(c, dryPos, buffer, c, 0, first);
        if (first < n) dryRing.copyFrom(c, 0, buffer, c, first, n - first);
    }
    dryPos = (dryPos + n) % size;
}

void OndasProcessor::readDry(AudioBuffer<float>& out, int n, int delay) const {
    // the block written last ends at dryPos: sample i of this block was written at dryPos - n + i
    const int size = dryRing.getNumSamples();
    const int chans = std::min(out.getNumChannels(), dryRing.getNumChannels());
    if (size == 0 || delay + n > size) return;   // no room for that delay: leave the signal as it is
    const int start = ((dryPos - n - delay) % size + size) % size;
    for (int c = 0; c < chans; ++c) {
        const int first = std::min(n, size - start);
        out.copyFrom(c, 0, dryRing, c, start, first);
        if (first < n) out.copyFrom(c, first, dryRing, c, 0, n - first);
    }
}

int OndasProcessor::wantedLatency() const {
    return (linearPhase->load() > 0.5f ? linear.getLatency() : 0) + matchEngine.latency();
}

void OndasProcessor::updateTrackProperties(const TrackProperties& properties) {
    smartEngine.setTrackName(properties.name.has_value() ? properties.name->toStdString() : std::string());
}

MidSideSettings OndasProcessor::readMidSide() const {
    return {msBalance->load(), sidePan->load(), static_cast<MsSolo>(std::clamp(static_cast<int>(msSolo->load()), 0, 2))};
}

std::array<BandParams, kNumBands> OndasProcessor::readBands() const {
    std::array<BandParams, kNumBands> out{};
    for (size_t b = 0; b < out.size(); ++b) out[b] = bands[b].read();
    return out;
}

double OndasProcessor::loudnessChangeDb(const std::function<double(double)>& dbAt) {
    // K-weighting magnitude (BS.1770 pre-filter shelf and RLB high-pass, 48 kHz coefficients); pink noise has equal
    // power per octave, so on a log-frequency grid each point weighs |K(f)|^2
    auto biquad = [](double f, double b0, double b1, double b2, double a1, double a2) {
        const std::complex<double> z = std::polar(1.0, -2.0 * MathConstants<double>::pi * f / 48000.0);
        const auto h = (b0 + b1 * z + b2 * z * z) / (1.0 + a1 * z + a2 * z * z);
        return std::norm(h);
    };
    double num = 0.0, den = 0.0;
    for (int i = 0; i < 200; ++i) {
        const double f = 20.0 * std::pow(1000.0, i / 199.0);
        const double w = biquad(f, 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585)
                         * biquad(f, 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621);
        num += w * std::pow(10.0, dbAt(f) / 10.0);
        den += w;
    }
    return 10.0 * std::log10(num / den);
}

void OndasProcessor::updateAutoGain() {
    // the static loudness change of everything that shapes the Mid signal: bands, smart filter, matching
    const double sr = currentRate();
    std::array<BandParams, kNumBands> bp{};
    for (int b = 0; b < kNumBands; ++b) bp[static_cast<size_t>(b)] = bands[static_cast<size_t>(b)].read();
    const auto smartCurve = smartEngine.appliedCurve();
    const auto mv = matchEngine.view();
    const bool matchOn = smartOn->load() > 0.5f;
    const double change = loudnessChangeDb([&](double f) {
        double db = 0.0;
        for (const auto& p : bp)
            if (p.on && p.mode != ChannelMode::Side) {
                const double fs[1] = {f};
                double out[1] = {0.0};
                Equalizer::bandMagnitudeDb(p, sr, fs, out);
                db += out[0];
            }
        db += smart::curveAt(smartCurve, f);
        // (the reference level, a deliberate gain, is not compensated)
        if (matchOn && mv.curve[0].size() == static_cast<size_t>(match::kPoints)) db += match::curveAt(mv.curve[0], f) - mv.levelDb;
        return db;
    });
    autoGainTarget = static_cast<float>(std::clamp(-change, -24.0, 24.0));
}

void OndasProcessor::publishDisplay() {
    group::Display d;
    const double sr = currentRate();
    // input spectrum: band power of the tap's bins on the profile grid
    groupTap.setEnabled(true);
    groupTap.update(sr);
    const auto& bins = groupTap.spectrumDb();
    const double hz = groupTap.binHz();
    const auto& g = smart::grid();
    for (int i = 0; i < smart::kGridSize; ++i) {
        const double lo = i == 0 ? g[0] / std::sqrt(g[1] / g[0]) : std::sqrt(g[i - 1] * g[i]);
        const double hi = i == smart::kGridSize - 1 ? g[i] * std::sqrt(g[i] / g[i - 1]) : std::sqrt(g[i] * g[i + 1]);
        double p = 0.0;
        int count = 0;
        for (int k = std::max(1, static_cast<int>(lo / hz)); k <= static_cast<int>(hi / hz) && k < static_cast<int>(bins.size()); ++k, ++count)
            p += std::pow(10.0, bins[static_cast<size_t>(k)] / 10.0);
        if (count == 0 && !bins.empty()) {   // narrower than a bin: the nearest one
            p = std::pow(10.0, bins[static_cast<size_t>(std::clamp(static_cast<int>(g[i] / hz + 0.5), 0, static_cast<int>(bins.size()) - 1))] / 10.0);
            count = 1;
        }
        d.spectrumDb[static_cast<size_t>(i)] = count ? 10.0 * std::log10(std::max(p / count, 1e-20)) : -120.0;
    }
    // total Mid curve: bands, the smart correction, the group response
    const bool smartIsOn = smartOn->load() > 0.5f;
    const auto mv = matchEngine.view();
    const auto smartCurve = smartEngine.displayCurve();   // the smart correction and the group cut
    const auto groupCut = smartEngine.groupCutCurve();
    smart::Curve eqDb{};   // bands, matching and output gain: what the group hears this track through (with the smart curve)
    for (int b = 0; b < kNumBands; ++b) {
        const auto p = bands[static_cast<size_t>(b)].read();
        d.bands.push_back({p.on, p.dynOn, static_cast<uint8_t>(p.type), static_cast<uint8_t>(p.mode), static_cast<float>(p.freq),
                           static_cast<float>(p.gainDb), static_cast<float>(p.q)});
    }
    for (int i = 0; i < smart::kGridSize; ++i) {
        const double f[1] = {g[i]};
        double db = 0.0, one[1] = {0.0};
        for (int b = 0; b < kNumBands; ++b) {
            const auto p = bands[static_cast<size_t>(b)].read();
            if (!p.on || p.mode == ChannelMode::Side) continue;
            Equalizer::bandMagnitudeDb(p, sr, f, one);
            db += one[0];
        }
        if (smartIsOn && mv.curve[0].size() == static_cast<size_t>(match::kPoints)) db += match::curveAt(mv.curve[0], g[i]);
        eqDb[static_cast<size_t>(i)] = db + output->load() + (param(params::kAutoGain)->load() > 0.5f ? autoGainTarget.load() : 0.f);
        d.groupDb[static_cast<size_t>(i)] = groupCut[static_cast<size_t>(i)];
        d.curveDb[static_cast<size_t>(i)] = db + smartCurve[static_cast<size_t>(i)];
    }
    d.smartOn = smartIsOn;
    const auto names = profileStore.names();
    if (param(params::kSmartTarget)->load() < 0.5f) {
        if (runtimeProfileIndex.load() > 0) d.profile = runtimeProfileName().toStdString();
        else if (!names.isEmpty()) d.profile = names[std::clamp(static_cast<int>(smartProfile->load()), 0, names.size() - 1)].toStdString();
    } else {
        d.profile = mv.references.isEmpty() ? std::string("Reference") : mv.references[0].toStdString();
    }
    smartEngine.setEqCurve(eqDb);
    smartEngine.setGroupDisplay(std::move(d));
}

int OndasProcessor::profileIndex() const {
    if (const int r = runtimeProfileIndex.load(); r > 0) return r;
    return std::clamp(static_cast<int>(smartProfile->load()), 0, std::max(0, profileStore.size() - 1));
}

void OndasProcessor::useGenreProfile(const String& genre, const String& label, const String& key) {
    matchEngine.buildGenreProfile(genre, label, key);
}

void OndasProcessor::useFolderProfile(const File& folder, const String& label, const String& key) {
    matchEngine.buildProfile(folder, label, key);
}

void OndasProcessor::applyRuntimeProfile(const smart::Profile& p, const String& key) {
    const int idx = profileStore.setRuntime(p);
    const ScopedLock g(runtimeLock);
    runtimeKey = key;
    runtimeParam = smartProfile->load();
    runtimeProfileIndex = idx;
}

void OndasProcessor::clearRuntimeProfile() {
    const ScopedLock g(runtimeLock);
    runtimeProfileIndex = 0;
    runtimeKey.clear();
}

String OndasProcessor::runtimeProfileKey() const {
    const ScopedLock g(runtimeLock);
    return runtimeProfileIndex.load() > 0 ? runtimeKey : String();
}

String OndasProcessor::runtimeProfileName() const {
    smart::Profile p;
    return runtimeProfileIndex.load() > 0 && profileStore.runtime(p) ? String(p.name) : String();
}

void OndasProcessor::timerCallback() {
    {   // a folder profile is ready; a change of the profile list's choice (host automation) ends the runtime one
        smart::Profile p;
        String key;
        if (matchEngine.takeProfile(p, key)) applyRuntimeProfile(p, key);
        else if (runtimeProfileIndex.load() > 0 && smartProfile->load() != runtimeParam) clearRuntimeProfile();
    }
    if (param(params::kAutoGain)->load() > 0.5f) updateAutoGain();
    // learning stops by itself: after `limit` seconds of this pass (counted by the audio thread from the pass's start,
    // not from what the previous pass learnt)
    {   // a new pass also starts its count here, when no audio runs (the audio thread does it otherwise)
        const bool learning = smartLearn->load() > 0.5f;
        if (learning && !timerSawLearning) learnPassSamples = 0;
        timerSawLearning = learning;
    }
    if (const int limit = learnLimitSeconds.load(); limit > 0 && smartLearn->load() > 0.5f)
        if (learnPassSamples.load() >= static_cast<int64_t>(limit * currentRate())) setParam(params::kSmartLearn, 0.f);
    if (++displayTick >= 5) {   // twice a second
        displayTick = 0;
        publishDisplay();
    }
    linear.setLengthFactor(lengthFactor());
    const int want = wantedLatency();
    if (want != getLatencySamples()) {
        setLatencySamples(want);
        updateHostDisplay(ChangeDetails().withLatencyChanged(true));
    }
    // another instance's group view moved this one (or this view moved itself)
    using Action = group::Command::Action;
    for (const auto& c : smartEngine.takeGroupCommands()) {
        if (c.action == Action::Assign && c.group >= 0) {
            setParam(params::kGroupId, static_cast<float>(c.group));
            setParam(params::kGroupLayer, static_cast<float>(c.layer));
            setParam(params::kGroupOn, 1.f);
        } else if (c.action == Action::Leave) {
            setParam(params::kGroupOn, 0.f);
        } else if (c.action == Action::Learn) {   // the group's learning: observations only, the Smart switch stays as it is
            setParam(params::kSmartLearn, c.value ? 1.f : 0.f);
        } else if (c.action == Action::SetParam && state.getParameter(c.param) != nullptr) {
            setParam(c.param.c_str(), c.paramValue);   // edited from another instance's group overview
        }
    }
}

void OndasProcessor::setParam(const char* id, float plainValue) {
    if (auto* p = state.getParameter(id)) {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(plainValue));
        p->endChangeGesture();
    }
}

OndasProcessor::MatchBandsPlan OndasProcessor::planMatchBands(int maxBands) const {
    MatchBandsPlan plan;
    const auto v = matchEngine.view();
    const auto ok = [](const std::vector<double>& c) { return c.size() == static_cast<size_t>(match::kPoints); };
    if (!v.hasReference || !v.hasInput || !ok(v.curve[0]) || !ok(v.curve[1])) {
        plan.error = "No correction curve yet: learn the input and choose a target.";
        return plan;
    }
    for (int b = 0; b < kNumBands; ++b)
        if (!bands[static_cast<size_t>(b)].read().on) plan.free.push_back(b);
    if (plan.free.empty()) {
        plan.error = "No free band.";
        return plan;
    }
    double diff = 0.0;
    for (size_t i = 0; i < v.curve[0].size(); ++i) diff = std::max(diff, std::abs(v.curve[0][i] - v.curve[1][i]));
    const double sr = currentRate();
    struct Part { std::vector<double> curve; ChannelMode mode; };
    std::vector<Part> parts;
    if (v.midSide && diff > 0.25) {
        parts.push_back({v.curve[0], ChannelMode::Mid});
        parts.push_back({v.curve[1], ChannelMode::Side});
    } else {   // one curve for both channels (left and right curves averaged)
        std::vector<double> c(v.curve[0].size());
        for (size_t i = 0; i < c.size(); ++i) c[i] = v.midSide ? v.curve[0][i] : 0.5 * (v.curve[0][i] + v.curve[1][i]);
        parts.push_back({std::move(c), ChannelMode::Stereo});
    }
    const int budget = std::min(maxBands, static_cast<int>(plan.free.size()));
    StringArray report;
    for (size_t k = 0; k < parts.size(); ++k) {
        const int left = budget - static_cast<int>(plan.bands.size());
        const int share = k + 1 < parts.size() ? std::max(1, left / 2) : left;
        double rms = 0.0;
        const auto fitted = bandfit::bandsForCurve(parts[k].curve, sr, share, parts[k].mode, 20.0, 20000.0, &rms);
        plan.bands.insert(plan.bands.end(), fitted.begin(), fitted.end());
        const char* name = parts[k].mode == ChannelMode::Mid ? "Mid" : parts[k].mode == ChannelMode::Side ? "Side" : "stereo";
        report.add(String(fitted.size()) + " " + name + " band" + (fitted.size() == 1 ? "" : "s") + String::formatted(" (fit error %.2f dB RMS)", rms));
    }
    if (plan.bands.empty()) {
        plan.error = "The curve is flat: no band needed.";
        return plan;
    }
    // the fitted bands' response on the match grid, per channel (Mid / Side, or both the same)
    std::vector<double> freqs(match::kPoints), one(match::kPoints);
    for (int i = 0; i < match::kPoints; ++i) freqs[static_cast<size_t>(i)] = match::gridHz(i);
    for (auto& f : plan.fitted) f.assign(match::kPoints, 0.0);
    for (const auto& b : plan.bands) {
        Equalizer::bandMagnitudeDb(b, sr, freqs, one);
        for (int c = 0; c < 2; ++c)
            if (b.mode == ChannelMode::Stereo || static_cast<int>(b.mode) == c + 1)
                for (int i = 0; i < match::kPoints; ++i) plan.fitted[static_cast<size_t>(c)][static_cast<size_t>(i)] += one[static_cast<size_t>(i)];
    }
    plan.report = report.joinIntoString(", ");
    plan.ok = true;
    return plan;
}

String OndasProcessor::applyMatchBands(const MatchBandsPlan& plan) {
    if (!plan.ok) return plan.error;
    undoBands.clear();
    for (size_t k = 0; k < plan.bands.size() && k < plan.free.size(); ++k) {
        const auto& bp = plan.bands[k];
        const int b = plan.free[k];
        if (bands[static_cast<size_t>(b)].read().on) continue;   // taken since the plan was made
        using params::bandId;
        setParam(bandId(b, "type").toRawUTF8(), static_cast<float>(bp.type));
        setParam(bandId(b, "freq").toRawUTF8(), static_cast<float>(bp.freq));
        setParam(bandId(b, "gain").toRawUTF8(), static_cast<float>(bp.gainDb));
        setParam(bandId(b, "q").toRawUTF8(), static_cast<float>(bp.q));
        setParam(bandId(b, "mode").toRawUTF8(), static_cast<float>(bp.mode));
        setParam(bandId(b, "dyn").toRawUTF8(), 0.f);
        setParam(bandId(b, "on").toRawUTF8(), 1.f);
        undoBands.push_back(b);
    }
    undoSmartOn = smartOn->load() > 0.5f;
    setParam(params::kSmartOn, 0.f);
    return "Wrote " + plan.report + "; Smart turned off.";
}

String OndasProcessor::undoMatchBands() {
    if (undoBands.empty()) return {};
    for (int b : undoBands) setParam(params::bandId(b, "on").toRawUTF8(), 0.f);
    const auto n = undoBands.size();
    undoBands.clear();
    setParam(params::kSmartOn, undoSmartOn ? 1.f : 0.f);
    return "Removed the " + String(static_cast<int>(n)) + " bands written; Smart restored.";
}

bool OndasProcessor::keptOutOfSnapshots(const String& id) {
    return id == params::kSmartLearn || id == params::kGroupListen || id == params::kGroupOn || id == params::kGroupId
           || id == params::kGroupLayer;
}

OndasProcessor::Snapshot OndasProcessor::snapshot() const {
    Snapshot s;
    for (auto* p : getParameters()) s.push_back(p->getValue());
    return s;
}

void OndasProcessor::restore(const Snapshot& s) {
    const auto& ps = getParameters();
    for (int i = 0; i < ps.size() && i < static_cast<int>(s.size()); ++i) {
        auto* p = dynamic_cast<RangedAudioParameter*>(ps[i]);
        if (!p || keptOutOfSnapshots(p->getParameterID()) || std::abs(p->getValue() - s[static_cast<size_t>(i)]) < 1e-7f) continue;
        p->beginChangeGesture();
        p->setValueNotifyingHost(s[static_cast<size_t>(i)]);
        p->endChangeGesture();
    }
}

bool OndasProcessor::canUndo() const { return !undoStack.empty() && (undoStack.size() > 1 || undoStack.back() != snapshot()); }

void OndasProcessor::checkpoint() {
    auto s = snapshot();
    if (!undoStack.empty() && undoStack.back() == s) return;
    undoStack.push_back(std::move(s));
    if (undoStack.size() > 200) undoStack.erase(undoStack.begin());
    redoStack.clear();
}

bool OndasProcessor::undo() {
    const auto now = snapshot();
    while (!undoStack.empty() && undoStack.back() == now) undoStack.pop_back();   // checkpoints with no change after them
    if (undoStack.empty()) return false;
    redoStack.push_back(now);
    restore(undoStack.back());
    undoStack.pop_back();
    return true;
}

bool OndasProcessor::redo() {
    if (redoStack.empty()) return false;
    undoStack.push_back(snapshot());
    restore(redoStack.back());
    redoStack.pop_back();
    return true;
}

void OndasProcessor::selectAB(int slot) {
    slot = std::clamp(slot, 0, 1);
    if (slot == abCurrent) return;
    checkpoint();
    abSlots[static_cast<size_t>(abCurrent)] = snapshot();
    if (abSlots[static_cast<size_t>(slot)].empty()) abSlots[static_cast<size_t>(slot)] = abSlots[static_cast<size_t>(abCurrent)];
    abCurrent = slot;
    restore(abSlots[static_cast<size_t>(slot)]);
}

void OndasProcessor::copyABToOther() {
    checkpoint();
    abSlots[static_cast<size_t>(1 - abCurrent)] = snapshot();
}

File OndasProcessor::presetsFolder() { return ProfileStore::folder().getParentDirectory().getChildFile("presets"); }

bool OndasProcessor::saveBandPreset(const String& name) {
    auto* o = new DynamicObject();
    for (auto* p : getParameters())
        if (auto* r = dynamic_cast<RangedAudioParameter*>(p))
            if (r->getParameterID().matchesWildcard("b??_*", false) || r->getParameterID() == params::kOutput)
                o->setProperty(r->getParameterID(), r->convertFrom0to1(r->getValue()));
    auto* root = new DynamicObject();
    root->setProperty("name", name);
    root->setProperty("ondas_eq_preset", 1);
    root->setProperty("parameters", var(o));
    const auto file = presetsFolder().getChildFile(File::createLegalFileName(name) + ".json");
    file.getParentDirectory().createDirectory();
    return file.replaceWithText(JSON::toString(var(root)));
}

bool OndasProcessor::loadBandPreset(const File& file) {
    const auto json = JSON::parse(file);
    auto* values = json["parameters"].getDynamicObject();
    if (!values) return false;
    checkpoint();
    for (auto* p : getParameters())
        if (auto* r = dynamic_cast<RangedAudioParameter*>(p)) {
            const auto id = r->getParameterID();
            if (!(id.matchesWildcard("b??_*", false) || id == params::kOutput)) continue;
            // a band the preset does not name is switched off; other settings keep their value
            const var v = values->getProperty(id);
            const float plain = v.isVoid() ? (id.endsWith("_on") ? 0.f : r->convertFrom0to1(r->getValue())) : static_cast<float>(static_cast<double>(v));
            r->beginChangeGesture();
            r->setValueNotifyingHost(r->convertTo0to1(plain));
            r->endChangeGesture();
        }
    return true;
}

String OndasProcessor::matchToBands(int maxBands) { return applyMatchBands(planMatchBands(maxBands)); }

void OndasProcessor::releaseResources() {
    linear.release();
    smartEngine.release();
    matchEngine.release();
}

bool OndasProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    // the same set in and out, mono up to 7.1 (8 channels)
    const auto& out = layouts.getMainOutputChannelSet();
    if (out.isDisabled() || out.size() > kMaxChannels) return false;
    return out == layouts.getMainInputChannelSet();
}

void OndasProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    const int maxBlock = jmax(32, samplesPerBlock);
    slots = slotsFor(getChannelLayoutOfBus(false, 0));
    if (slots.empty()) slots = slotsFor(AudioChannelSet::stereo());
    const int numSlots = static_cast<int>(slots.size());
    for (int k = 0; k < numSlots; ++k) {
        auto& e = eq[static_cast<size_t>(k)];
        for (int b = 0; b < kNumBands; ++b) e.setBand(b, bands[static_cast<size_t>(b)].read());
        e.setOutputGainDb(output->load());
        e.prepare(sampleRate, maxBlock);
        dynEq[static_cast<size_t>(k)].prepare(sampleRate, maxBlock);
        midSide[static_cast<size_t>(k)].set(readMidSide());
        midSide[static_cast<size_t>(k)].reset();
    }
    mix.setSize(2, maxBlock);
    gainRamp.assign(static_cast<size_t>(maxBlock), 1.f);
    autoGain.reset(sampleRate, 0.3);
    autoGain.setCurrentAndTargetValue(Decibels::decibelsToGain(autoGainTarget.load()));
    smartEngine.prepare(sampleRate, maxBlock, numSlots);
    matchEngine.prepare(sampleRate, maxBlock, numSlots);
    linear.setLengthFactor(lengthFactor());
    linear.prepare(sampleRate, maxBlock, numSlots);
    {   // the dry ring holds the longest latency possible: the longest linear-phase EQ plus the longest matching filter
        const int longest = linearPhaseLatency(sampleRate, kLinearLengthFactors[2]) + match::kernelLength(8, sampleRate);
        dryRing.setSize(std::max(1, getTotalNumOutputChannels()), longest + maxBlock + 1);
        dryRing.clear();
        dryPos = 0;
        crossfade.setSize(std::max(1, getTotalNumOutputChannels()), maxBlock);
        preIn.setSize(std::max(1, getTotalNumOutputChannels()), maxBlock);
    }
    linearGain.reset(sampleRate, 0.02);
    linearGain.setCurrentAndTargetValue(Decibels::decibelsToGain(output->load()));
    wasLinear = linearPhase->load() > 0.5f;
    setLatencySamples(wantedLatency());
}

void OndasProcessor::processBlock(AudioBuffer<float>& buffer, MidiBuffer&) {
    ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    for (int c = getTotalNumInputChannels(); c < getTotalNumOutputChannels(); ++c) buffer.clear(c, 0, n);

    if (n > mix.getNumSamples()) {   // host broke its maximum block size: split
        for (int start = 0; start < n; start += mix.getNumSamples()) {
            AudioBuffer<float> part(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start,
                                    std::min(mix.getNumSamples(), n - start));
            MidiBuffer none;
            processBlock(part, none);
        }
        return;
    }
    writeDry(buffer, n);
    const int delay = getLatencySamples();
    const bool bypassed = bypass->load() > 0.5f;
    if (bypassed) {
        if (!wasBypassed) {   // into bypass: from the processed signal to the delayed dry one
            auto& dry = crossfade;
            dry.setSize(buffer.getNumChannels(), n, false, false, true);
            dry.clear();
            readDry(dry, n, delay);
            processActive(buffer);
            for (int c = 0; c < buffer.getNumChannels(); ++c) {
                buffer.applyGainRamp(c, 0, n, 1.f, 0.f);
                dry.applyGainRamp(c, 0, n, 0.f, 1.f);
                buffer.addFrom(c, 0, dry, c, 0, n);
            }
        } else {
            readDry(buffer, n, delay);
        }
        wasBypassed = true;
        return;
    }
    if (wasBypassed) {   // out of bypass: from the delayed dry signal to the processed one
        auto& dry = crossfade;
        dry.setSize(buffer.getNumChannels(), n, false, false, true);
        dry.clear();
        readDry(dry, n, delay);
        resetForResume();
        processActive(buffer);
        for (int c = 0; c < buffer.getNumChannels(); ++c) {
            buffer.applyGainRamp(c, 0, n, 0.f, 1.f);
            dry.applyGainRamp(c, 0, n, 1.f, 0.f);
            buffer.addFrom(c, 0, dry, c, 0, n);
        }
        return;
    }
    processActive(buffer);
}

void OndasProcessor::processBlockBypassed(AudioBuffer<float>& buffer, MidiBuffer&) {
    const int n = buffer.getNumSamples();
    for (int c = getTotalNumInputChannels(); c < getTotalNumOutputChannels(); ++c) buffer.clear(c, 0, n);
    for (int start = 0; start < n; start += std::max(1, mix.getNumSamples())) {
        const int m = std::min(std::max(1, mix.getNumSamples()), n - start);
        AudioBuffer<float> part(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, m);
        writeDry(part, m);
        readDry(part, m, getLatencySamples());
    }
    wasBypassed = true;
}

void OndasProcessor::resetForResume() {
    for (size_t k = 0; k < slots.size() && k < eq.size(); ++k) {
        eq[k].reset();
        dynEq[k].reset();
    }
    linear.reset();
    smartEngine.reset();
    matchEngine.reset();
    wasBypassed = false;
    wasLinear = linearPhase->load() > 0.5f;
}

void OndasProcessor::processActive(AudioBuffer<float>& buffer) {
    const int n = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    // listening (a band, or what the group takes): the input is kept for it
    const int listenBand = auditionBand.load();
    const bool groupListen = groupOn->load() > 0.5f && param(params::kGroupListen)->load() > 0.5f;
    if (listenBand >= 0 || groupListen) {
        preIn.setSize(numChannels, n, false, false, true);
        for (int c = 0; c < numChannels; ++c) preIn.copyFrom(c, 0, buffer, c, 0, n);
    }
    // slots of this buffer (a host may hand fewer channels than the layout)
    int numSlots = 0;
    for (const auto& s : slots) {
        if (s.ch0 >= numChannels || s.ch1 >= numChannels) break;
        ++numSlots;
    }
    if (numSlots == 0) return;
    const bool isLinear = linearPhase->load() > 0.5f;
    if (wasBypassed || isLinear != wasLinear) {   // resume / switch from a clean state, no stale filter memory
        for (int k = 0; k < numSlots; ++k) {
            eq[static_cast<size_t>(k)].reset();
            dynEq[static_cast<size_t>(k)].reset();
        }
        linear.reset();
        smartEngine.reset();
        matchEngine.reset();
        wasBypassed = false;
        wasLinear = isLinear;
    }
    auto* const* chans = buffer.getArrayOfWritePointers();
    const bool multi = numSlots > 1;
    auto slotL = [&](int k) { return chans[slots[static_cast<size_t>(k)].ch0]; };
    auto slotR = [&](int k) { const int c1 = slots[static_cast<size_t>(k)].ch1; return c1 >= 0 ? chans[c1] : nullptr; };
    // the analysis sees the stereo downmix of a multichannel bus, else the channels themselves
    auto analysis = [&](const float*& al, const float*& ar) {
        if (!multi) {
            al = slotL(0);
            ar = slotR(0);
            return;
        }
        downmix(std::vector<Slot>(slots.begin(), slots.begin() + numSlots), chans, n, mix.getWritePointer(0), mix.getWritePointer(1));
        al = mix.getReadPointer(0);
        ar = mix.getReadPointer(1);
    };
    const float *al = nullptr, *ar = nullptr;
    analysis(al, ar);
    preTap.push(al, ar, n);
    groupTap.push(al, ar, n);
    int64_t songSample = -1;   // the song position (frames of all tracks are paired by it)
    if (auto* ph = getPlayHead())
        if (const auto pos = ph->getPosition(); pos && pos->getIsPlaying())
            if (const auto t = pos->getTimeInSamples()) songSample = *t;
    {   // the length of the current learning pass
        const bool learning = smartLearn->load() > 0.5f;
        if (learning && !wasLearning) learnPassSamples = 0;
        if (learning) learnPassSamples += n;
        wasLearning = learning;
    }
    const bool liveModel = smartOn->load() > 0.5f && param(params::kMatchDynamic)->load() > 0.5f && param(params::kSmartTarget)->load() < 0.5f;
    if (smartLearn->load() > 0.5f || adaptiveWanted() || liveModel) smartEngine.push(al, ar, n, songSample, isNonRealtime());   // learning, or live (adaptive zones)
    if (groupOn->load() > 0.5f) smartEngine.pushActivity(al, ar, n);   // how much this track plays now (its group)

    std::array<BandParams, kNumBands> bp;
    for (int b = 0; b < kNumBands; ++b) bp[static_cast<size_t>(b)] = bands[static_cast<size_t>(b)].read();
    if (!isLinear) {
        for (int k = 0; k < numSlots; ++k) {
            auto& e = eq[static_cast<size_t>(k)];
            for (int b = 0; b < kNumBands; ++b) e.setBand(b, bp[static_cast<size_t>(b)]);
            e.setOutputGainDb(output->load());
            e.process(slotL(k), slotR(k), n);
            smartEngine.process(k, slotL(k), slotR(k), n);
            smartEngine.processGroupDynamics(k, slotL(k), slotR(k), n);
        }
    } else {
        // dynamics: each dynamic band's gain change around its static gain (already in the linear-phase filter)
        bool anyDynamic = false;
        auto dyn = bp;
        for (auto& p : dyn) {
            const bool dynamic = p.on && p.dynOn && p.rangeDb != 0.0 && p.type != BandType::LowCut && p.type != BandType::HighCut;
            p.on = dynamic;
            p.gainDb = 0.0;
            anyDynamic |= dynamic;
        }
        linearGain.setTargetValue(Decibels::decibelsToGain(output->load()));
        for (int i = 0; i < n; ++i) gainRamp[static_cast<size_t>(i)] = linearGain.getNextValue();
        for (int k = 0; k < numSlots; ++k) {
            float* l = slotL(k);
            float* r = slotR(k);
            linear.process(k, l, r, n);
            smartEngine.processGroupDynamics(k, l, r, n);   // minimum phase, as the band dynamics
            auto& d = dynEq[static_cast<size_t>(k)];
            for (int b = 0; b < kNumBands; ++b) d.setBand(b, dyn[static_cast<size_t>(b)]);
            if (anyDynamic) {
                d.setOutputGainDb(0.0);
                d.process(l, r, n);
            }
            FloatVectorOperations::multiply(l, gainRamp.data(), n);
            if (r) FloatVectorOperations::multiply(r, gainRamp.data(), n);
        }
    }
    // the matching stage measures (and corrects) what reaches it: after the bands and the smart filter
    if (smartLearn->load() > 0.5f || param(params::kMatchDynamic)->load() > 0.5f) {
        analysis(al, ar);
        matchEngine.push(al, ar, n, isNonRealtime());
    }
    const auto ms = readMidSide();
    autoGain.setTargetValue(Decibels::decibelsToGain(param(params::kAutoGain)->load() > 0.5f ? autoGainTarget.load() : 0.f));
    const bool gainMoves = autoGain.isSmoothing() || std::abs(autoGain.getCurrentValue() - 1.f) > 1e-6f;
    if (gainMoves)
        for (int i = 0; i < n; ++i) gainRamp[static_cast<size_t>(i)] = autoGain.getNextValue();
    for (int k = 0; k < numSlots; ++k) {
        float* l = slotL(k);
        float* r = slotR(k);
        matchEngine.process(k, l, r, n);
        midSide[static_cast<size_t>(k)].set(ms);
        midSide[static_cast<size_t>(k)].process(l, r, n);
        if (gainMoves) {
            FloatVectorOperations::multiply(l, gainRamp.data(), n);
            if (r) FloatVectorOperations::multiply(r, gainRamp.data(), n);
        }
    }
    if (listenBand >= 0 && listenBand < kNumBands) {   // one band alone, held on the EQ graph
        const auto b = bp[static_cast<size_t>(listenBand)];
        if (listenBand != auditioned) {
            audition->z.fill(0.0);
            auditioned = listenBand;
        }
        audition->design(b.type, b.freq, b.q, getSampleRate() > 0 ? getSampleRate() : 48000.0);
        for (int k = 0; k < numSlots; ++k) {
            const int c0 = slots[static_cast<size_t>(k)].ch0, c1 = slots[static_cast<size_t>(k)].ch1;
            float* l = buffer.getWritePointer(c0);
            float* r = c1 >= 0 ? buffer.getWritePointer(c1) : nullptr;
            const float* il = preIn.getReadPointer(c0);
            const float* ir = c1 >= 0 ? preIn.getReadPointer(c1) : nullptr;
            for (int i = 0; i < n; ++i) {
                if (!r || b.mode == ChannelMode::Stereo) {
                    l[i] = audition->tick(c0, il[i]);
                    if (r) r[i] = audition->tick(c1, ir[i]);
                } else {
                    const float m = 0.5f * (il[i] + ir[i]), sd = 0.5f * (il[i] - ir[i]);
                    const float y = audition->tick(c0, b.mode == ChannelMode::Mid ? m : sd);
                    l[i] = y;
                    r[i] = b.mode == ChannelMode::Mid ? y : -y;
                }
            }
        }
    } else {
        auditioned = -1;
        if (groupListen) {   // what this track gives up to its group
            bool ok = true;
            for (int k = 0; k < numSlots && ok; ++k) {
                const int c0 = slots[static_cast<size_t>(k)].ch0, c1 = slots[static_cast<size_t>(k)].ch1;
                buffer.copyFrom(c0, 0, preIn, c0, 0, n);
                if (c1 >= 0) buffer.copyFrom(c1, 0, preIn, c1, 0, n);
                ok = smartEngine.processListen(k, buffer.getWritePointer(c0), c1 >= 0 ? buffer.getWritePointer(c1) : nullptr, n);
            }
            if (!ok) buffer.clear();
        }
    }
    analysis(al, ar);
    postTap.push(al, ar, n);
}

AudioProcessorEditor* OndasProcessor::createEditor() { return new OndasEditor(*this); }

File OndasProcessor::editorDefaultsFile() {
    const auto xdg = SystemStats::getEnvironmentVariable("XDG_CONFIG_HOME", {});
    const File base = xdg.isNotEmpty() ? File(xdg) : File::getSpecialLocation(File::userHomeDirectory).getChildFile(".config");
    return base.getChildFile("OndasEQ/editor.json");
}

void OndasProcessor::getStateInformation(MemoryBlock& destData) {
    auto tree = state.copyState();
    tree.setProperty("version", 1, nullptr);
    if (editorWidth.load() > 0) {
        tree.setProperty("editor_width", editorWidth.load(), nullptr);
        tree.setProperty("editor_height", editorHeight.load(), nullptr);
    }
    tree.removeChild(tree.getChildWithName("SMART"), nullptr);
    auto smartTree = smartEngine.toState();
    // the profile list's choice as it is now (the engine's applied one can lag behind a change by its worker)
    if (profileStore.size() > 0)
        smartTree.setProperty("profile_id", String(profileStore.get(std::clamp(static_cast<int>(smartProfile->load()), 0, profileStore.size() - 1)).id),
                              nullptr);
    tree.appendChild(smartTree, nullptr);
    tree.removeProperty("runtime_profile", nullptr);
    if (smart::Profile p; runtimeProfileIndex.load() > 0 && profileStore.runtime(p)) {
        tree.setProperty("runtime_profile", JSON::toString(ProfileStore::toVar(p), true), nullptr);
        tree.setProperty("runtime_key", runtimeProfileKey(), nullptr);
    }
    tree.removeChild(tree.getChildWithName("MATCH"), nullptr);
    tree.appendChild(matchEngine.toState(), nullptr);
    tree.setProperty("learn_seconds", learnLimitSeconds.load(), nullptr);
    tree.setProperty("ab_current", abCurrent, nullptr);
    for (int k = 0; k < 2; ++k) {
        StringArray v;
        for (float x : abSlots[static_cast<size_t>(k)]) v.add(String(x, 6));
        tree.setProperty("ab_" + String(k), v.joinIntoString(" "), nullptr);
    }
    if (auto xml = tree.createXml()) copyXmlToBinary(*xml, destData);
}

void OndasProcessor::setStateInformation(const void* data, int sizeInBytes) {
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
        if (xml->hasTagName(state.state.getType())) {
            auto tree = ValueTree::fromXml(*xml);
            const auto smartTree = tree.getChildWithName("SMART");
            // the profile is saved by id: the list of user profiles may differ on this machine
            if (const int idx = profileStore.indexOf(smartTree["profile_id"].toString()); idx >= 0)
                tree.getChildWithProperty("id", params::kSmartProfile).setProperty("value", idx, nullptr);
            if (tree.hasProperty("editor_width")) setEditorSize(tree["editor_width"], tree["editor_height"]);
            state.replaceState(tree);
            clearRuntimeProfile();
            if (smart::Profile p; tree.hasProperty("runtime_profile") && ProfileStore::fromVar(JSON::parse(tree["runtime_profile"].toString()), p))
                applyRuntimeProfile(p, tree["runtime_key"].toString());
            smartEngine.fromState(smartTree);
            matchEngine.fromState(tree.getChildWithName("MATCH"));
            if (tree.hasProperty("learn_seconds")) learnLimitSeconds = static_cast<int>(tree["learn_seconds"]);
            abCurrent = std::clamp(static_cast<int>(tree.getProperty("ab_current", 0)), 0, 1);
            for (int k = 0; k < 2; ++k) {
                StringArray v;
                v.addTokens(tree["ab_" + String(k)].toString(), " ", {});
                auto& slot = abSlots[static_cast<size_t>(k)];
                slot.clear();
                if (v.size() == getParameters().size())
                    for (const auto& x : v) slot.push_back(x.getFloatValue());
            }
            undoStack.clear();
            redoStack.clear();
        }
}

} // namespace ondas

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ondas::OndasProcessor(); }
