// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/Look.h"

namespace ondas::ui {
using namespace juce;
using namespace palette;

namespace {
constexpr float kRadius = 6.f;
Path roundedSides(Rectangle<float> r, const Button& b) {
    // connected segmented buttons are square on the joined sides
    const bool l = b.isConnectedOnLeft(), rt = b.isConnectedOnRight(), t = b.isConnectedOnTop(), bo = b.isConnectedOnBottom();
    Path p;
    p.addRoundedRectangle(r.getX(), r.getY(), r.getWidth(), r.getHeight(), kRadius, kRadius, !(l || t), !(rt || t), !(l || bo),
                          !(rt || bo));
    return p;
}
} // namespace

Look::Look() {
    setColour(ResizableWindow::backgroundColourId, background);
    setColour(Label::textColourId, text);
    setColour(TextButton::buttonColourId, panel);
    setColour(TextButton::buttonOnColourId, accentFill);
    setColour(TextButton::textColourOffId, text);
    setColour(TextButton::textColourOnId, accentText);
    setColour(ToggleButton::textColourId, text);
    setColour(ComboBox::backgroundColourId, panel);
    setColour(ComboBox::outlineColourId, line);
    setColour(ComboBox::textColourId, text);
    setColour(ComboBox::arrowColourId, dim);
    setColour(PopupMenu::backgroundColourId, panel);
    setColour(PopupMenu::textColourId, text);
    setColour(PopupMenu::highlightedBackgroundColourId, accentFill);
    setColour(PopupMenu::highlightedTextColourId, accentText);
    setColour(Slider::textBoxTextColourId, text);
    setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
    setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
    setColour(Slider::textBoxHighlightColourId, accentFill);
    setColour(TextEditor::backgroundColourId, plot);
    setColour(TextEditor::outlineColourId, line);
    setColour(TextEditor::focusedOutlineColourId, accent);
    setColour(TextEditor::textColourId, text);
    setColour(AlertWindow::backgroundColourId, panel);
    setColour(AlertWindow::textColourId, text);
    setColour(AlertWindow::outlineColourId, line);
    setColour(TooltipWindow::backgroundColourId, panel);
    setColour(TooltipWindow::textColourId, text);
    setColour(TooltipWindow::outlineColourId, line);
    setColour(TabbedComponent::backgroundColourId, background);
    setColour(TabbedComponent::outlineColourId, Colours::transparentBlack);
    setColour(ScrollBar::thumbColourId, line);
    setColour(ListBox::backgroundColourId, plot);
}

String profileLabel(const String& name) {
    String t = name;
    if (t.startsWith("Master | ")) t = t.fromFirstOccurrenceOf("Master | ", false, false);
    if (t == "Neutral | Pink") t = "Neutral";
    for (const char* prefix : {"Ref | ", "Styles | "})
        if (t.startsWith(prefix)) t = t.fromFirstOccurrenceOf(prefix, false, false);
    return t.replace(" | ", String(CharPointer_UTF8(" \xe2\x80\xba ")));
}

int toggleWidth(const ToggleButton& b) {
    return 34 + GlyphArrangement::getStringWidthInt(FontOptions(13.f), b.getButtonText()) + 8;
}

void Look::drawToggleButton(Graphics& g, ToggleButton& b, bool highlighted, bool) {
    // a pill switch, then the text
    const auto r = b.getLocalBounds().toFloat();
    const auto sw = Rectangle<float>(r.getX() + 2.f, r.getCentreY() - 7.f, 26.f, 14.f);
    const bool on = b.getToggleState();
    auto track = on ? accent : line;
    if (!b.isEnabled()) track = track.withAlpha(0.4f);
    else if (highlighted) track = track.brighter(0.15f);
    g.setColour(track);
    g.fillRoundedRectangle(sw, 7.f);
    g.setColour(background);
    g.fillEllipse(on ? sw.getRight() - 12.f : sw.getX() + 2.f, sw.getY() + 2.f, 10.f, 10.f);
    g.setColour(b.isEnabled() ? text : dim);
    g.setFont(FontOptions(13.f));
    g.drawText(b.getButtonText(), r.withTrimmedLeft(34.f), Justification::centredLeft, true);
}

void Look::drawButtonBackground(Graphics& g, Button& b, const Colour&, bool highlighted, bool down) {
    const auto r = b.getLocalBounds().toFloat().reduced(0.5f);
    const bool primary = b.getProperties()[kPrimary];
    const bool on = b.getToggleState() || primary;
    auto fill = on ? accentFill : panel;
    const bool tinted = on && b.getProperties().contains(kOnFill);
    if (tinted) fill = Colour(static_cast<uint32>(static_cast<int64>(b.getProperties()[kOnFill])));
    if (highlighted) fill = fill.brighter(0.08f);
    if (down) fill = fill.darker(0.1f);
    const auto p = roundedSides(r, b);
    g.setColour(fill);
    g.fillPath(p);
    g.setColour(tinted ? Colour(static_cast<uint32>(static_cast<int64>(b.getProperties()[kOnText]))).withAlpha(0.6f)
                : on       ? accent.withAlpha(primary ? 1.f : 0.7f)
                           : line);
    g.strokePath(p, PathStrokeType(primary ? 1.f : 0.75f));
}

Font Look::getTextButtonFont(TextButton&, int h) { return FontOptions(h <= 22 ? 11.5f : 13.f); }

void Look::drawButtonText(Graphics& g, TextButton& b, bool, bool) {
    const bool on = b.getToggleState() || static_cast<bool>(b.getProperties()[kPrimary]);
    g.setFont(getTextButtonFont(b, b.getHeight()));
    auto col = on ? accentText : text;
    if (on && b.getProperties().contains(kOnText)) col = Colour(static_cast<uint32>(static_cast<int64>(b.getProperties()[kOnText])));
    g.setColour(col.withMultipliedAlpha(b.isEnabled() ? 1.f : 0.45f));
    g.drawFittedText(b.getButtonText(), b.getLocalBounds().reduced(6, 0), Justification::centred, 1);
}

void Look::drawRotarySlider(Graphics& g, int x, int y, int w, int h, float pos, float start, float end, Slider& s) {
    const float size = static_cast<float>(std::min(w, h));
    const float thick = size >= 48.f ? 4.f : 3.f;
    const auto r = Rectangle<float>(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h))
                       .withSizeKeepingCentre(size, size)
                       .reduced(thick * 0.5f + 1.f);
    const float radius = r.getWidth() * 0.5f;
    Path track;
    track.addCentredArc(r.getCentreX(), r.getCentreY(), radius, radius, 0.f, start, end, true);
    g.setColour(Colour(0xff333a43));
    g.strokePath(track, PathStrokeType(thick, PathStrokeType::curved, PathStrokeType::rounded));
    const bool bipolar = s.getProperties()[kBipolar];
    const float from = bipolar ? (start + end) * 0.5f : start, to = start + pos * (end - start);
    Path arc;
    arc.addCentredArc(r.getCentreX(), r.getCentreY(), radius, radius, 0.f, std::min(from, to), std::max(from, to), true);
    g.setColour(s.isEnabled() ? accent : dim);
    g.strokePath(arc, PathStrokeType(thick, PathStrokeType::curved, PathStrokeType::rounded));
    const auto tip = r.getCentre().getPointOnCircumference(radius - thick - 2.f, to);
    g.setColour(text);
    g.drawLine(Line<float>(r.getCentre().getPointOnCircumference(radius * 0.35f, to), tip), 1.5f);
}

void Look::drawLinearSlider(Graphics& g, int x, int y, int w, int h, float pos, float, float, Slider::SliderStyle style, Slider& s) {
    if (style != Slider::LinearHorizontal) {
        LookAndFeel_V4::drawLinearSlider(g, x, y, w, h, pos, 0.f, 0.f, style, s);
        return;
    }
    const float cy = static_cast<float>(y) + static_cast<float>(h) * 0.5f;
    const auto track = Rectangle<float>(static_cast<float>(x), cy - 2.f, static_cast<float>(w), 4.f);
    g.setColour(Colour(0xff333a43));
    g.fillRoundedRectangle(track, 2.f);
    g.setColour(s.isEnabled() ? accent : dim);
    g.fillRoundedRectangle(track.withRight(pos), 2.f);
    g.setColour(text);
    g.fillEllipse(Rectangle<float>(12.f, 12.f).withCentre({pos, cy}));
}

Label* Look::createSliderTextBox(Slider& s) {
    auto* l = LookAndFeel_V4::createSliderTextBox(s);
    l->setFont(FontOptions(11.5f));
    l->setColour(Label::outlineColourId, Colours::transparentBlack);
    l->setColour(Label::backgroundColourId, Colours::transparentBlack);
    l->setColour(Label::textColourId, text);
    return l;
}

void Look::drawComboBox(Graphics& g, int w, int h, bool, int, int, int, int, ComboBox& box) {
    const auto r = Rectangle<float>(0.f, 0.f, static_cast<float>(w), static_cast<float>(h)).reduced(0.5f);
    g.setColour(panel);
    g.fillRoundedRectangle(r, kRadius);
    g.setColour(box.hasKeyboardFocus(false) ? accent : line);
    g.drawRoundedRectangle(r, kRadius, 0.75f);
    Path chevron;
    const float cx = static_cast<float>(w) - 12.f, cy = static_cast<float>(h) * 0.5f;
    chevron.startNewSubPath(cx - 4.f, cy - 2.f);
    chevron.lineTo(cx, cy + 2.f);
    chevron.lineTo(cx + 4.f, cy - 2.f);
    g.setColour(dim);
    g.strokePath(chevron, PathStrokeType(1.3f));
}

Font Look::getComboBoxFont(ComboBox& b) { return FontOptions(b.getHeight() <= 22 ? 11.5f : 13.f); }

void Look::positionComboBoxText(ComboBox& box, Label& label) {
    label.setBounds(4, 1, box.getWidth() - 24, box.getHeight() - 2);
    label.setFont(getComboBoxFont(box));
}

int Look::getTabButtonBestWidth(TabBarButton& b, int) {
    return GlyphArrangement::getStringWidthInt(FontOptions(14.f), b.getButtonText()) + 36;
}

void Look::drawTabButton(TabBarButton& b, Graphics& g, bool over, bool) {
    // text tabs, the current one underlined in the accent colour
    const auto r = b.getLocalBounds().toFloat();
    const bool front = b.isFrontTab();
    g.setColour(front ? text : (over ? text.withAlpha(0.8f) : dim));
    g.setFont(FontOptions(14.f, front ? Font::bold : Font::plain));
    g.drawText(b.getButtonText(), r, Justification::centred);
    if (front) {
        g.setColour(accent);
        g.fillRect(r.withTop(r.getBottom() - 2.f).reduced(10.f, 0.f));
    }
}

} // namespace ondas::ui
