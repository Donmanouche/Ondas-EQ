// Ondas EQ — smart filter runtime: while learning, the Mid signal goes through a FIFO to a worker thread that
// analyses it and updates the correction curve; the applied curve (correction x amount) runs as a minimum-phase
// kernel in JUCE's zero-latency convolution, or inside the linear-phase kernels.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <climits>

#include "plugin/SlotConvolution.h"

#include <juce_data_structures/juce_data_structures.h>
#include <juce_dsp/juce_dsp.h>

#include <mutex>

#include "dsp/Smart.h"
#include "dsp/SmartModel.h"
#include "group/GroupLink.h"
#include "group/Dynamic.h"
#include "plugin/ProfileStore.h"

namespace ondas {

class SmartEngine : private juce::Thread {
public:
    struct Settings {
        bool on = false, learning = false;
        bool correction = true;   // false: only the group response (the profile target runs in the matching stage)
        bool adaptive = false;    // an adaptive zone is active: keep a live spectrum of the input
        // dynamic matching toward the trained model: the model also runs on the last liveSeconds of the input
        bool liveModel = false;
        double liveSeconds = 3.0;
        int profile = 0;
        double amount = 100.0;  // overall scale of the applied curve (%)
        std::array<smart::Weight, 2> weights{};
        bool groupOn = false;
        int group = 0;
        int layer = 1;
        double impact = 100.0;
        double depth = 100.0;       // the group's depth: scales every member's cut (set on all of them by the view)
        bool groupListen = false;   // play what this track gives up to the group instead of the track
        bool groupDynamic = true;   // the group cut follows the protected tracks' activity (else it stays in place)
        bool operator==(const Settings&) const = default;
    };
    using SettingsReader = std::function<Settings()>;   // thread-safe (atomics)

    SmartEngine(const ProfileStore& store, SettingsReader reader);
    ~SmartEngine() override;

    void prepare(double sampleRate, int maxBlock, int slots = 1);
    void release();
    void reset() { convolution.reset(); }

    // audio thread
    // analysis input (while learning); hostSample: the host's song position of the block's first sample, -1 when
    // the transport is stopped or unknown
    void push(const float* left, const float* right, int n, int64_t hostSample = -1, bool waitForRoom = false);
    void process(int slot, float* left, float* right, int n);   // minimum-phase application
    void pushActivity(const float* left, const float* right, int n) { activityMeter.process(left, right, n); }
    void processGroupDynamics(int slot, float* left, float* right, int n);   // the dynamic group cut (IIR bands)
    // listening to the cut: the input through |1 - cut| (what the group cut removes, at its deepest); false until the
    // worker has designed it
    bool processListen(int slot, float* left, float* right, int n);

    // any thread
    [[nodiscard]] smart::Curve appliedCurve() const;           // dB, correction x amount (0 when off / empty); the
                                                               // static group cut included unless it is dynamic
    [[nodiscard]] smart::Curve displayCurve() const;           // the same with the group cut always (at its deepest)
    [[nodiscard]] smart::Curve groupCutCurve() const;          // only the group cut in it (dB, <= 0, as applied)
    [[nodiscard]] smart::Curve correctionCurve() const;
    // the static EQ's response on the grid (dB): the group hears this track through it and the smart correction
    void setEqCurve(const smart::Curve& db);
    [[nodiscard]] smart::Curve groupCurve() const;   // dB, this track's response to its group (<= 0)
    [[nodiscard]] int groupPeerCount() const { return peerCount.load(); }
    [[nodiscard]] bool isGroupLeader() const { return leader.load(); }
    [[nodiscard]] std::vector<group::MemberInfo> groupMembers() const { return link.members(); }
    [[nodiscard]] std::vector<group::MemberInfo> groupInstances() const { return link.instances(); }
    [[nodiscard]] group::Uuid instanceId() const { return link.uuid(); }
    void sendGroupCommand(const group::Command& c) { link.sendCommand(c); }
    void setGroupDisplay(group::Display d) { link.setDisplay(std::move(d)); }
    [[nodiscard]] std::vector<group::Command> takeGroupCommands() { return link.takeCommands(); }
    void setTrackName(const std::string& name);
    [[nodiscard]] double learntSeconds() const;
    // the trained model (null: none) and its correction for the learnt track and the current profile
    void setModel(std::shared_ptr<const smart::Model> m) {
        std::lock_guard<std::mutex> g(lock);
        model = std::move(m);
        modelProfile = -1;
    }
    // the model's correction: of the learnt input, or (live) of the last seconds of the input (dynamic matching)
    bool modelCorrection(smart::Curve& out, bool live = false) const;
    // live band power (linear, mean of the last 256 frames, about 24 s); false until a frame has been heard
    bool liveSpectrum(smart::Curve& power) const;
    [[nodiscard]] bool isActive() const { return active.load(); }

    // state (message thread)
    juce::ValueTree toState() const;
    void fromState(const juce::ValueTree& tree);
    void clear();

private:
    void run() override;
    void updateKernel();

    const ProfileStore& profiles;
    SettingsReader readSettings;
    SlotConvolution convolution;
    SlotConvolution listenConv;
    std::atomic<bool> listenActive{false};
    smart::Curve listenCut{};
    bool listenDesigned = false;
    void updateListen(const Settings& s);   // worker
    juce::AbstractFifo fifo{1 << 17};
    std::vector<float> ring;
    double sampleRate = 48000.0;

    mutable std::mutex lock;   // never taken on the audio thread
    smart::Analyzer analyzer;
    std::vector<smart::Curve> learntFrames;   // every frame of the learning pass (statistics for the model)
    smart::FrameStats learntStats;
    std::shared_ptr<const smart::Model> model;
    smart::Curve modelCorr{};
    int modelProfile = -1;                     // profile the model correction is for (-1: to compute)
    void updateModel(int profile);             // lock held
    smart::Analyzer live;                 // adaptive zones: always listening while they are active
    std::vector<smart::Curve> liveFrames; // ring of the last 256 frames
    size_t livePos = 0;
    smart::Curve liveMean{};
    bool liveValid = false;
    smart::Curve liveModelCorr{};      // the model on the last liveSeconds of frames (dynamic matching)
    bool liveModelValid = false;
    uint32_t lastLiveModel = 0;
    smart::Curve spectrum{}, correction{};
    bool hasCorrection = false;
    double seconds = 0.0;
    Settings applied{};
    int appliedProfileForCorrection = -1;
    std::atomic<bool> active{false}, dirty{true};
    // when the audio was played, for the observation's frame times: samples written by the audio thread and the wall
    // clock (ms since the epoch) at the last write; samples read by the worker and where the analyzer started
    std::atomic<int64_t> pushedSamples{0};
    std::atomic<double> pushedAtMs{0.0};
    // song position minus pushedSamples at the last block (all tracks share the song position, whenever the host
    // processes them); kNoHost when the transport was stopped
    static constexpr int64_t kNoHost = INT64_MIN;
    std::atomic<int64_t> hostOffset{kNoHost};
    int64_t consumedSamples = 0, analyzerStart = 0;
    [[nodiscard]] double wallTimeOfSample(int64_t sample) const;
    group::GroupLink link;
    smart::Curve groupResp{};
    std::string trackName;
    std::atomic<int> peerCount{0};
    std::atomic<bool> leader{false};
    group::ObservationBuilder observation;   // last analysed frames, for the group leader
    // dynamic group cut: activity of this track (sent to the group), the plan of this track's cut (worker), the bands
    // the audio thread applies (double buffer, flipped by the worker)
    group::ActivityMeter activityMeter;
    group::ActivityTracker activityTracker;
    juce::uint32 lastActivityMs = 0;
    group::DynamicCutPlan dynPlan;
    std::vector<group::CutSource> dynSources;
    smart::Curve dynCut{};
    std::vector<float> dynFactors;
    struct DynBands {
        int count = 0;
        std::array<BandParams, 8> bands{};
    };
    std::array<DynBands, 2> dynBands{};
    std::atomic<int> dynCurrent{0};
    std::vector<std::unique_ptr<Equalizer>> dynEq;   // per slot
    void updateGroupDynamics(const Settings& s);   // worker
    std::vector<smart::Curve> frames;
    bool observationDirty = true;
    smart::Curve eqCurve{}, heardSent{};   // EQ response; the EQ + smart response the last observation was sent through
    uint32_t lastObservationSent = 0;
    void updateGroup(const Settings& s, bool& changed);
};

} // namespace ondas
