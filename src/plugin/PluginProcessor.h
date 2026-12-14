// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>

#include "dsp/Equalizer.h"
#include "dsp/MidSide.h"
#include "plugin/Channels.h"
#include "plugin/LinearPhaseEngine.h"
#include "plugin/MatchEngine.h"
#include "plugin/SpectrumTap.h"
#include "plugin/Parameters.h"
#include "plugin/ProfileStore.h"
#include "plugin/SmartEngine.h"

namespace ondas {

class OndasProcessor final : public juce::AudioProcessor, private juce::Timer {
public:
    OndasProcessor();
    ~OndasProcessor() override;
    void releaseAll() {
        stopTimer();
        linear.release();   // the worker threads read the parameters
        smartEngine.release();
        matchEngine.release();
    }

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;   // host bypass: the dry signal, delayed
    using AudioProcessor::processBlock;
    // the plug-in's Bypass is the host's bypass (one switch, delay-compensated)
    juce::AudioProcessorParameter* getBypassParameter() const override { return state.getParameter(params::kBypass); }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Ondas EQ"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;
    void updateTrackProperties(const TrackProperties& properties) override;

    const ProfileStore profileStore;   // before `state`: the profile parameter lists its names
    juce::AudioProcessorValueTreeState state;

private:
    void timerCallback() override;   // message thread: reports latency changes, applies group commands
    void setParam(const char* id, float plainValue);
    std::array<BandParams, kNumBands> readBands() const;

    // one per channel slot (slot 0: the front pair, or the only channel(s))
    std::array<Equalizer, kMaxSlots> eq;
    std::array<Equalizer, kMaxSlots> dynEq;   // linear-phase mode: the dynamic part of the dynamic bands, after the FIR
    std::array<MidSideStage, kMaxSlots> midSide;
    std::vector<Slot> slots;
    juce::AudioBuffer<float> mix;      // stereo downmix for the analysis (multichannel buses)
    std::vector<float> gainRamp;       // per-sample gain shared by all channels
    SmartEngine smartEngine;
    MatchEngine matchEngine;
    LinearPhaseEngine linear;
    std::array<params::BandRefs, kNumBands> bands{};
    std::atomic<float>* output = nullptr;
    std::atomic<float>* bypass = nullptr;
    std::atomic<float>* linearPhase = nullptr;
    std::atomic<float>* msBalance = nullptr;
    std::atomic<float>* sidePan = nullptr;
    std::atomic<float>* msSolo = nullptr;
    MidSideSettings readMidSide() const;
    SmartEngine::Settings readSmart() const;
    [[nodiscard]] bool adaptiveWanted() const;   // Smart on, profile target, an adaptive track zone
    MatchEngine::Settings readMatch() const;
    std::atomic<float>* param(const char* id) const { return state.getRawParameterValue(id); }
    int wantedLatency() const;
    std::atomic<float>* smartOn = nullptr;
    std::atomic<float>* smartAmount = nullptr;
    std::atomic<float>* smartLearn = nullptr;
    std::atomic<float>* smartProfile = nullptr;
    std::array<params::WeightRefs, params::kNumWeights> weights{};
    std::atomic<float>* groupOn = nullptr;
    std::atomic<float>* groupId = nullptr;
    std::atomic<float>* groupLayer = nullptr;
    std::atomic<float>* groupImpact = nullptr;

public:
    SmartEngine& getSmart() { return smartEngine; }
    MatchEngine& getMatch() { return matchEngine; }
    // editor size: saved with the plug-in state (the project), and as the default for new instances
    [[nodiscard]] juce::Point<int> editorSize() const { return {editorWidth.load(), editorHeight.load()}; }
    void setEditorSize(int w, int h) {
        editorWidth = w;
        editorHeight = h;
    }
    static juce::File editorDefaultsFile();
    // the trained smart model's description, empty when none is installed
    [[nodiscard]] juce::String modelDescription() const { return smartModel ? juce::String(smartModel->description) : juce::String(); }
    [[nodiscard]] bool modelInUse() const;
    // message thread: writes the current match curve into free EQ bands (Mid and Side bands when matching in M/S
    // with different curves, else stereo bands) and turns matching off; returns a status line
    juce::String matchToBands(int maxBands = kNumBands);
    // the same in two steps: the bands it would write (with their response, to preview), then writing them; the last
    // writing can be undone (bands removed, Smart switched back)
    struct MatchBandsPlan {
        bool ok = false;
        juce::String error, report;
        std::vector<BandParams> bands;
        std::vector<int> free;                     // the free bands they go to, in order
        std::array<std::vector<double>, 2> fitted;  // their response (dB, match grid): Mid (or Left), Side (or Right)
    };
    [[nodiscard]] MatchBandsPlan planMatchBands(int maxBands = kNumBands) const;
    juce::String applyMatchBands(const MatchBandsPlan& plan);
    juce::String undoMatchBands();
    [[nodiscard]] bool canUndoMatchBands() const { return !undoBands.empty(); }
    // editor access (message thread)
    [[nodiscard]] BandParams bandParams(int band) const { return bands[static_cast<size_t>(band)].read(); }
    [[nodiscard]] double dynamicGainDb(int band) const {
        return linearPhase->load() > 0.5f ? dynEq[0].getDynamicGainDb(band) : eq[0].getDynamicGainDb(band);
    }
    [[nodiscard]] double autoGainDb() const { return autoGainTarget.load(); }
    // loudness change (dB) of a curve on pink noise, K-weighted (BS.1770); `dbAt(f)` the curve
    static double loudnessChangeDb(const std::function<double(double)>& dbAt);
    [[nodiscard]] double currentRate() const { return getSampleRate() > 0 ? getSampleRate() : 48000.0; }
    SpectrumTap preTap, postTap;   // analyser: input and output (Mid)
    SpectrumTap groupTap;          // input spectrum for the group overview (always on)
    const ProfileStore& getProfiles() const { return profileStore; }
    static constexpr double kMatchSafetyDb = 30.0;   // soft ceiling of the smart / matching correction
    // the EQ tab's view (0 Stereo, 1 Mid, 2 Side): kept while the plug-in runs, across editor openings
    std::atomic<int> eqView{0};
    // the band heard alone while its handle is held on the EQ graph (-1: none)
    std::atomic<int> auditionBand{-1};
    // learning stops by itself after this many seconds of input (0: when Learn is pressed again); saved with the project
    std::atomic<int> learnLimitSeconds{30};
    std::atomic<int64_t> learnPassSamples{0};   // samples heard in the current learning pass (audio thread)
    [[nodiscard]] double learnPassSeconds() const { return static_cast<double>(learnPassSamples.load()) / currentRate(); }

    // undo / redo of the plug-in's own settings (message thread): a checkpoint before each edit from the editor
    void checkpoint();
    bool undo();
    bool redo();
    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const { return !redoStack.empty(); }
    // A / B: two sets of settings, switched; the current one is kept in its slot
    void selectAB(int slot);
    void copyABToOther();   // the current settings into the other slot
    [[nodiscard]] int currentAB() const { return abCurrent; }
    // EQ presets: the bands and the output gain, as JSON files in the presets folder
    static juce::File presetsFolder();
    bool saveBandPreset(const juce::String& name);
    bool loadBandPreset(const juce::File& file);

    // a folder of analyses as the smart profile (built in the background, then used instead of the profile list's
    // choice until another profile is chosen); saved with the session
    void useFolderProfile(const juce::File& folder, const juce::String& label, const juce::String& key);
    void useGenreProfile(const juce::String& genre, const juce::String& label, const juce::String& key);
    void clearRuntimeProfile();
    [[nodiscard]] juce::String runtimeProfileKey() const;    // empty: the profile list's choice is used
    [[nodiscard]] juce::String runtimeProfileName() const;
    [[nodiscard]] int profileIndex() const;   // the profile in use (ProfileStore index, or the runtime profile's)

private:
    bool wasBypassed = false;
    bool wasLearning = false, timerSawLearning = false;
    using Snapshot = std::vector<float>;   // every parameter's normalised value, in getParameters() order
    [[nodiscard]] Snapshot snapshot() const;
    void restore(const Snapshot& s);
    [[nodiscard]] static bool keptOutOfSnapshots(const juce::String& id);   // learning, listening, group membership
    std::vector<Snapshot> undoStack, redoStack;
    std::array<Snapshot, 2> abSlots;
    int abCurrent = 0;
    std::vector<int> undoBands;   // written by the last applyMatchBands
    bool undoSmartOn = false;
    // the dry signal, always written: played back `latency` samples late while bypassed, so a bypassed track stays in
    // time with the others; switching cross-fades over one block
    juce::AudioBuffer<float> dryRing, crossfade, preIn;
    int auditioned = -1;
    struct Audition;
    std::unique_ptr<Audition> audition;
    int dryPos = 0;
    void writeDry(const juce::AudioBuffer<float>& buffer, int n);
    void readDry(juce::AudioBuffer<float>& out, int n, int delay) const;
    [[nodiscard]] int lengthFactor() const;
    void processActive(juce::AudioBuffer<float>& buffer);   // the whole chain on one block (within the maximum size)
    void resetForResume();
    bool wasLinear = false;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> linearGain{1.f};
    std::atomic<float> autoGainTarget{0.f};   // dB, set by the timer
    std::atomic<int> editorWidth{0}, editorHeight{0};   // 0 = not set
    std::atomic<int> runtimeProfileIndex{0};   // 0: none
    juce::CriticalSection runtimeLock;
    juce::String runtimeKey;
    float runtimeParam = -1.f;   // the profile list's value when the runtime profile came in (a change ends it)
    void applyRuntimeProfile(const smart::Profile& p, const juce::String& key);
    std::shared_ptr<const smart::Model> smartModel;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> autoGain{1.f};
    void updateAutoGain();
    void publishDisplay();   // the group overview's picture of this instance
    int displayTick = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OndasProcessor)
};

} // namespace ondas
