// Ondas EQ — the plug-in's look: slate surfaces, teal accent, pill switches for on/off settings, connected
// segmented buttons for choices, arc knobs, underlined tabs. Shared by every tab.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace ondas::ui {

namespace palette {
inline const juce::Colour background{0xff1b1f24}, panel{0xff23282f}, plot{0xff15181c}, line{0xff3a424c},
    divider{0xff2e343c}, grid{0xff262b31}, text{0xffd8dde3}, dim{0xff8a939d}, accent{0xff4fb3bf},
    accentFill{0xff2f4a4e}, accentText{0xffbfe6ea}, target{0xffe8dcc4}, smart{0xff6cc070}, mid{0xffe0b04f},
    side{0xffb07fd8}, input{0xff5a636d};
}

// Buttons with this property set to true are drawn as the view's one primary action.
inline constexpr const char* kPrimary = "ondasPrimary";
// Toggled buttons with these properties (ARGB as int64) use this fill and text colour instead of the accent's.
inline constexpr const char* kOnFill = "ondasOnFill";
inline constexpr const char* kOnText = "ondasOnText";
// Rotary sliders with this property set to true draw their arc from the centre (bipolar values).
inline constexpr const char* kBipolar = "ondasBipolar";

class Look final : public juce::LookAndFeel_V4 {
public:
    Look();
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;
    void drawRotarySlider(juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end, juce::Slider&) override;
    juce::Label* createSliderTextBox(juce::Slider&) override;
    void drawLinearSlider(juce::Graphics&, int x, int y, int w, int h, float pos, float min, float max,
                          juce::Slider::SliderStyle, juce::Slider&) override;
    void drawComboBox(juce::Graphics&, int w, int h, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    void drawTabButton(juce::TabBarButton&, juce::Graphics&, bool over, bool down) override;
    int getTabButtonBestWidth(juce::TabBarButton&, int depth) override;
    void drawTabAreaBehindFrontButton(juce::TabbedButtonBar&, juce::Graphics&, int, int) override {}
};

// Width a pill switch needs for its text.
int toggleWidth(const juce::ToggleButton& b);

// A profile's name as the screens show it: "Master | Techno" -> "Techno", "Neutral | Pink" -> "Neutral", categories
// joined by a chevron.
juce::String profileLabel(const juce::String& name);

} // namespace ondas::ui
