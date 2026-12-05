// Ondas EQ — the logo: a wave curling over, drawn as a line inside a ring, with two swells below it, followed by
// "ONDAS" in spaced capitals. One colour.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace ondas::ui {

// the mark alone, in a square
void paintLogoMark(juce::Graphics& g, juce::Rectangle<float> square, juce::Colour colour);
// the mark and the word, vertically centred in `area`, from its left; returns the width used
float paintLogo(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour, float markSize = 24.0f);

} // namespace ondas::ui
