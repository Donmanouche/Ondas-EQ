// Ondas EQ — EQ matching runtime. References (audio files, imported analysis files) and the input analysis
// (learnt live, or from a file) give one curve per channel (Mid/Side or Left/Right), applied by a stereo FIR in
// JUCE's convolution: minimum phase (no latency) or linear phase (latency = half the kernel). Dynamic mode
// follows the input with a short-term analysis and refreshes the curve five times a second.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "plugin/ReferenceLibrary.h"
#include "plugin/SlotConvolution.h"

#include <juce_data_structures/juce_data_structures.h>
#include <juce_dsp/juce_dsp.h>

#include <mutex>

#include "dsp/Match.h"

namespace ondas {

class MatchEngine : private juce::Thread {
public:
    struct Settings {
        bool on = false, learn = false, dynamic = false, midSide = true, minimumPhase = true;
        double dynamicSeconds = 3.0;
        match::Settings curve;
        // target: a profile (band power on the profile grid) instead of the references
        bool profileTarget = false;
        smart::Curve profile{};
        // zones weighting the correction (track zones); without any, the whole correction applies (Amount scales it)
        std::array<smart::Weight, 2> weights{};
        // adaptive zones (profile target): the live response (dB, profile grid) the correction moves toward
        bool adaptiveValid = false;
        smart::Curve adaptiveDb{};
        // the trained model's correction for the learnt track (profile target; dB on the profile grid)
        bool modelValid = false;
        smart::Curve modelDb{};
        bool operator==(const Settings&) const = default;
    };
    using SettingsReader = std::function<Settings()>;   // thread-safe (atomics)

    explicit MatchEngine(SettingsReader reader);
    ~MatchEngine() override;

    void prepare(double sampleRate, int maxBlock, int slots = 1);
    void release();
    void reset() { convolution.reset(); }

    // audio thread
    // input analysis (learning / dynamic); waitForRoom: offline rendering, wait for the worker instead of dropping
    void push(const float* left, const float* right, int n, bool waitForRoom = false);
    void process(int slot, float* left, float* right, int n);
    [[nodiscard]] int latency() const { return latencySamples.load(); }

    // message thread: sources (files are analysed in the background)
    // styles: also kept (analysed once) in the reference library with these styles
    // keep: kept in the library even without a style
    void addReference(const juce::File& file, const juce::StringArray& styles = {}, bool keep = false);
    // the library's styles (and how many tracks each has), adding one style's tracks, tagging the current references
    static juce::StringArray libraryStyles(juce::StringArray* counts = nullptr);
    int useStyle(const juce::String& style, bool replace);
    int tagReferences(const juce::StringArray& styles);
    // a folder of analysis / audio files as one reference: the average of every file under it (analysed in the
    // background once, then cached in <data>/OndasEQ/cache); replaces the references
    void useFolder(const juce::File& folder, const juce::String& label);
    // a folder of analysis / audio files as a smart profile: each file's spectrum (level removed), averaged, with
    // the trained styles' limits; built in the background (cached in <data>/OndasEQ/cache), then handed over once
    // by takeProfile
    void buildProfile(const juce::File& folder, const juce::String& label, const juce::String& key);
    // a genre of the reference library ("Reggae", "EDM/French Touch") as a smart profile, from its tracks' stored
    // analyses (no audio needed), handed over by takeProfile as well
    void buildGenreProfile(const juce::String& genre, const juce::String& label, const juce::String& key);
    bool takeProfile(smart::Profile& out, juce::String& key);
    // these files as the references (averaged), replacing the current ones; library tracks are not analysed again
    void useFiles(const juce::Array<juce::File>& files, const juce::String& label = {});
    // the target browser's key of the current references (empty: chosen by hand); saved with the session
    void setTargetKey(const juce::String& key);
    void setInputFile(const juce::File& file);
    void clearReferences();
    void removeReference(int index);
    void clearInput();

    struct View {
        bool midSide = true, hasReference = false, hasInput = false, busy = false;
        std::array<std::vector<double>, 2> reference, input, curve;   // dB on the match grid
        std::array<std::vector<double>, 2> heard;   // the designed filter's response (dB, match grid; empty when off)
        juce::StringArray references;
        juce::String inputLabel, status;
        bool profileTarget = false, inputLearnt = false;
        juce::String style;   // the references are this style's tracks (empty: chosen one by one)
        juce::String targetKey;   // the target browser's key of the references (empty: chosen by hand)
        double inputSeconds = 0.0;
        double levelDb = 0.0;   // gain added after the correction to reach the reference's loudness (0: off)
        double shiftSemitones = 0.0, autoShiftSemitones = 0.0;   // applied to the reference   // inputLabel: file name, "learnt (N s)", "live" or empty
    };
    [[nodiscard]] View view() const;
    [[nodiscard]] match::Analysis referenceAnalysis() const;   // the combined reference, Mid/Side domain

    juce::ValueTree toState() const;
    void fromState(const juce::ValueTree& tree);

    static bool isAnalysisFile(const juce::File& f) { return f.hasFileExtension("manalysis"); }

private:
    struct Pair {   // one source in both matching domains
        match::Analysis ms, lr;
        [[nodiscard]] const match::Analysis& get(bool midSide) const { return midSide || !lr.defined ? ms : lr; }
    };
    struct Job {
        juce::File file;
        bool reference = true, keep = false;
        juce::StringArray styles;
        // a folder average: every file of `files`, one reference named `label`
        juce::Array<juce::File> files;
        juce::String label;
        int generation = 0;
        bool profile = false;   // a folder (or a library genre) as a smart profile
        juce::String genre;     // library genre path, for a genre profile
        juce::String key;
    };
    bool profileFolder(const Job& job, smart::Profile& out);
    std::atomic<int> profileGeneration{0};
    bool profileReady = false;
    smart::Profile readyProfile{};
    juce::String readyKey;
    void cancelReferenceJobs();   // lock held
    bool averageFolder(const Job& job, Pair& out);
    void run() override;
    bool analyseFile(const juce::File& f, Pair& out, juce::String& error);
    // the reference library, kept loaded on the worker thread (read again when the file changes)
    const ReferenceLibrary& library();
    static juce::String libraryStamp();
    ReferenceLibrary workerLibrary;
    juce::String workerLibraryStamp;
    void rebuildReference();
    void updateKernel(const Settings& s);
    // the reference the curve is computed against (lock held)
    [[nodiscard]] match::Analysis targetFor(const Settings& s, const match::Analysis& in) const;

    SettingsReader readSettings;
    SlotConvolution convolution;
    juce::AbstractFifo fifo{1 << 17};
    std::vector<float> ringL, ringR;
    double sampleRate = 48000.0;
    std::atomic<bool> active{false}, dirty{true}, processMidSide{true};
    std::atomic<int> latencySamples{0};

    mutable std::mutex lock;   // never taken on the audio thread
    std::vector<std::pair<juce::String, Pair>> references;
    juce::StringArray referencePaths;   // file of each reference (empty: unknown)
    juce::String currentStyle, targetKey;
    std::atomic<int> generation{0};   // bumped when the references change (stops a folder average in progress)
    Pair reference;            // power mean of the references
    Pair input;                // learnt or loaded
    Pair dynamicInput;         // short-term (dynamic mode)
    juce::String inputName;    // file name, or empty when learnt
    bool inputLearnt = false;
    match::Analyzer liveMs, liveLr;
    std::vector<Job> jobs;
    juce::String status;
    bool busy = false;
    std::array<std::vector<double>, 2> curves;
    std::array<std::vector<double>, 2> heard;   // of the loaded kernel
    std::array<std::vector<double>, 2> slewed;  // dynamic mode: the curve as it moves (rate-limited), worker only
    double slewAtMs = 0.0;
    int shiftPoints = 0, autoShiftPoints = 0;   // of the last curve (grid points)
    double levelDb = 0.0;                       // of the last curve
    Settings applied;
    bool appliedValid = false;
    int appliedLength = 0;
};

} // namespace ondas
