// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/Logo.h"

namespace ondas::ui {
using namespace juce;

void paintLogoMark(Graphics& g, Rectangle<float> square, Colour colour) {
    // drawn on an 80 x 80 grid
    const float k = square.getWidth() / 80.0f;
    const auto grid = AffineTransform::scale(k).translated(square.getX(), square.getY());
    g.setColour(colour);
    g.drawEllipse(Rectangle<float>(65.f * k, 65.f * k).withCentre(square.getCentre()), 3.0f * k);
    // the waves, inside the ring
    Path inside;
    inside.addEllipse(Rectangle<float>(58.f * k, 58.f * k).withCentre(square.getCentre()));
    Graphics::ScopedSaveState save(g);
    g.reduceClipRegion(inside);
    static const Path waves = [] {
        Path p;
        p.addPath(Drawable::parseSVGPath("M8 58 C22 56, 30 46, 34 34 C38 22, 52 16, 60 24 C66 30, 62 40, 54 39 C48 38, 48 31, 53 30"));
        p.addPath(Drawable::parseSVGPath("M8 66 C24 64, 36 58, 44 50 C50 44, 60 44, 72 50"));
        p.addPath(Drawable::parseSVGPath("M8 74 C26 72, 44 66, 76 62"));
        return p;
    }();
    g.strokePath(waves, PathStrokeType(2.4f * k, PathStrokeType::curved, PathStrokeType::rounded), grid);
}

float paintLogo(Graphics& g, Rectangle<float> area, Colour colour, float markSize) {
    const auto mark = Rectangle<float>(markSize, markSize).withPosition(area.getX(), area.getCentreY() - markSize / 2);
    paintLogoMark(g, mark, colour);
    const Font font(FontOptions(markSize * 0.54f, Font::plain).withKerningFactor(0.42f));
    g.setFont(font);
    g.setColour(colour);
    const float x = mark.getRight() + markSize * 0.4f;
    const float w = GlyphArrangement::getStringWidth(font, "ONDAS");
    g.drawText("ONDAS", Rectangle<float>(x, area.getY(), w + 4, area.getHeight()), Justification::centredLeft, false);
    return x + w - area.getX();
}

} // namespace ondas::ui
