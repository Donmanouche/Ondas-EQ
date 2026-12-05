// Ondas EQ — Smart tab: one correction toward one target, a profile or reference tracks (audio or analysis files).
// Header: Learn, the target (chosen in the target browser), More (the input, tags), On. The graph shows the input, the target and the filled correction;
// its range handles set the matched range and the weight lane below it holds the zones that weight the correction.
// Controls grouped by role underneath, then a footer with the status, Fine tuning, Save as profile and To EQ bands.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "dsp/Smart.h"
#include "plugin/TargetCatalog.h"

namespace ondas {
class OndasProcessor;

namespace ui {
class TargetBrowser;

class SmartView final : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer {
public:
    explicit SmartView(OndasProcessor& p);
    // the target browser (tests)
    void showTargetBrowser(bool show) { show ? openBrowser() : closeBrowser(); }
    [[nodiscard]] TargetBrowser* targetBrowser() const { return browser.get(); }
    // uses these target browser keys (several: averaged)
    void chooseTargets(const juce::StringArray& keys, const juce::String& label);
    void setSameScale(bool on) {
        sameScale.setToggleState(on, juce::dontSendNotification);
        repaint();
    }
    ~SmartView() override;
    void paint(juce::Graphics& g) override;
    void resized() override;

    void mouseMove(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override;

    // geometry (tests)
    [[nodiscard]] juce::Rectangle<float> plotArea() const { return plot; }
    [[nodiscard]] juce::Rectangle<float> laneArea() const { return lane; }
    [[nodiscard]] float xOf(double hz) const;
    void setFineTuningOpen(bool open) {
        fineButton.setToggleState(open, juce::dontSendNotification);
        fine.setVisible(open);
        resized();
    }

    struct Knob {
        juce::Slider slider{juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow};
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };
    struct Toggle {
        juce::ToggleButton button;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attachment;
    };

private:
    void timerCallback() override;
    void refresh();
    void paintGraph(juce::Graphics& g);
    void paintLane(juce::Graphics& g);
    void setupKnob(Knob& k, const char* id, const juce::String& name, bool bipolar = false);
    void setupToggle(Toggle& t, const char* id, const juce::String& name);
    void setParam(const juce::String& id, float plain, bool gesture = true);
    [[nodiscard]] float paramValue(const juce::String& id) const;
    void showMoreMenu();
    enum FileMode { kInput, kReferences, kIntoGenre };
    void chooseFile(int mode);
    void askGenre(std::function<void(const juce::StringArray&)> done);
    juce::String lastGenre;
    void openBrowser();
    void closeBrowser();
    void openAnalysisFiles();
    [[nodiscard]] juce::String currentKey() const;
    void saveProfile();
    void askStyles(const juce::String& title, const juce::String& text, std::function<void(const juce::StringArray&)> done,
                   bool optional = false);
    juce::String lastStyles;
    void showMessage(const juce::String& text);
    // an audio (or analysis) file dropped on the graph becomes the input
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray&, int, int) override { dropHover = true; repaint(); }
    void fileDragExit(const juce::StringArray&) override { dropHover = false; repaint(); }
    void filesDropped(const juce::StringArray& files, int, int) override;
    bool dropHover = false;

    [[nodiscard]] double hzAt(float x) const;
    [[nodiscard]] float yOf(double db) const;
    // weight zones: -1 or the zone under a point, and which part (0 body, 1 lower edge, 2 upper edge)
    [[nodiscard]] int zoneAt(juce::Point<float> p, int& part) const;
    [[nodiscard]] juce::Rectangle<float> zoneBounds(int w) const;
    [[nodiscard]] int rangeHandleAt(juce::Point<float> p) const;   // 0 low, 1 high, -1 none
    [[nodiscard]] juce::String rangeId(bool high) const;

    OndasProcessor& proc;

    // header
    juce::TextButton learn;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> learnAttachment;
    juce::Label targetLabel;
    juce::TextButton targetButton, moreButton{"More"};
    Toggle on;
    TargetCatalog catalog;
    std::unique_ptr<TargetBrowser> browser;

    // graph
    juce::Rectangle<float> plot, lane, legend;
    juce::TextButton viewMid{"Mid"}, viewSide{"Side"}, sameScale{"Same scale"};
    int channel = 0;
    std::array<std::vector<double>, 2> inputDb, targetDb, curveDb, heardDb;
    double levelDb = 0.0;      // reference level: a gain inside the curves, drawn apart
    double rangeDb = 18.0;     // the correction's scale (+-)
    juce::TextButton rangeButtons[3];
    bool midSide = true, profileTarget = true;
    int dragZone = -1, dragPart = 0, dragRange = -1, hoverZone = -1, hoverRange = -1;
    double dragStartFreq = 0, dragStartWidth = 0;
    float dragStartX = 0;

    // controls
    Knob amount, smoothing, shift, dynamicTime;
    Toggle autoShift, dynamic;
    juce::Label autoValue, phaseLabel;
    juce::TextButton phaseMin{"Minimum"}, phaseLinear{"Linear"};
    std::array<juce::Rectangle<int>, 5> groups;

    // footer
    juce::Label status;
    juce::TextButton fineButton{"Fine tuning"}, saveButton{"Save as profile"}, toBands{"To EQ bands"};
    juce::String message;
    juce::uint32 messageUntil = 0;
    // To EQ bands: the fitted bands' response shown while asking, then an Undo for a while
    std::array<std::vector<double>, 2> preview;
    bool showPreview = false;
    juce::uint32 undoUntil = 0;
    void toEqBands();

    // fine tuning (drawn over the bottom of the graph while open)
    class Fine final : public juce::Component {
    public:
        void paint(juce::Graphics& g) override;
    } fine;
    Toggle refLevel, msDomain, indivRef, indivInput, useModel;
    Knob avgMax, analytical, quality, sideMin, sideMax;

    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<juce::AlertWindow> dialog;
};

} // namespace ui
} // namespace ondas
