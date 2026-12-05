// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "ui/EqView.h"
#include "ui/GroupView.h"
#include "ui/Look.h"
#include "ui/SmartView.h"

namespace ondas {
class OndasProcessor;

// Tabs: the equaliser, the smart correction (profile or references) and the group view.
class OndasEditor final : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit OndasEditor(OndasProcessor& p);
    ~OndasEditor() override;
    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;   // the logo, left of the tabs
    void resized() override;
    void showTab(int index) { tabs.setCurrentTabIndex(index); }
    void mouseDown(const juce::MouseEvent& e) override;   // from any child: a checkpoint for undo before the edit
    bool keyPressed(const juce::KeyPress& k) override;    // Ctrl+Z, Ctrl+Shift+Z / Ctrl+Y

    static constexpr float kLogoWidth = 132.f;   // the logo's room in the tab bar (at the 960 x 680 layout)
    static constexpr float kToolsWidth = 330.f;  // undo / redo, A / B, presets, at the right of the tab bar
    static constexpr int kMinW = 720, kMinH = 520, kMaxW = 2400, kMaxH = 1600;

private:
    bool ready = false;   // the saved size is applied: later sizes come from the user
    ui::Look look;   // first: outlives the components that use it
    // the tab bar starts after the logo
    struct Tabs final : juce::TabbedComponent {
        Tabs() : juce::TabbedComponent(juce::TabbedButtonBar::TabsAtTop) {}
        void resized() override {
            juce::TabbedComponent::resized();
            auto& bar = getTabbedButtonBar();
            bar.setBounds(bar.getBounds().withTrimmedLeft(static_cast<int>(kLogoWidth)).withTrimmedRight(static_cast<int>(kToolsWidth)));
        }
    } tabs;
    juce::TooltipWindow tooltips{this, 600};
    // the tools at the right of the tab bar, at the views' scale
    juce::Component toolbar;
    juce::TextButton undoButton{"Undo"}, redoButton{"Redo"}, aButton{"A"}, bButton{"B"}, copyButton{"A to B"}, presetsButton{"Presets"};
    std::unique_ptr<juce::AlertWindow> dialog;
    void timerCallback() override;
    void showPresetsMenu();
};
} // namespace ondas
