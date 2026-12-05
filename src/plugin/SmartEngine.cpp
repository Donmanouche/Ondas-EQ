// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/SmartEngine.h"

namespace ondas {
using namespace juce;

namespace {
int kernelLength(double sampleRate) {
    int n = 1024;
    while (n < 4096.0 * sampleRate / 48000.0) n *= 2;
    return n;
}
String curveToString(const smart::Curve& c) {
    StringArray s;
    for (double v : c) s.add(String(v, 3));
    return s.joinIntoString(" ");
}
bool curveFromString(const String& text, smart::Curve& c) {
    StringArray s;
    s.addTokens(text, " ", {});
    if (s.size() != smart::kGridSize) return false;
    for (int i = 0; i < smart::kGridSize; ++i) c[static_cast<size_t>(i)] = s[i].getDoubleValue();
    return true;
}
} // namespace

SmartEngine::SmartEngine(const ProfileStore& store, SettingsReader reader)
    : Thread("Ondas smart"), profiles(store), readSettings(std::move(reader)), ring(static_cast<size_t>(fifo.getTotalSize())) {}

SmartEngine::~SmartEngine() { stopThread(3000); }

void SmartEngine::prepare(double rate, int maxBlock, int slots) {
    stopThread(3000);
    sampleRate = rate;
    {
        std::lock_guard<std::mutex> g(lock);
        analyzer.setSampleRate(rate);
        live.setSampleRate(rate);
        liveFrames.clear();
        livePos = 0;
        liveValid = false;
    }
    fifo.reset();
    convolution.prepare(rate, maxBlock, slots);
    listenConv.prepare(rate, maxBlock, slots);
    listenActive = false;
    listenDesigned = false;
    activityMeter.prepare(rate);
    dynEq.clear();
    for (int k = 0; k < std::max(1, slots); ++k) {
        dynEq.push_back(std::make_unique<Equalizer>());
        dynEq.back()->prepare(rate, maxBlock);
    }
    dynBands = {};
    dynCurrent = 0;
    dynCut = {};
    dynSources.clear();
    dynPlan = {};
    dirty = true;
    updateKernel();
    startThread(Priority::low);
}

void SmartEngine::release() { stopThread(3000); }

void SmartEngine::push(const float* left, const float* right, int n, int64_t hostSample, bool waitForRoom) {
    // Mid of the input; dropped when the worker is late (analysis only), except while rendering offline
    for (int t = 0; waitForRoom && fifo.getFreeSpace() < n && t < 4000; ++t) Thread::sleep(1);
    const auto scope = fifo.write(n);
    auto copy = [&](int start, int size, int offset) {
        for (int i = 0; i < size; ++i) {
            const int k = offset + i;
            ring[static_cast<size_t>(start + i)] = right ? 0.5f * (left[k] + right[k]) : left[k];
        }
    };
    if (scope.blockSize1 > 0) copy(scope.startIndex1, scope.blockSize1, 0);
    if (scope.blockSize2 > 0) copy(scope.startIndex2, scope.blockSize2, scope.blockSize1);
    const int64_t before = pushedSamples.fetch_add(scope.blockSize1 + scope.blockSize2);
    pushedAtMs.store(static_cast<double>(Time::currentTimeMillis()));
    hostOffset.store(hostSample >= 0 ? hostSample - before : kNoHost);
}

double SmartEngine::wallTimeOfSample(int64_t sample) const {   // worker thread
    // the song position when the transport plays (1e9 ms added: positive, and far from wall-clock times), else the
    // wall clock; the leader pairs the tracks' frames by these times
    if (const int64_t off = hostOffset.load(); off != kNoHost)
        return 1.0e9 + static_cast<double>(sample + off) / sampleRate * 1000.0;
    const double at = pushedAtMs.load();
    if (at <= 0.0) return 0.0;
    return at - static_cast<double>(pushedSamples.load() - sample) / sampleRate * 1000.0;
}

void SmartEngine::process(int slot, float* left, float* right, int n) {
    if (!active.load()) return;
    convolution.process(slot, left, right, n);
}

bool SmartEngine::processListen(int slot, float* left, float* right, int n) {
    if (!listenActive.load()) return false;
    listenConv.process(slot, left, right, n);
    return true;
}

void SmartEngine::updateListen(const Settings& s) {
    if (!s.groupListen || !s.groupOn) {
        listenActive = false;
        listenDesigned = false;
        return;
    }
    const auto cut = smart::applyGroupWeights(groupCurve(), s.weights.data(), static_cast<int>(s.weights.size()));
    bool same = listenDesigned;
    for (size_t i = 0; i < cut.size() && same; ++i) same = std::abs(cut[i] - listenCut[i]) < 0.05;
    if (same) return;
    // what the cut removes: 1 - its gain (no cut: silence, -60 dB)
    smart::Curve removed{};
    for (size_t i = 0; i < cut.size(); ++i) removed[i] = 20.0 * std::log10(std::max(1.0 - std::pow(10.0, cut[i] / 20.0), 1e-3));
    const auto h = smart::minimumPhaseKernel(removed, sampleRate, kernelLength(sampleRate));
    AudioBuffer<float> ir(1, static_cast<int>(h.size()));
    ir.copyFrom(0, 0, h.data(), static_cast<int>(h.size()));
    listenConv.load(ir, false);
    listenCut = cut;
    listenDesigned = true;
    listenActive = true;
}

smart::Curve SmartEngine::correctionCurve() const {
    std::lock_guard<std::mutex> g(lock);
    return hasCorrection ? correction : smart::Curve{};
}

smart::Curve SmartEngine::groupCurve() const {
    std::lock_guard<std::mutex> g(lock);
    return groupResp;
}

void SmartEngine::setEqCurve(const smart::Curve& db) {
    std::lock_guard<std::mutex> g(lock);
    eqCurve = db;
}

void SmartEngine::setTrackName(const std::string& name) {
    std::lock_guard<std::mutex> g(lock);
    trackName = name;
}

smart::Curve SmartEngine::displayCurve() const {
    auto s = readSettings();
    smart::Curve c = s.correction ? smart::applyWeights(correctionCurve(), s.weights.data(), static_cast<int>(s.weights.size()))
                                  : smart::Curve{};
    const smart::Curve gr = s.groupOn ? smart::applyGroupWeights(groupCurve(), s.weights.data(), static_cast<int>(s.weights.size()))
                                      : smart::Curve{};
    // the group cut does not depend on the Smart switch nor its Amount (its own control is the Impact)
    for (size_t i = 0; i < c.size(); ++i) c[i] = (s.on ? c[i] * s.amount / 100.0 : 0.0) + gr[i];
    return c;
}

smart::Curve SmartEngine::groupCutCurve() const {
    const auto s = readSettings();
    smart::Curve c{};
    if (!s.groupOn) return c;
    return smart::applyGroupWeights(groupCurve(), s.weights.data(), static_cast<int>(s.weights.size()));
}

smart::Curve SmartEngine::appliedCurve() const {
    const auto s = readSettings();
    smart::Curve c = s.correction ? smart::applyWeights(correctionCurve(), s.weights.data(), static_cast<int>(s.weights.size()))
                                  : smart::Curve{};
    // a dynamic group cut is applied by its own bands (processGroupDynamics), not in this static filter
    const smart::Curve gr = s.groupOn && !s.groupDynamic
                                ? smart::applyGroupWeights(groupCurve(), s.weights.data(), static_cast<int>(s.weights.size()))
                                : smart::Curve{};
    for (size_t i = 0; i < c.size(); ++i) c[i] = (s.on ? c[i] * s.amount / 100.0 : 0.0) + gr[i];
    return c;
}

bool SmartEngine::liveSpectrum(smart::Curve& power) const {
    std::lock_guard<std::mutex> g(lock);
    if (!liveValid) return false;
    power = liveMean;
    return true;
}

void SmartEngine::updateModel(int profile) {
    modelProfile = profile;
    if (model && learntStats.valid) modelCorr = model->correction(learntStats, profiles.get(profile));
}

bool SmartEngine::modelCorrection(smart::Curve& out, bool live) const {
    std::lock_guard<std::mutex> g(lock);
    if (live) {
        if (!model || !liveModelValid) return false;
        out = liveModelCorr;
        return true;
    }
    if (!model || !learntStats.valid || modelProfile < 0) return false;
    out = modelCorr;
    return true;
}

double SmartEngine::learntSeconds() const {
    std::lock_guard<std::mutex> g(lock);
    return seconds;
}

void SmartEngine::clear() {
    std::lock_guard<std::mutex> g(lock);
    analyzer.reset();
    observation.reset();
    observationDirty = true;
    hasCorrection = false;
    seconds = 0;
    dirty = true;
}

void SmartEngine::updateKernel() {
    const auto c = appliedCurve();
    bool flat = true;
    for (double v : c) flat &= std::abs(v) < 1e-3;
    if (flat) {
        active = false;
        return;
    }
    auto h = smart::minimumPhaseKernel(c, sampleRate, kernelLength(sampleRate));
    AudioBuffer<float> ir(1, static_cast<int>(h.size()));
    ir.copyFrom(0, 0, h.data(), static_cast<int>(h.size()));
    convolution.load(ir, false);
    active = true;
}

void SmartEngine::run() {
    std::vector<float> chunk(8192);
    auto lastUpdate = Time::getMillisecondCounter();
    while (!threadShouldExit()) {
        const auto s = readSettings();
        if (s.learning && !applied.learning) {   // a new learning pass starts from scratch
            std::lock_guard<std::mutex> g(lock);
            analyzer.reset();
            analyzerStart = consumedSamples;
            learntFrames.clear();
            learntStats = {};
            modelProfile = -1;
            observation.reset();
            observationDirty = true;
            seconds = 0;
        }
        // drain the FIFO into the analyzer while learning; what was pushed before the learning stopped still belongs to it
        const bool learningPass = s.learning || applied.learning;
        int got = 0;
        while (fifo.getNumReady() > 0) {
            const int n = std::min(fifo.getNumReady(), static_cast<int>(chunk.size()));
            const auto scope = fifo.read(n);
            if (scope.blockSize1 > 0) std::copy_n(ring.begin() + scope.startIndex1, scope.blockSize1, chunk.begin());
            if (scope.blockSize2 > 0) std::copy_n(ring.begin() + scope.startIndex2, scope.blockSize2, chunk.begin() + scope.blockSize1);
            if (s.adaptive || s.liveModel) {   // live spectrum: mean band power of the last 256 frames
                std::lock_guard<std::mutex> g(lock);
                live.push(chunk.data(), n);
                std::vector<smart::Curve> fr;
                live.drainFrames(fr);
                for (const auto& f : fr) {
                    if (liveFrames.size() < 256) liveFrames.push_back(f);
                    else liveFrames[livePos] = f;
                    livePos = (livePos + 1) % 256;
                }
                if (!fr.empty()) {
                    liveMean.fill(0.0);
                    for (const auto& f : liveFrames)
                        for (size_t i = 0; i < f.size(); ++i) liveMean[i] += f[i] / static_cast<double>(liveFrames.size());
                    liveValid = true;
                }
            }
            if (learningPass) {
                std::lock_guard<std::mutex> g(lock);
                analyzer.push(chunk.data(), n);
                frames.clear();
                analyzer.drainFrames(frames);
                // each frame dated at the middle of its window: the leader pairs the tracks' frames by these times
                const long last = analyzer.frameCount();
                for (size_t k = 0; k < frames.size(); ++k) {
                    const long index = last - static_cast<long>(frames.size()) + static_cast<long>(k);   // 0-based
                    const int64_t centre = analyzerStart + static_cast<int64_t>(index) * smart::Analyzer::kHop + smart::Analyzer::kFft / 2;
                    observation.push(frames[k], wallTimeOfSample(centre));
                }
                if (learntFrames.size() + frames.size() <= 8192) learntFrames.insert(learntFrames.end(), frames.begin(), frames.end());
                observationDirty |= !frames.empty();
            }
            got += n;
            consumedSamples += n;
        }
        const auto now = Time::getMillisecondCounter();
        bool changed = !(s == applied);
        // twice a second while learning, and once more when it stops (a short pass, an offline render, ends between two)
        if ((s.learning && now - lastUpdate > 500) || (!s.learning && applied.learning)) {
            std::lock_guard<std::mutex> g(lock);
            if (analyzer.hasData()) {
                spectrum = analyzer.spectrumDb();
                seconds = analyzer.seconds();
                correction = smart::correction(profiles.get(s.profile), spectrum);
                hasCorrection = true;
                changed = true;
                learntStats = smart::frameStats(learntFrames);
                updateModel(s.profile);
            }
            lastUpdate = now;
        }
        if (s.profile != modelProfile) {
            std::lock_guard<std::mutex> g(lock);
            updateModel(s.profile);
        }
        if (s.profile != appliedProfileForCorrection) {   // a new profile re-derives from the stored spectrum
            std::lock_guard<std::mutex> g(lock);
            if (hasCorrection) correction = smart::correction(profiles.get(s.profile), spectrum);
            appliedProfileForCorrection = s.profile;
            changed = true;
        }
        if (s.liveModel && model && now - lastLiveModel > 200) {   // dynamic matching: the model on the last seconds
            std::lock_guard<std::mutex> g(lock);
            const size_t want = std::clamp(static_cast<size_t>(s.liveSeconds * sampleRate / smart::Analyzer::kHop + 0.5), size_t{8}, size_t{256});
            const size_t have = std::min(want, liveFrames.size());
            if (have >= 8) {
                std::vector<smart::Curve> recent;   // the newest `have` frames (their order does not matter to the statistics)
                for (size_t k = 0; k < have; ++k) recent.push_back(liveFrames[(livePos + liveFrames.size() - 1 - k) % liveFrames.size()]);
                liveModelCorr = model->correction(smart::frameStats(recent), profiles.get(s.profile));
                for (auto& v : liveModelCorr) v = std::round(v * 100.0) / 100.0;   // 0.01 dB steps: no redesign for noise
                liveModelValid = true;
            }
            lastLiveModel = now;
        } else if (!s.liveModel) {
            liveModelValid = false;
        }
        updateGroup(s, changed);
        updateGroupDynamics(s);
        updateListen(s);
        if (changed || dirty.exchange(false)) {
            applied = s;
            updateKernel();
        }
        wait(got > 0 ? 20 : 50);
    }
}

void SmartEngine::processGroupDynamics(int slot, float* left, float* right, int n) {
    if (slot < 0 || slot >= static_cast<int>(dynEq.size())) return;
    const auto& b = dynBands[static_cast<size_t>(dynCurrent.load())];
    auto& e = *dynEq[static_cast<size_t>(slot)];
    if (b.count == 0) return;
    for (int k = 0; k < static_cast<int>(b.bands.size()); ++k) {
        BandParams p = k < b.count ? b.bands[static_cast<size_t>(k)] : BandParams{};
        if (k >= b.count) p.on = false;
        e.setBand(k, p);
    }
    e.process(left, right, n);
}

void SmartEngine::updateGroupDynamics(const Settings& s) {   // worker thread
    // this track's activity, for the tracks that make room for it
    const auto nowMs = Time::getMillisecondCounter();
    const double dt = lastActivityMs ? (nowMs - lastActivityMs) / 1000.0 : 0.0;
    lastActivityMs = nowMs;
    const auto act = activityTracker.update(activityMeter.levelsDb(), dt);
    if (s.groupOn) link.setActivity(act);

    // this track's cut as bands, refitted when the cut or its sources change
    const bool want = s.groupOn && s.groupDynamic;
    smart::Curve cut{};
    std::vector<group::CutSource> sources;
    if (want) {
        const auto gr = smart::applyGroupWeights(groupCurve(), s.weights.data(), static_cast<int>(s.weights.size()));
        cut = gr;
        sources = link.sources();
    }
    bool refit = sources.size() != dynSources.size();
    for (size_t i = 0; i < cut.size() && !refit; ++i) refit = std::abs(cut[i] - dynCut[i]) > 0.1;
    for (size_t k = 0; k < sources.size() && !refit; ++k) {
        refit = sources[k].track != dynSources[k].track;
        for (size_t i = 0; i < sources[k].share.size() && !refit; ++i) refit = std::abs(sources[k].share[i] - dynSources[k].share[i]) > 0.05;
    }
    if (refit) {
        dynCut = cut;
        dynSources = sources;
        dynPlan = want ? group::planDynamicCut(cut, sources, sampleRate) : group::DynamicCutPlan{};
        dynFactors.assign(dynPlan.bands.size(), 1.f);
    }
    // each band follows the activity of the tracks it makes room for: deepens fast, lets go more slowly
    const auto target = group::dynamicFactors(dynPlan, [this](const group::Uuid& u) { return link.activityOf(u); });
    for (size_t k = 0; k < dynFactors.size() && k < target.size(); ++k)
        dynFactors[k] += (target[k] > dynFactors[k] ? 0.7f : 0.25f) * (target[k] - dynFactors[k]);
    auto& next = dynBands[static_cast<size_t>(1 - dynCurrent.load())];
    next.count = static_cast<int>(std::min<size_t>(dynPlan.bands.size(), next.bands.size()));
    for (int k = 0; k < next.count; ++k) {
        next.bands[static_cast<size_t>(k)] = dynPlan.bands[static_cast<size_t>(k)].params;
        next.bands[static_cast<size_t>(k)].gainDb *= dynFactors[static_cast<size_t>(k)];
    }
    dynCurrent = 1 - dynCurrent.load();
}

void SmartEngine::updateGroup(const Settings& s, bool& changed) {
    std::string name;
    group::Observation obs;
    bool sendObservation = false;
    // the group hears the track as it leaves the static EQ and the smart correction (not the group cut itself)
    smart::Curve heard = s.on && s.correction
                             ? smart::applyWeights(correctionCurve(), s.weights.data(), static_cast<int>(s.weights.size()))
                             : smart::Curve{};
    {
        std::lock_guard<std::mutex> g(lock);
        name = trackName;
        double moved = 0;
        for (size_t i = 0; i < heard.size(); ++i) {
            heard[i] = (s.on ? heard[i] * s.amount / 100.0 : 0.0) + eqCurve[i];
            moved = std::max(moved, std::abs(heard[i] - heardSent[i]));
        }
        if (moved > 0.25) observationDirty = true;   // the EQ or the smart curve changed: tell the leader
        const auto now = Time::getMillisecondCounter();
        if (observationDirty && now - lastObservationSent >= 1000) {   // the leader hears from us once a second
            obs = observation.frames() > 0 ? observation.snapshot()
                                           : (hasCorrection ? group::observationFromSpectrum(spectrum) : group::Observation{});
            group::applyGainDb(obs, heard);
            heardSent = heard;
            observationDirty = false;
            lastObservationSent = now;
            sendObservation = true;
        }
    }
    link.setLocal(s.groupOn ? s.group : -1, static_cast<unmask::Layer>(std::clamp(s.layer, 0, 2)), name);
    link.setLearning(s.learning);
    if (sendObservation) link.setObservation(std::move(obs));

    smart::Curve resp{};
    if (s.groupOn)
        if (const auto r = link.response()) {
            // the leader sends full-impact responses; the group's depth scales them (at most a 24 dB cut)
            const double k = unmask::impactFactor(s.impact) * std::clamp(s.depth, 0.0, 200.0) / 100.0;
            for (size_t i = 0; i < resp.size(); ++i) resp[i] = std::max(-24.0, k * (*r)[i]);
        }
    const auto m = link.members();
    peerCount = std::max(0, static_cast<int>(m.size()) - 1);
    leader = link.isLeader();
    std::lock_guard<std::mutex> g(lock);
    double diff = 0;
    for (size_t i = 0; i < resp.size(); ++i) diff = std::max(diff, std::abs(resp[i] - groupResp[i]));
    if (diff > 0.05) {
        groupResp = resp;
        changed = true;
    }
}

ValueTree SmartEngine::toState() const {
    std::lock_guard<std::mutex> g(lock);
    ValueTree t("SMART");
    if (hasCorrection) {
        t.setProperty("spectrum", curveToString(spectrum), nullptr);
        t.setProperty("correction", curveToString(correction), nullptr);
        t.setProperty("seconds", seconds, nullptr);
    }
    if (learntStats.valid) {   // what the trained model needs of the learnt track
        t.setProperty("stats_mean", curveToString(learntStats.mean), nullptr);
        t.setProperty("stats_std", curveToString(learntStats.std), nullptr);
        t.setProperty("stats_p10", curveToString(learntStats.p10), nullptr);
        t.setProperty("stats_p90", curveToString(learntStats.p90), nullptr);
    }
    t.setProperty("profile_id", String(profiles.get(applied.profile).id), nullptr);
    return t;
}

void SmartEngine::fromState(const ValueTree& t) {
    std::lock_guard<std::mutex> g(lock);
    hasCorrection = curveFromString(t["spectrum"].toString(), spectrum) && curveFromString(t["correction"].toString(), correction);
    seconds = t["seconds"];
    learntFrames.clear();
    learntStats = {};
    learntStats.valid = curveFromString(t["stats_mean"].toString(), learntStats.mean) && curveFromString(t["stats_std"].toString(), learntStats.std)
                        && curveFromString(t["stats_p10"].toString(), learntStats.p10) && curveFromString(t["stats_p90"].toString(), learntStats.p90);
    modelProfile = -1;
    appliedProfileForCorrection = -1;   // re-derived for the current profile by the worker
    observation.reset();                // the group gets the restored long-term spectrum
    observationDirty = true;
    dirty = true;
}

} // namespace ondas
