// Ondas EQ — equaliser view: the response curve with one handle per band (drag: frequency and gain, wheel: Q,
// double-click: add or remove, right-click: type, slope, channel, dynamics), the input and output spectra, the
// smart and match curves, and the controls of the selected band.
// Three views: Stereo (every band; the stereo bands' curve, with the whole Mid and Side responses when they differ),
// Mid and Side (that channel's whole response and analyser; its own bands and the stereo bands, hollow, which act
// on both; a double-click adds a band on that channel).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "dsp/Equalizer.h"

namespace ondas {
class OndasProcessor;

namespace ui {

class EqView final : public juce::Component, private juce::Timer {
public:
    explicit EqView(OndasProcessor& p);
    ~EqView() override;
    void paint(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;

    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override;

    void selectBand(int band);   // -1 = none
    void setView(int v);         // 0 Stereo, 1 Mid, 2 Side
    [[nodiscard]] int currentView() const { return view; }
    [[nodiscard]] int selectedBand() const { return selected; }
    // plot coordinates (tests)
    [[nodiscard]] juce::Point<float> pointFor(double hz, double db) const { return {xOf(hz), yOf(db)}; }
    // the analyser's peak markers (tests): their frequencies, and where each is drawn
    [[nodiscard]] std::vector<double> peakFrequencies() const {
        std::vector<double> f;
        for (const auto& p : peaks) f.push_back(p.hz);
        return f;
    }
    [[nodiscard]] juce::Point<float> peakMarker(int k) const;
    [[nodiscard]] bool isListening() const { return listening; }

private:
    struct Knob {
        juce::Slider slider{juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow};
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };
    struct Choice {
        juce::ComboBox box;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> attachment;
    };
    struct Toggle {
        juce::ToggleButton button;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attachment;
    };

    void timerCallback() override;
    void updateCurves();
    void bindBandControls();
    void paintPlot(juce::Graphics& g);
    void paintSpectrum(juce::Graphics& g, const std::vector<float>& db, double binHz, juce::Colour colour, bool filled);
    // a spectrum per pixel column of the plot, about 1/6 octave smoothed (dB, as the analyser draws it)
    [[nodiscard]] std::vector<double> pixelSpectrum(const std::vector<float>& db, double binHz) const;
    void updatePeaks();   // the input's peak hold and its most prominent peaks
    [[nodiscard]] int peakAt(juce::Point<float> p) const;   // index in `peaks` of a marker near p, else -1

    [[nodiscard]] float xOf(double hz) const;
    [[nodiscard]] double hzAt(float x) const;
    [[nodiscard]] float yOf(double db) const;
    [[nodiscard]] double dbAt(float y) const;
    [[nodiscard]] float yOfSpectrum(double db, double hz) const;
    [[nodiscard]] juce::Point<float> handlePos(const BandParams& b) const;
    [[nodiscard]] int bandAt(juce::Point<float> p) const;
    [[nodiscard]] bool bandShown(int b) const;   // in the current view
    [[nodiscard]] static bool usesGain(BandType t);

    void setParam(const juce::String& id, float plain);
    void setParamGesture(const juce::String& id, float plain);   // one change, as a host gesture (undo, automation)
    void beginGesture(const juce::String& id);
    void endGesture(const juce::String& id);
    void showBandMenu(int band);

    OndasProcessor& proc;
    juce::Rectangle<int> plot;
    double rangeDb = 18.0;
    int selected = -1, hovered = -1, dragging = -1;
    juce::Point<float> dragStart;
    double dragStartFreq = 1000.0, dragStartGain = 0.0;

    std::array<BandParams, kNumBands> params{};
    std::array<double, kNumBands> dynGain{};
    std::vector<double> freqs;   // one per pixel column of the plot
    std::array<std::vector<double>, kNumBands> bandDb;
    // responses: [0] the stereo bands, [1] the whole Mid, [2] the whole Side; live (dynamic bands) and static
    std::array<std::vector<double>, 3> liveDb, staticDb;
    std::vector<double> smartDb, smartSideDb, matchDb;
    bool smartSideDiffers = false;
    // linear phase: the designed filters' departure from the ideal curves (Mid, Side), per pixel column
    std::array<std::vector<double>, 2> linearDelta;
    juce::String linearSignature;
    void updateLinearDelta();
    int view = 0;
    bool hasSide = false, showSmart = false, showMatch = false, hasDynamic = false;
    juce::String signature;
    // analyser aids: the pointer's frequency and level, the input's peak hold, its prominent peaks (markers)
    juce::Point<float> pointer{-1.f, -1.f};
    std::vector<double> holdDb;                  // per pixel
    juce::uint32 holdAt = 0;
    struct Peak { double hz, db; };
    std::vector<Peak> peaks;
    // listening to a band: its handle held still for a moment
    juce::uint32 pressAt = 0;
    juce::Point<float> pressPos, lastDragPos;
    bool listening = false;

    // header
    juce::Label title;
    juce::TextButton rangeButtons[3];
    juce::TextButton viewButtons[3];
    Toggle bypass, linear, analyser, autoGain;
    Choice linearLength;
    Knob output;
    // global Mid/Side stage: balance, side pan, solo
    juce::Label msTitle;
    Knob msBalance, sidePan;
    juce::TextButton soloMid{"Solo Mid"}, soloSide{"Solo Side"};
    // selected band
    juce::Label bandTitle;
    Toggle bandOn, bandDyn;
    Choice bandType, bandSlope;
    juce::TextButton modeButtons[3];   // the selected band's channel
    Knob bandFreq, bandGain, bandQ, bandThreshold, bandRatio, bandAttack, bandRelease, bandRange;
};

} // namespace ui
} // namespace ondas
