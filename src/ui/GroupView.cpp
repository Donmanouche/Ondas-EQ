// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/GroupView.h"

#include "plugin/PluginProcessor.h"
#include "ui/Look.h"

namespace ondas::ui {
using namespace juce;
using namespace palette;
using group::Command;
using group::MemberInfo;

namespace {
const Colour kRow{0xff20252b}, kRowHot{0xff2a333c}, kCard{0xff272d34}, kLead{0xffe0b04f}, kCut{0xff4fb3bf};
const char* kRowNames[4] = {"Front", "Middle", "Back", "Free instances"};
String groupLetter(int g) { return String::charToString(static_cast<juce_wchar>('A' + g)); }

float xOfHz(double f, Rectangle<float> r) {
    return r.getX() + r.getWidth() * static_cast<float>(std::log(std::clamp(f, 20.0, 20000.0) / 20.0) / std::log(1000.0));
}
double hzOfX(float x, Rectangle<float> r) { return 20.0 * std::pow(1000.0, std::clamp((x - r.getX()) / r.getWidth(), 0.f, 1.f)); }
constexpr double kRange = 12.0;   // dB from the centre to the top, on every track picture (cards and panels)
float yOfDb(double db, Rectangle<float> r, double range) {
    return r.getCentreY() - r.getHeight() * 0.5f * static_cast<float>(std::clamp(db, -range, range) / range);
}
bool usesGain(int type) { return type != static_cast<int>(BandType::LowCut) && type != static_cast<int>(BandType::HighCut); }
Colour bandColour(int mode) { return mode == 1 ? mid : mode == 2 ? side : accent; }
} // namespace

String GroupView::uuidText(const group::Uuid& u) { return String::toHexString(u.data(), static_cast<int>(u.size()), 0); }

String GroupView::displayName(const MemberInfo& m) {
    return m.name.empty() ? "Track " + String::toHexString(m.uuid.data(), 2, 0).toUpperCase() : String(m.name);
}

void GroupView::paintTrack(Graphics& g, Rectangle<float> r, const group::Display* d, double rangeDb, bool withGrid) {
    g.setColour(palette::plot);
    g.fillRoundedRectangle(r, 4.f);
    if (withGrid) {
        g.setFont(FontOptions(10.5f));
        for (double f : {100.0, 1000.0, 10000.0}) {
            const float x = xOfHz(f, r);
            g.setColour(grid);
            g.drawVerticalLine(static_cast<int>(x), r.getY(), r.getBottom());
            g.setColour(dim);
            g.drawText(f < 1000 ? String(static_cast<int>(f)) : String(static_cast<int>(f / 1000)) + "k",
                       Rectangle<float>(x + 3.f, r.getBottom() - 14.f, 30.f, 12.f), Justification::centredLeft);
        }
    }
    g.setColour(line);
    g.drawHorizontalLine(static_cast<int>(r.getCentreY()), r.getX(), r.getRight());
    {   // guides every 6 dB
        const float dashes[] = {2.f, 3.f};
        g.setFont(FontOptions(10.f));
        for (double db = -rangeDb + 6.0; db < rangeDb; db += 6.0) {
            if (std::abs(db) < 1e-6) continue;
            const float y = yOfDb(db, r, rangeDb);
            g.setColour(grid);
            g.drawDashedLine(Line<float>(r.getX(), y, r.getRight(), y), dashes, 2, 0.6f);
            if (withGrid) {
                g.setColour(dim);
                g.drawText((db > 0 ? "+" : "") + String(static_cast<int>(db)), Rectangle<float>(r.getRight() - 28.f, y - 12.f, 24.f, 11.f),
                           Justification::centredRight);
            }
        }
    }
    if (!d) {
        g.setColour(dim);
        g.setFont(FontOptions(11.f));
        g.drawText("waiting for this track...", r, Justification::centred);
        return;
    }
    const auto& gr = smart::grid();
    // input spectrum, relative to its mean over 40 Hz..16 kHz, at reduced scale in the upper half
    double mean = 0;
    int n = 0;
    for (int i = 0; i < smart::kGridSize; ++i)
        if (gr[static_cast<size_t>(i)] > 40.0 && gr[static_cast<size_t>(i)] < 16000.0) {
            mean += d->spectrumDb[static_cast<size_t>(i)];
            ++n;
        }
    mean = n ? mean / n : 0.0;
    Path spec, curve, base;
    for (int i = 0; i < smart::kGridSize; ++i) {
        const float x = xOfHz(gr[static_cast<size_t>(i)], r);
        // the spectrum keeps its own size whatever the dB range of the curves
        const auto ys = yOfDb((0.35 + 0.4 / 18.0 * (d->spectrumDb[static_cast<size_t>(i)] - mean)) * rangeDb, r, rangeDb);
        const auto yc = yOfDb(d->curveDb[static_cast<size_t>(i)], r, rangeDb);
        const auto yb = yOfDb(d->curveDb[static_cast<size_t>(i)] - d->groupDb[static_cast<size_t>(i)], r, rangeDb);
        if (i == 0) {
            spec.startNewSubPath(r.getX(), ys);
            curve.startNewSubPath(r.getX(), yc);
            base.startNewSubPath(r.getX(), yb);
        }
        spec.lineTo(x, ys);
        curve.lineTo(x, yc);
        base.lineTo(x, yb);
    }
    spec.lineTo(r.getRight(), spec.getCurrentPosition().y);
    curve.lineTo(r.getRight(), curve.getCurrentPosition().y);
    base.lineTo(r.getRight(), base.getCurrentPosition().y);
    Path area = spec;
    area.lineTo(r.getRight(), r.getBottom());
    area.lineTo(r.getX(), r.getBottom());
    area.closeSubPath();
    g.setColour(input.withAlpha(0.22f));
    g.fillPath(area);
    // the group's cut: between the curve without it and the curve
    Path cut = base;
    for (int i = smart::kGridSize - 1; i >= 0; --i)
        cut.lineTo(xOfHz(gr[static_cast<size_t>(i)], r), yOfDb(d->curveDb[static_cast<size_t>(i)], r, rangeDb));
    cut.closeSubPath();
    g.setColour(kCut.withAlpha(0.35f));
    g.fillPath(cut);
    g.setColour(text.withAlpha(0.35f));
    g.strokePath(base, PathStrokeType(1.f));
    g.setColour(text);
    g.strokePath(curve, PathStrokeType(withGrid ? 2.f : 1.4f, PathStrokeType::curved, PathStrokeType::rounded));
    // the deepest group cut, in dB
    int deepest = 0;
    for (int i = 1; i < smart::kGridSize; ++i)
        if (d->groupDb[static_cast<size_t>(i)] < d->groupDb[static_cast<size_t>(deepest)]) deepest = i;
    const double depth = d->groupDb[static_cast<size_t>(deepest)];
    if (depth < -0.3) {
        const double hz = gr[static_cast<size_t>(deepest)];
        const String label = String(depth, 1).replace("-", String::fromUTF8("\u2212")) + " dB  " + (hz < 1000 ? String(static_cast<int>(std::round(hz))) + " Hz" : String(hz / 1000.0, 1) + " kHz");
        g.setFont(FontOptions(withGrid ? 11.f : 10.5f));
        const float w = GlyphArrangement::getStringWidth(g.getCurrentFont(), label) + 10.f;
        const auto box = Rectangle<float>(r.getRight() - w - 4.f, r.getY() + 4.f, w, withGrid ? 17.f : 15.f);
        g.setColour(kCut.withAlpha(0.28f));
        g.fillRoundedRectangle(box, 3.f);
        g.setColour(kCut.brighter(0.6f));
        g.drawText(label, box, Justification::centred);
    }
}

// ---- a track card -------------------------------------------------------------------------------------------------
class GroupView::Card final : public Component, public SettableTooltipClient {
public:
    Card(GroupView& v, const MemberInfo& m, bool sel) : view(v), info(m), selected(sel) {
        setTooltip(displayName(m) + (m.self ? " (this track)" : "") + (m.leader ? ", group leader" : "")
                   + (m.hasObservation ? ", analysed" : ", not analysed yet") + (m.learning ? ", learning" : "")
                   + ". Click to show it on the right, drag it to another layer.");
        setMouseCursor(MouseCursor::PointingHandCursor);
    }
    void paint(Graphics& g) override {
        auto r = getLocalBounds().toFloat().reduced(1.f);
        g.setColour(kCard);
        g.fillRoundedRectangle(r, 6.f);
        if (info.self || selected) {
            g.setColour(info.self ? accent : kLead);
            g.drawRoundedRectangle(r, 6.f, selected ? 2.f : 1.2f);
        }
        auto head = r.reduced(8.f, 5.f).removeFromTop(30.f);
        auto top = head.removeFromTop(16.f);
        g.setColour(info.learning ? accent : (info.hasObservation ? smart : dim.withAlpha(0.6f)));
        g.fillEllipse(top.removeFromLeft(8.f).withSizeKeepingCentre(8.f, 8.f));
        top.removeFromLeft(6.f);
        if (info.leader) {
            g.setColour(kLead);
            g.setFont(FontOptions(10.5f));
            g.drawText("leader", top.removeFromRight(40.f), Justification::centredRight);
        }
        g.setColour(text);
        g.setFont(FontOptions(13.f, Font::bold));
        g.drawText(displayName(info), top, Justification::centredLeft, true);
        g.setColour(dim);
        g.setFont(FontOptions(11.f));
        g.drawText(info.display ? profileLabel(String(info.display->profile)) + (info.learning ? "  learning" : "") : String("no data yet"),
                   head.withTrimmedLeft(14.f), Justification::centredLeft, true);
        paintTrack(g, r.reduced(6.f, 4.f).withTrimmedTop(32.f), info.display.get(), kRange, false);
    }
    void mouseUp(const MouseEvent& e) override {
        if (e.getDistanceFromDragStart() < 4) view.select(info.uuid);
    }
    void mouseDrag(const MouseEvent& e) override {
        if (e.getDistanceFromDragStart() < 4) return;
        if (auto* c = DragAndDropContainer::findParentDragContainerFor(this); c && !c->isDragAndDropActive())
            c->startDragging(uuidText(info.uuid), this);
    }
    GroupView& view;
    MemberInfo info;
    bool selected;
};

// ---- a layer (or the free instances), drop target -----------------------------------------------------------------
class GroupView::Row final : public Component, public DragAndDropTarget {
public:
    Row(int i, std::function<void(int, const String&)> onDrop) : index(i), drop(std::move(onDrop)) {}
    void setCards(GroupView& v, const std::vector<MemberInfo>& m, const group::Uuid& sel, bool hasSel) {
        cards.clear();
        for (const auto& info : m) {
            cards.push_back(std::make_unique<Card>(v, info, hasSel && info.uuid == sel && !info.self));
            addAndMakeVisible(*cards.back());
        }
        resized();
        repaint();
    }
    void paint(Graphics& g) override {
        g.setColour(hot ? kRowHot : kRow);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.f);
        // the layer's name, vertical along the left edge
        g.saveState();
        g.addTransform(AffineTransform::rotation(-MathConstants<float>::halfPi).translated(0.f, static_cast<float>(getHeight())));
        g.setColour(index == 3 ? dim : text.withAlpha(0.75f));
        g.setFont(FontOptions(12.f, Font::bold));
        g.drawText(index == 3 ? "Free" : kRowNames[index], Rectangle<int>(0, 0, getHeight(), kLabel), Justification::centred);
        g.restoreState();
        if (cards.empty()) {
            g.setColour(dim.withAlpha(0.8f));
            g.setFont(FontOptions(12.f));
            g.drawText(index == 3 ? "No free instance" : "Drop tracks here", getLocalBounds().withTrimmedLeft(kLabel + 10),
                       Justification::centredLeft);
        }
    }
    void resized() override {
        auto area = getLocalBounds().withTrimmedLeft(kLabel).reduced(6, 6);
        const int per = std::max(1, (area.getWidth() + 6) / (kCardW + 6));
        const int w = (area.getWidth() - (per - 1) * 6) / per;
        for (size_t k = 0; k < cards.size(); ++k)
            cards[k]->setBounds(area.getX() + static_cast<int>(k % per) * (w + 6), area.getY() + static_cast<int>(k / per) * (kCardH + 6), w, kCardH);
    }
    int heightFor(int width) const {
        const int per = std::max(1, (width - kLabel - 12 + 6) / (kCardW + 6));
        const int lines = std::max(1, (static_cast<int>(cards.size()) + per - 1) / per);
        return 12 + lines * (kCardH + 6) - 6;
    }
    bool isInterestedInDragSource(const SourceDetails& d) override { return dynamic_cast<Card*>(d.sourceComponent.get()) != nullptr; }
    void itemDragEnter(const SourceDetails&) override { hot = true; repaint(); }
    void itemDragExit(const SourceDetails&) override { hot = false; repaint(); }
    void itemDropped(const SourceDetails& d) override {
        hot = false;
        repaint();
        const auto uuid = d.description.toString();
        MessageManager::callAsync([f = drop, i = index, uuid] { f(i, uuid); });   // the source card may be rebuilt
    }

private:
    static constexpr int kLabel = 22, kCardW = 170, kCardH = 86;
    int index;
    std::function<void(int, const String&)> drop;
    std::vector<std::unique_ptr<Card>> cards;
    bool hot = false;
};

// ---- a mini EQ: one track's picture with its bands, edited from here ----------------------------------------------
class GroupView::MiniEq final : public Component {
public:
    explicit MiniEq(GroupView& v) : view(v) {
        listen.setClickingTogglesState(true);
        listen.setTooltip("Hear what this track gives up to the group (at its deepest), instead of the track.");
        listen.onClick = [this] { if (valid) view.setListen(info.uuid, listen.getToggleState()); };
        addChildComponent(listen);
    }
    void resized() override { listen.setBounds(getLocalBounds().reduced(10, 6).removeFromTop(22).removeFromRight(58)); }
    void setMember(const MemberInfo* m) {
        if (m) {
            info = *m;
            valid = true;
        } else {
            valid = false;
        }
        if (dragging < 0) shown = info.display ? info.display->bands : std::vector<group::DisplayBand>{};
        listen.setVisible(valid && info.group >= 0);
        listen.setToggleState(valid && view.isListened(info.uuid), dontSendNotification);
        repaint();
    }
    [[nodiscard]] bool hasMember() const { return valid; }
    [[nodiscard]] const group::Uuid& member() const { return info.uuid; }
    void paint(Graphics& g) override {
        auto r = getLocalBounds().toFloat();
        g.setColour(kRow);
        g.fillRoundedRectangle(r, 8.f);
        auto head = r.reduced(12.f, 6.f).removeFromTop(22.f);
        g.setColour(text);
        g.setFont(FontOptions(14.f, Font::bold));
        const String who = !valid ? String("Click a track to show it here")
                                  : displayName(info) + (info.self ? "  (this track)" : String());
        g.drawText(who, head, Justification::centredLeft, true);
        if (valid && info.display) {
            g.setColour(dim);
            g.setFont(FontOptions(12.f));
            g.drawText(profileLabel(String(info.display->profile)) + (info.display->smartOn ? "" : "  (smart off)"), head.withTrimmedRight(66.f),
                       Justification::centredRight, true);
        }
        plot = r.reduced(10.f, 6.f).withTrimmedTop(26.f).withTrimmedBottom(22.f);
        paintTrack(g, plot, valid ? info.display.get() : nullptr, kRange, true);
        if (!valid || !info.display) return;
        for (size_t b = 0; b < shown.size(); ++b) {
            const auto& band = shown[b];
            if (!band.on) continue;
            const auto c = handle(band);
            const auto col = bandColour(band.mode);
            g.setColour(static_cast<int>(b) == active ? col : col.darker(0.35f));
            g.fillEllipse(Rectangle<float>(14.f, 14.f).withCentre(c));
            g.setColour(Colours::black.withAlpha(0.8f));
            g.setFont(FontOptions(9.5f, Font::bold));
            g.drawText(String(static_cast<int>(b) + 1), Rectangle<float>(14.f, 14.f).withCentre(c), Justification::centred);
        }
        // the active band's values
        auto foot = r.reduced(12.f, 4.f).removeFromBottom(18.f);
        g.setFont(FontOptions(11.5f));
        g.setColour(dim);
        if (active >= 0 && active < static_cast<int>(shown.size())) {
            const auto& b = shown[static_cast<size_t>(active)];
            const char* modes[3] = {"Stereo", "Mid", "Side"};
            g.drawText("Band " + String(active + 1) + "   " + (b.freq < 1000 ? String(b.freq, 0) + " Hz" : String(b.freq / 1000.f, 2) + " kHz")
                           + "   " + (usesGain(b.type) ? String(b.gainDb, 1) + " dB   " : String()) + "Q " + String(b.q, 2) + "   "
                           + modes[std::clamp<int>(b.mode, 0, 2)] + (b.dynamic ? "   dynamic" : ""),
                       foot, Justification::centredLeft);
        } else {
            g.drawText("Drag a band: frequency and gain. Wheel: Q. Teal: what this track gives up for the group.", foot,
                       Justification::centredLeft, true);
        }
    }
    void mouseDown(const MouseEvent& e) override {
        dragging = bandAt(e.position);
        if (dragging >= 0) {
            active = dragging;
            startFreq = shown[static_cast<size_t>(dragging)].freq;
            startGain = shown[static_cast<size_t>(dragging)].gainDb;
        }
        repaint();
    }
    void mouseDrag(const MouseEvent& e) override {
        if (dragging < 0 || !valid) return;
        // relative to where the band was: a band beyond the picture's scale keeps its gain until moved
        auto& b = shown[static_cast<size_t>(dragging)];
        const auto d = e.position - e.mouseDownPosition;
        b.freq = static_cast<float>(hzOfX(xOfHz(startFreq, plot) + d.x, plot));
        if (usesGain(b.type))
            b.gainDb = static_cast<float>(std::clamp(startGain - kRange * d.y / (plot.getHeight() * 0.5f), -24.0, 24.0));
        const auto now = Time::getMillisecondCounter();
        if (now - lastSent > 40) {   // at most 25 edits a second over the link
            send(dragging, b);
            lastSent = now;
        }
        repaint();
    }
    void mouseUp(const MouseEvent&) override {
        if (dragging >= 0 && valid) send(dragging, shown[static_cast<size_t>(dragging)]);
        dragging = -1;
    }
    void mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& w) override {
        const int b = bandAt(e.position);
        if (b < 0 || !valid) return;
        active = b;
        auto& band = shown[static_cast<size_t>(b)];
        band.q = std::clamp(band.q * (w.deltaY > 0 ? 1.15f : 1.f / 1.15f), 0.01f, 20.f);   // the parameter's range
        view.sendParam(info.uuid, params::bandId(b, "q"), band.q);
        repaint();
    }

private:
    Point<float> handle(const group::DisplayBand& b) const {
        return {xOfHz(b.freq, plot), usesGain(b.type) ? yOfDb(b.gainDb, plot, kRange) : plot.getCentreY()};
    }
    int bandAt(Point<float> p) const {
        for (int b = static_cast<int>(shown.size()) - 1; b >= 0; --b)
            if (shown[static_cast<size_t>(b)].on && handle(shown[static_cast<size_t>(b)]).getDistanceFrom(p) < 9.f) return b;
        return -1;
    }
    void send(int b, const group::DisplayBand& band) {
        view.sendParam(info.uuid, params::bandId(b, "freq"), band.freq);
        if (usesGain(band.type)) view.sendParam(info.uuid, params::bandId(b, "gain"), band.gainDb);
    }
    GroupView& view;
    MemberInfo info;
    bool valid = false;
    std::vector<group::DisplayBand> shown;
    Rectangle<float> plot;
    int dragging = -1, active = -1;
    uint32 lastSent = 0;
    TextButton listen{"Listen"};
    double startFreq = 1000.0, startGain = 0.0;
};

// ---- the view -----------------------------------------------------------------------------------------------------
GroupView::GroupView(OndasProcessor& p) : proc(p) {
    title.setText("Group", dontSendNotification);
    title.setFont(FontOptions(20.f, Font::bold));
    title.setColour(Label::textColourId, text);
    status.setColour(Label::textColourId, dim);
    status.setFont(FontOptions(12.5f));
    impactLabel.setText("Impact", dontSendNotification);
    impactLabel.setColour(Label::textColourId, dim);
    for (auto* c : {&title, &status, &impactLabel}) addAndMakeVisible(*c);

    groupBox.setTextWhenNothingSelected("No group");
    groupBox.onChange = [this] { joinFromCombo(); };
    addAndMakeVisible(groupBox);
    createButton.setTooltip("Create a new group with this track in it.");
    createButton.onClick = [this] { createGroup(); };
    learnButton.getProperties().set(kPrimary, true);
    learnButton.setTooltip("Start (or stop) learning on every track of the group. It does not switch the Smart correction on.");
    learnButton.onClick = [this] { learnAll(); };
    dissolveButton.setTooltip("Take every track out of the group.");
    dissolveButton.onClick = [this] { dissolve(); };
    for (auto* b : {&createButton, &learnButton, &dissolveButton}) addAndMakeVisible(*b);

    impact.setSliderStyle(Slider::LinearHorizontal);
    impact.setTextBoxStyle(Slider::TextBoxRight, false, 52, 20);
    impact.setTooltip("How much this track follows its group response.");
    impactAttachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc.state, params::kGroupImpact, impact);
    addAndMakeVisible(impact);
    depthLabel.setText("Depth", dontSendNotification);
    depthLabel.setColour(Label::textColourId, dim);
    addAndMakeVisible(depthLabel);
    depth.setSliderStyle(Slider::LinearHorizontal);
    depth.setTextBoxStyle(Slider::TextBoxRight, false, 52, 20);
    depth.setTooltip("Depth of the whole group: scales every track's cut (0 to 200 %). Set on every track of the group.");
    depthAttachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc.state, params::kGroupDepth, depth);
    depth.onDragEnd = [this] { sendDepth(); };
    depth.onValueChange = [this] { if (!depth.isMouseButtonDown()) sendDepth(); };
    addAndMakeVisible(depth);
    dynamicToggle.setTooltip("The cut follows, band by band, how much the tracks it makes room for play at each moment "
                             "(off: it stays in place, at the strength of their usual clash).");
    dynamicAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(proc.state, params::kGroupDynamic, dynamicToggle);
    addAndMakeVisible(dynamicToggle);

    for (int i = 0; i < 4; ++i) {
        rows[static_cast<size_t>(i)] = std::make_unique<Row>(i, [this](int r, const String& u) { dropped(r, u); });
        rowsContent.addAndMakeVisible(*rows[static_cast<size_t>(i)]);
    }
    rowsViewport.setViewedComponent(&rowsContent, false);
    rowsViewport.setScrollBarsShown(true, false);
    rowsViewport.setScrollBarThickness(8);
    addAndMakeVisible(rowsViewport);
    mineEq = std::make_unique<MiniEq>(*this);
    otherEq = std::make_unique<MiniEq>(*this);
    addAndMakeVisible(*mineEq);
    addAndMakeVisible(*otherEq);
    setComponentID("groupview");
    refresh();
    startTimerHz(4);
}

GroupView::~GroupView() { stopTimer(); }

int GroupView::localGroup() const {
    const bool on = proc.state.getRawParameterValue(params::kGroupOn)->load() > 0.5f;
    return on ? static_cast<int>(proc.state.getRawParameterValue(params::kGroupId)->load()) : -1;
}

unmask::Layer GroupView::localLayer() const {
    return static_cast<unmask::Layer>(std::clamp(static_cast<int>(proc.state.getRawParameterValue(params::kGroupLayer)->load()), 0, 2));
}

const MemberInfo* GroupView::findMember(const group::Uuid& u) const {
    const auto it = std::find_if(instances.begin(), instances.end(), [&](const MemberInfo& m) { return m.uuid == u; });
    return it == instances.end() ? nullptr : &*it;
}

void GroupView::send(const group::Uuid& target, Command::Action a, int grp, unmask::Layer layer, bool value) {
    Command c;
    c.target = target;
    c.action = a;
    c.group = grp;
    c.layer = layer;
    c.value = value;
    proc.getSmart().sendGroupCommand(c);   // to this instance too: applied by the processor's timer
}

void GroupView::sendParam(const group::Uuid& target, const String& id, float value) {
    Command c;
    c.target = target;
    c.action = Command::Action::SetParam;
    c.param = id.toStdString();
    c.paramValue = value;
    proc.getSmart().sendGroupCommand(c);
}

void GroupView::sendDepth() {
    const int g = localGroup();
    for (const auto& m : instances)
        if (m.group == g && g >= 0 && !m.self) sendParam(m.uuid, params::kGroupDepth, static_cast<float>(depth.getValue()));
}

bool GroupView::isListened(const group::Uuid& u) const {
    if (u == proc.getSmart().instanceId()) return proc.state.getRawParameterValue(params::kGroupListen)->load() > 0.5f;
    return listenOn && u == listenTarget;
}

void GroupView::setListen(const group::Uuid& target, bool on) {
    // one track at a time: the one heard before stops
    const int g = localGroup();
    for (const auto& m : instances)
        if (m.group == g && g >= 0 && (m.uuid == target || isListened(m.uuid)))
            sendParam(m.uuid, params::kGroupListen, on && m.uuid == target ? 1.f : 0.f);
    listenTarget = target;
    listenOn = on;
}

void GroupView::select(const group::Uuid& u) {
    selected = u;
    hasSelection = true;
    lastSignature.clear();
    refresh();
}

void GroupView::dropped(int rowIndex, const String& uuid) {
    const auto it = std::find_if(instances.begin(), instances.end(), [&](const MemberInfo& m) { return uuidText(m.uuid) == uuid; });
    if (it == instances.end()) return;
    const int g = localGroup();
    if (rowIndex == 3) {
        if (it->group >= 0) send(it->uuid, Command::Action::Leave);
    } else if (g >= 0) {
        send(it->uuid, Command::Action::Assign, g, static_cast<unmask::Layer>(rowIndex));
    }
}

void GroupView::joinFromCombo() {
    const int id = groupBox.getSelectedId();
    const auto self = proc.getSmart().instanceId();
    if (id == 1) send(self, Command::Action::Leave);
    else if (id >= 2 && id - 2 != localGroup()) send(self, Command::Action::Assign, id - 2, localLayer());
}

void GroupView::createGroup() {
    std::array<bool, group::kGroups> used{};
    for (const auto& m : instances)
        if (m.group >= 0 && !m.self) used[static_cast<size_t>(m.group)] = true;
    for (int g = 0; g < group::kGroups; ++g)
        if (!used[static_cast<size_t>(g)]) {
            send(proc.getSmart().instanceId(), Command::Action::Assign, g, localLayer());
            return;
        }
    status.setText("All 8 groups are in use.", dontSendNotification);
}

void GroupView::learnAll() {
    const int g = localGroup();
    bool anyLearning = false;
    for (const auto& m : instances) anyLearning |= m.group == g && m.learning;
    for (const auto& m : instances)
        if (m.group == g) send(m.uuid, Command::Action::Learn, -1, unmask::Layer::Middle, !anyLearning);
}

void GroupView::dissolve() {
    const int g = localGroup();
    int n = 0;
    for (const auto& m : instances) n += m.group == g ? 1 : 0;
    // every track leaves and its cut goes: asked first
    auto options = MessageBoxOptions::makeOptionsOkCancel(MessageBoxIconType::NoIcon, "Dissolve group " + groupLetter(g) + "?",
                                                          String(n) + (n == 1 ? " track leaves" : " tracks leave")
                                                              + " the group and their group cuts are removed. Rejoining needs a new "
                                                                "Learn all.",
                                                          "Dissolve", "Cancel", this);
    AlertWindow::showAsync(options, [sp = SafePointer<GroupView>(this), g](int result) {
        if (!sp || result != 1) return;
        for (const auto& m : sp->instances)
            if (m.group == g) sp->send(m.uuid, Command::Action::Leave);
    });
}

void GroupView::timerCallback() {
    if (!isDragAndDropActive()) refresh();
}

void GroupView::refresh() {
    instances = proc.getSmart().groupInstances();
    const int g = localGroup();
    // the mini EQs: this track, and the selected one (else the first other member)
    const MemberInfo* self = instances.empty() ? nullptr : &instances.front();
    if (hasSelection && !findMember(selected)) hasSelection = false;
    if (!hasSelection)
        for (const auto& m : instances)
            if (!m.self && m.group == g && g >= 0) {
                selected = m.uuid;
                hasSelection = true;
                break;
            }
    mineEq->setMember(self);
    otherEq->setMember(hasSelection ? findMember(selected) : nullptr);

    // the cards only rebuild when something they show changes (no lost hover); their pictures repaint
    String sig = String(g) + uuidText(selected);
    for (const auto& m : instances)
        sig << "|" << uuidText(m.uuid) << m.name << m.group << static_cast<int>(m.layer) << int(m.leader) << int(m.learning)
            << int(m.hasObservation) << (m.display ? String(m.display->seq) : String());
    if (sig == lastSignature) return;
    lastSignature = sig;

    std::array<int, group::kGroups> count{};
    for (const auto& m : instances)
        if (m.group >= 0) ++count[static_cast<size_t>(m.group)];
    groupBox.clear(dontSendNotification);
    groupBox.addItem("No group", 1);
    for (int k = 0; k < group::kGroups; ++k)
        groupBox.addItem("Group " + groupLetter(k)
                             + (count[static_cast<size_t>(k)] ? "  (" + String(count[static_cast<size_t>(k)]) + " tracks)" : String()),
                         k + 2);
    groupBox.setSelectedId(g >= 0 ? g + 2 : 1, dontSendNotification);

    std::array<std::vector<MemberInfo>, 4> byRow;
    String leader;
    bool anyLearning = false;
    for (const auto& m : instances) {
        if (m.group < 0) byRow[3].push_back(m);
        else if (m.group == g) {
            byRow[static_cast<size_t>(std::clamp(static_cast<int>(m.layer), 0, 2))].push_back(m);
            if (m.leader) leader = displayName(m);
            anyLearning |= m.learning;
        }
    }
    for (size_t r = 0; r < 4; ++r) {   // stable order: by arrival in the group, then name
        std::sort(byRow[r].begin(), byRow[r].end(), [](const MemberInfo& a, const MemberInfo& b) {
            return a.joinedAtMs != b.joinedAtMs ? a.joinedAtMs < b.joinedAtMs : displayName(a) < displayName(b);
        });
        rows[r]->setCards(*this, byRow[r], selected, hasSelection);
    }

    const bool grouped = g >= 0;
    {   // a track joined: it takes the group's depth
        size_t members = 0;
        for (const auto& m : instances) members += m.group == g && g >= 0 ? 1 : 0;
        if (members > membersSeen) sendDepth();
        membersSeen = members;
    }
    if (grouped) {
        const auto n = byRow[0].size() + byRow[1].size() + byRow[2].size();
        status.setText("Group " + groupLetter(g) + ", " + String(n) + (n == 1 ? " track" : " tracks")
                           + (leader.isNotEmpty() ? ", leader " + leader : String())
                           + (n < 2 ? ". Add tracks to start unmasking." : ". Front keeps its space, back makes room."),
                       dontSendNotification);
    } else {
        status.setText("This track is not in a group. Create a new group or join one.", dontSendNotification);
    }
    learnButton.setButtonText(anyLearning ? "Stop learning" : "Learn all");
    for (auto* c : std::initializer_list<Component*>{&learnButton, &dissolveButton, &impact, &impactLabel, &depth, &depthLabel, &dynamicToggle, rows[0].get(),
                                                     rows[1].get(), rows[2].get()})
        c->setVisible(grouped);
    createButton.setVisible(!grouped);
    resized();
}

void GroupView::paint(Graphics& g) {
    g.fillAll(background);
    g.setColour(divider.isEmpty() ? Colours::transparentBlack : palette::divider);
    g.fillRect(divider);
}

void GroupView::resized() {
    auto r = getLocalBounds().reduced(14, 10);
    auto left = r.removeFromLeft(static_cast<int>(r.getWidth() * 0.5f));
    divider = Rectangle<int>(left.getRight() + 6, r.getY(), 1, r.getHeight());
    r.removeFromLeft(12);
    // right: the two mini EQs
    const int h = (r.getHeight() - 8) / 2;
    mineEq->setBounds(r.removeFromTop(h));
    r.removeFromTop(8);
    otherEq->setBounds(r);
    // left: header, then the layers (scrolling)
    auto top = left.removeFromTop(30);
    title.setBounds(top.removeFromLeft(72));
    const bool grouped = rows[0]->isVisible();
    if (!grouped) {
        createButton.setBounds(top.removeFromRight(136).withSizeKeepingCentre(136, 26));
        top.removeFromRight(6);
    }
    groupBox.setBounds(top.removeFromRight(std::min(170, top.getWidth())).withSizeKeepingCentre(std::min(170, top.getWidth()), 26));
    status.setBounds(left.removeFromTop(22));
    left.removeFromTop(4);
    if (grouped) {
        auto c = left.removeFromTop(26);
        learnButton.setBounds(c.removeFromLeft(96));
        c.removeFromLeft(6);
        dissolveButton.setBounds(c.removeFromLeft(112));
        c.removeFromLeft(10);
        if (c.getWidth() < 260) {   // narrow: Impact and Dynamic on their own line
            left.removeFromTop(6);
            c = left.removeFromTop(24);
        }
        dynamicToggle.setBounds(c.removeFromRight(toggleWidth(dynamicToggle)));
        c.removeFromRight(8);
        impactLabel.setBounds(c.removeFromLeft(48));
        impact.setBounds(c);
        left.removeFromTop(6);
        auto d = left.removeFromTop(24);   // the group's depth, on its own line
        depthLabel.setBounds(d.removeFromLeft(48));
        depth.setBounds(d.withTrimmedRight(toggleWidth(dynamicToggle) + 8));
        left.removeFromTop(8);
    }
    rowsViewport.setBounds(left);
    const int w = left.getWidth() - (rowsViewport.getHeight() < 10 ? 0 : 10);
    int y = 0;
    for (size_t i = 0; i < 4; ++i) {
        if (!rows[i]->isVisible()) continue;
        if (i == 3 && grouped) y += 4;
        const int rh = rows[i]->heightFor(w);
        rows[i]->setBounds(0, y, w, rh);
        y += rh + 6;
    }
    rowsContent.setSize(w, std::max(0, y - 6));
    repaint();
}

} // namespace ondas::ui
