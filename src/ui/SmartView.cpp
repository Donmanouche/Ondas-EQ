// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/SmartView.h"

#include "dsp/Match.h"
#include "plugin/PluginProcessor.h"
#include "plugin/ProfileStore.h"
#include "plugin/ReferenceLibrary.h"
#include "ui/Look.h"
#include "ui/TargetBrowser.h"

namespace ondas::ui {
using namespace juce;
using namespace palette;

namespace {
constexpr double kSpectrumOffsetDb = 5.0, kSpectrumScale = 0.35;   // spectra drawn at reduced scale, above the 0 dB line
constexpr float kLaneRow = 14.f;

double meanDb(const std::vector<double>& v) {
    double a = 0;
    int n = 0;
    for (int i = 0; i < match::kPoints; ++i) {
        const double f = match::gridHz(i);
        if (f < 40.0 || f > 16000.0) continue;
        a += v[static_cast<size_t>(i)];
        ++n;
    }
    return n ? a / n : 0.0;
}
double halfWidthOctaves(double width) { return 1.30 + 0.049 * width; }   // where a zone's weight falls to one half
String hzText(double f) { return f < 1000.0 ? String(roundToInt(f)) + " Hz" : (f < 10000.0 ? String(f / 1000.0, 1) : String(roundToInt(f / 1000.0))) + " kHz"; }
} // namespace

void SmartView::Fine::paint(Graphics& g) {
    const auto r = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(panel);
    g.fillRoundedRectangle(r, 8.f);
    g.setColour(line);
    g.drawRoundedRectangle(r, 8.f, 0.75f);
}

void SmartView::setupKnob(Knob& k, const char* id, const String& name, bool bipolar) {
    k.slider.setTextBoxStyle(Slider::TextBoxBelow, false, 70, 16);
    if (bipolar) k.slider.getProperties().set(kBipolar, true);
    k.label.setText(name, dontSendNotification);
    k.label.setJustificationType(Justification::centred);
    k.label.setFont(FontOptions(11.5f));
    k.label.setColour(Label::textColourId, dim);
    k.attachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc.state, id, k.slider);
}

void SmartView::setupToggle(Toggle& t, const char* id, const String& name) {
    t.button.setButtonText(name);
    t.attachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(proc.state, id, t.button);
}

SmartView::SmartView(OndasProcessor& p) : proc(p) {
    // header
    learn.getProperties().set(kPrimary, true);
    learn.setClickingTogglesState(true);
    learn.setTooltip("Measures the track: press, play the part to match, press again. Used by both targets.");
    learnAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(proc.state, params::kSmartLearn, learn);
    targetLabel.setText("Target", dontSendNotification);
    targetLabel.setColour(Label::textColourId, dim);
    targetLabel.setJustificationType(Justification::centredRight);
    targetButton.setTooltip("Chooses the target: a style, a genre, a profile, analysis files or your references.");
    targetButton.onClick = [this] { openBrowser(); };
    moreButton.setTooltip("The input (from a file), tagging the references with styles.");
    moreButton.onClick = [this] { showMoreMenu(); };
    setupToggle(on, params::kSmartOn, "On");
    for (Component* c : {static_cast<Component*>(&learn), static_cast<Component*>(&targetLabel), static_cast<Component*>(&targetButton),
                         static_cast<Component*>(&moreButton), static_cast<Component*>(&on.button)})
        addAndMakeVisible(c);

    // graph
    viewMid.setConnectedEdges(Button::ConnectedOnRight);
    viewSide.setConnectedEdges(Button::ConnectedOnLeft);
    viewMid.onClick = [this] { channel = 0; refresh(); };
    viewSide.onClick = [this] { channel = 1; refresh(); };
    addAndMakeVisible(viewMid);
    addAndMakeVisible(viewSide);
    sameScale.setClickingTogglesState(true);
    sameScale.setTooltip("Draws the input and the target at the correction's scale (off: reduced, above the 0 dB line).");
    sameScale.onClick = [this] { repaint(); };
    addAndMakeVisible(sameScale);
    {   // the correction's scale, as on the EQ tab
        const double ranges[3] = {12.0, 18.0, 30.0};
        for (int i = 0; i < 3; ++i) {
            auto& b = rangeButtons[i];
            b.setButtonText(String::fromUTF8("\xc2\xb1") + String(static_cast<int>(ranges[i])));
            b.setClickingTogglesState(true);
            b.setRadioGroupId(9101);
            b.setConnectedEdges(i == 0 ? Button::ConnectedOnRight : i == 1 ? Button::ConnectedOnLeft | Button::ConnectedOnRight : Button::ConnectedOnLeft);
            b.setTooltip("Scale of the correction (dB). It does not change the sound.");
            b.onClick = [this, r = ranges[i]] {
                rangeDb = r;
                repaint();
            };
            addAndMakeVisible(b);
        }
        rangeButtons[1].setToggleState(true, dontSendNotification);
    }

    // controls
    setupKnob(amount, params::kSmartAmount, "Amount");
    setupKnob(smoothing, params::kMatchSmooth, "Smoothing");
    setupKnob(shift, params::kMatchShift, "Shift", true);
    setupKnob(dynamicTime, params::kMatchSpeed, "Time");
    setupToggle(autoShift, params::kMatchAutoShift, "Auto");
    setupToggle(dynamic, params::kMatchDynamic, "Dynamic");
    amount.slider.setTooltip("How much of the correction is applied.");
    smoothing.slider.setTooltip("Frequency smoothing of the correction.");
    shift.slider.setTooltip("Moves the target in pitch (semitones).");
    autoShift.button.setTooltip("Moves the target up (0 to 12 semitones) to where it matches the input best.");
    dynamic.button.setTooltip("Follows the input continuously instead of the learnt spectrum.");
    dynamicTime.slider.setTooltip("Time window of the dynamic mode.");
    autoValue.setColour(Label::textColourId, dim);
    autoValue.setFont(FontOptions(11.5f));
    phaseLabel.setText("Phase", dontSendNotification);
    phaseLabel.setColour(Label::textColourId, dim);
    phaseLabel.setFont(FontOptions(11.5f));
    phaseMin.setConnectedEdges(Button::ConnectedOnRight);
    phaseLinear.setConnectedEdges(Button::ConnectedOnLeft);
    phaseMin.setTooltip("Minimum phase: no latency.");
    phaseLinear.setTooltip("Linear phase: no phase shift, adds latency.");
    phaseMin.onClick = [this] { setParam(params::kMatchMinPhase, 1.f); };
    phaseLinear.onClick = [this] { setParam(params::kMatchMinPhase, 0.f); };
    for (auto* k : {&amount, &smoothing, &shift, &dynamicTime}) {
        addAndMakeVisible(k->slider);
        addAndMakeVisible(k->label);
    }
    for (Component* c : {static_cast<Component*>(&autoShift.button), static_cast<Component*>(&dynamic.button),
                         static_cast<Component*>(&autoValue), static_cast<Component*>(&phaseLabel), static_cast<Component*>(&phaseMin),
                         static_cast<Component*>(&phaseLinear)})
        addAndMakeVisible(c);

    // footer
    status.setColour(Label::textColourId, dim);
    status.setFont(FontOptions(12.f));
    fineButton.setClickingTogglesState(true);
    fineButton.onClick = [this] {
        fine.setVisible(fineButton.getToggleState());
        resized();
    };
    saveButton.setTooltip("Saves the references' average spectrum as a profile (listed in new instances).");
    saveButton.onClick = [this] { saveProfile(); };
    toBands.setTooltip("Writes the correction into free EQ bands (bells and shelves) and turns Smart off. Shows the result "
                       "first; it can be undone.");
    toBands.onClick = [this] { toEqBands(); };
    for (Component* c : {static_cast<Component*>(&status), static_cast<Component*>(&fineButton), static_cast<Component*>(&saveButton),
                         static_cast<Component*>(&toBands)})
        addAndMakeVisible(c);

    // fine tuning
    setupToggle(refLevel, params::kMatchRefLevel, "Reference level");
    setupToggle(msDomain, params::kMatchMs, "Mid/Side domain");
    setupToggle(indivRef, params::kMatchIndivRef, "Separate reference channels");
    setupToggle(indivInput, params::kMatchIndivInput, "Separate input channels");
    setupToggle(useModel, params::kSmartModel, "Trained model (profile target)");
    useModel.button.setTooltip(proc.modelDescription().isEmpty()
                                   ? String("No trained model installed (") + ProfileStore::modelFile().getFullPathName() + ")."
                                   : "Model: " + proc.modelDescription() + ". Off: the rule-based correction.");
    refLevel.button.setTooltip("After the correction, brings the output to the reference's loudness (K-weighted): the level of "
                               "the reference's master. Reference and analysis targets only; the correction itself always "
                               "compares the shapes, levels aligned.");
    msDomain.button.setTooltip("Corrects Mid and Side (off: Left and Right).");
    setupKnob(avgMax, params::kMatchAvgMax, "Average to peak");
    setupKnob(analytical, params::kMatchAnalytical, "Analytical");
    setupKnob(quality, params::kMatchQuality, "Quality");
    setupKnob(sideMin, params::kMatchFMinSide, "Side low limit");
    setupKnob(sideMax, params::kMatchFMaxSide, "Side high limit");
    avgMax.slider.setTooltip("Compares average spectra (0 %) or loudest moments (100 %).");
    analytical.slider.setTooltip("Smoothing that keeps the proportions of the strongest frequencies.");
    quality.slider.setTooltip("Filter length: higher is finer in the low end.");
    for (auto* t : {&refLevel, &msDomain, &indivRef, &indivInput, &useModel}) fine.addAndMakeVisible(t->button);
    for (auto* k : {&avgMax, &analytical, &quality, &sideMin, &sideMax}) {
        fine.addAndMakeVisible(k->slider);
        fine.addAndMakeVisible(k->label);
    }
    addChildComponent(fine);

    setComponentID("smartview");
    refresh();
    startTimerHz(10);
}

SmartView::~SmartView() {
    stopTimer();
    browser.reset();
}

// ---- parameters ---------------------------------------------------------------------------------------------
float SmartView::paramValue(const String& id) const {
    const auto* v = proc.state.getRawParameterValue(id);
    return v ? v->load() : 0.f;
}

void SmartView::setParam(const String& id, float plain, bool gesture) {
    if (auto* prm = proc.state.getParameter(id)) {
        if (gesture) prm->beginChangeGesture();
        prm->setValueNotifyingHost(prm->convertTo0to1(plain));
        if (gesture) prm->endChangeGesture();
    }
}

void SmartView::showMessage(const String& text) {
    message = text;
    messageUntil = Time::getMillisecondCounter() + 7000;
    refresh();
}

// ---- refresh ------------------------------------------------------------------------------------------------
void SmartView::timerCallback() { refresh(); }

void SmartView::refresh() {
    const auto v = proc.getMatch().view();
    profileTarget = paramValue(params::kSmartTarget) < 0.5f;
    midSide = v.midSide;
    const bool isOn = paramValue(params::kSmartOn) > 0.5f, learning = paramValue(params::kSmartLearn) > 0.5f;

    // header
    String learnText = "Learn";
    const int limit = proc.learnLimitSeconds.load();
    if (learning) learnText = "Learning " + String(static_cast<int>(proc.learnPassSeconds())) + (limit > 0 ? " / " + String(limit) : String()) + " s";
    // after a pass: the length played (the analysis lags its last window behind, about a second short); from a saved
    // project: what was learnt
    const double learntSeconds = proc.learnPassSeconds() > 0.5 ? proc.learnPassSeconds() : v.inputSeconds;
    if (!learning && v.inputLearnt) learnText = "Learnt " + String(roundToInt(learntSeconds)) + " s";
    if (learn.getButtonText() != learnText) learn.setButtonText(learnText);
    String refsText = v.references.isEmpty() ? String("Choose a target...")
                      : v.style.isNotEmpty()      ? v.style
                      : v.references.size() == 1  ? v.references[0]
                                                  : v.references[0] + " and " + String(v.references.size() - 1) + " more";
    const auto names = proc.profileStore.names();
    const int pi = std::clamp(static_cast<int>(paramValue(params::kSmartProfile)), 0, std::max(0, names.size() - 1));
    String profileText = names.isEmpty() ? String("Profile") : names[pi];
    if (const auto rn = proc.runtimeProfileName(); rn.isNotEmpty()) profileText = rn;
    profileText = profileLabel(profileText);
    const String targetText = (profileTarget ? profileText : refsText) + String(CharPointer_UTF8("  \xe2\x96\xbe"));
    if (targetButton.getButtonText() != targetText) targetButton.setButtonText(targetText);

    // graph data
    for (int c = 0; c < 2; ++c) {
        inputDb[static_cast<size_t>(c)] = v.input[static_cast<size_t>(c)];
        targetDb[static_cast<size_t>(c)] = v.reference[static_cast<size_t>(c)];
        curveDb[static_cast<size_t>(c)] = isOn || v.hasInput ? v.curve[static_cast<size_t>(c)] : std::vector<double>{};
        heardDb[static_cast<size_t>(c)] = isOn ? v.heard[static_cast<size_t>(c)] : std::vector<double>{};
    }
    levelDb = v.levelDb;
    {   // the second channel's limits: Side, or Right in the Left/Right domain
        const String second = midSide ? "Side" : "Right";
        sideMin.label.setText(second + " low limit", dontSendNotification);
        sideMax.label.setText(second + " high limit", dontSendNotification);
    }
    viewMid.setButtonText(midSide ? "Mid" : "Left");
    viewSide.setButtonText(midSide ? "Side" : "Right");
    viewMid.setToggleState(channel == 0, dontSendNotification);
    viewSide.setToggleState(channel == 1, dontSendNotification);

    // controls
    const bool autoOn = paramValue(params::kMatchAutoShift) > 0.5f;
    autoValue.setText(autoOn && v.hasReference && v.hasInput ? (v.autoShiftSemitones >= 0 ? "+" : "") + String(v.autoShiftSemitones, 2) + " st"
                                                             : String(),
                      dontSendNotification);
    const bool minimum = paramValue(params::kMatchMinPhase) > 0.5f;
    phaseMin.setToggleState(minimum, dontSendNotification);
    phaseLinear.setToggleState(!minimum, dontSendNotification);
    dynamicTime.slider.setEnabled(paramValue(params::kMatchDynamic) > 0.5f);
    if (saveButton.isVisible() == profileTarget) {
        saveButton.setVisible(!profileTarget);
        resized();
    }
    const bool canUndo = proc.canUndoMatchBands() && Time::getMillisecondCounter() < undoUntil;
    toBands.setButtonText(canUndo ? "Undo bands" : "To EQ bands");
    toBands.setEnabled(canUndo || (v.hasReference && v.hasInput));

    // status
    String st;
    const String targetName = profileTarget ? profileText
                                            : v.style.isNotEmpty() ? v.style
                                            : (v.references.isEmpty() ? String() : v.references.joinIntoString(", "));
    if (Time::getMillisecondCounter() < messageUntil) st = message;
    else if (v.busy || v.status.isNotEmpty()) st = v.status;
    else if (!profileTarget && v.references.isEmpty())
        st = "Choose a target: a style, a genre, a profile, analysis files or reference tracks.";
    else if (!v.hasInput) st = "Press Learn and play the track to measure it, or load the input from a file.";
    else {
        const String from = v.inputLearnt ? String(roundToInt(learntSeconds)) + " s of input" : "the input file " + v.inputLabel;
        st = (isOn ? "Correcting toward " : "Off. Turn it on to correct toward ") + targetName + ", from " + from
             + (profileTarget && proc.modelInUse() ? ", with the trained model." : ".");
        if (paramValue(params::kMatchDynamic) > 0.5f) st = (isOn ? "Following the input toward " : "Off. Dynamic, toward ") + targetName + ".";
        if (!profileTarget && paramValue(params::kMatchRefLevel) > 0.5f && std::abs(v.levelDb) >= 0.05)
            st << " Reference level: " << (v.levelDb > 0 ? "+" : "") << String(v.levelDb, 1) << " dB.";
    }
    if (status.getText() != st) status.setText(st, dontSendNotification);
    repaint(plot.getUnion(lane).getUnion(legend).expanded(4).toNearestInt());
}

// ---- layout -------------------------------------------------------------------------------------------------
void SmartView::resized() {
    auto r = getLocalBounds().reduced(14, 10);
    // header
    auto top = r.removeFromTop(28);
    learn.setBounds(top.removeFromLeft(124));
    top.removeFromLeft(14);
    on.button.setBounds(top.removeFromRight(toggleWidth(on.button)));
    top.removeFromRight(14);
    for (int i = 2; i >= 0; --i) rangeButtons[i].setBounds(top.removeFromRight(40).withSizeKeepingCentre(40, 24));
    top.removeFromRight(8);
    targetLabel.setBounds(top.removeFromLeft(50));
    top.removeFromLeft(6);
    targetButton.setBounds(top.removeFromLeft(std::min(380, top.getWidth() - 90)));
    top.removeFromLeft(8);
    moreButton.setBounds(top.removeFromLeft(64));
    r.removeFromTop(8);

    // footer (small buttons)
    auto foot = r.removeFromBottom(22);
    toBands.setBounds(foot.removeFromRight(92).withSizeKeepingCentre(92, 20));
    foot.removeFromRight(6);
    if (saveButton.isVisible()) {
        saveButton.setBounds(foot.removeFromRight(104).withSizeKeepingCentre(104, 20));
        foot.removeFromRight(6);
    }
    fineButton.setBounds(foot.removeFromRight(86).withSizeKeepingCentre(86, 20));
    foot.removeFromRight(10);
    status.setBounds(foot);
    r.removeFromBottom(6);

    // controls, grouped by role
    auto row = r.removeFromBottom(92);
    r.removeFromBottom(8);
    auto place = [](SmartView::Knob& k, Rectangle<int> cell) {
        k.label.setBounds(cell.removeFromBottom(14));
        k.slider.setBounds(cell);
    };
    const int widths[5] = {130, 110, 200, 210, 180};   // scaled to the width
    const float scale = row.getWidth() / 830.f;
    for (int gi = 0; gi < 5; ++gi)
        groups[static_cast<size_t>(gi)] = gi == 4 ? row : row.removeFromLeft(static_cast<int>(widths[gi] * scale));
    place(amount, groups[0].reduced(10, 0));
    {
        place(smoothing, groups[1].reduced(8, 10));
    }
    {
        auto g2 = groups[2].reduced(8, 10);
        place(shift, g2.removeFromLeft(66));
        g2.removeFromLeft(6);
        auto col = g2.withSizeKeepingCentre(g2.getWidth(), 44);
        autoShift.button.setBounds(col.removeFromTop(22).withWidth(toggleWidth(autoShift.button)));
        autoValue.setBounds(col.withTrimmedLeft(30));
    }
    {
        auto g3 = groups[3].reduced(10, 10);
        place(dynamicTime, g3.removeFromRight(std::clamp(g3.getWidth() - toggleWidth(dynamic.button), 44, 66)));
        const int tw = std::min(toggleWidth(dynamic.button), g3.getWidth());
        dynamic.button.setBounds(g3.removeFromLeft(tw).withSizeKeepingCentre(tw, 24));
    }
    {
        auto g4 = groups[4].reduced(16, 0).withSizeKeepingCentre(std::min(200, groups[4].getWidth() - 32), 48);
        phaseLabel.setBounds(g4.removeFromTop(20));
        auto seg = g4.removeFromTop(24);
        phaseMin.setBounds(seg.removeFromLeft(seg.getWidth() / 2));
        phaseLinear.setBounds(seg);
    }

    // graph: plot, weight lane, legend row
    auto graph = r.toFloat();
    legend = graph.removeFromBottom(24.f);
    lane = graph.removeFromBottom(2.f * kLaneRow + 8.f).reduced(0.f, 2.f);
    plot = graph.reduced(0.f, 2.f);
    auto leg = legend.toNearestInt();
    viewSide.setBounds(leg.removeFromRight(54).withSizeKeepingCentre(54, 20));
    viewMid.setBounds(leg.removeFromRight(54).withSizeKeepingCentre(54, 20));
    leg.removeFromRight(8);
    sameScale.setBounds(leg.removeFromRight(86).withSizeKeepingCentre(86, 20));
    if (browser) browser->setBounds(getLocalBounds());

    // fine tuning panel over the bottom of the graph
    auto f = Rectangle<int>(static_cast<int>(plot.getX()) + 40, static_cast<int>(lane.getBottom()) - 144,
                            static_cast<int>(plot.getWidth()) - 80, 142);
    fine.setBounds(f);
    auto fr = fine.getLocalBounds().reduced(12, 8);
    auto tcol = fr.removeFromLeft(230);
    for (auto* t : {&refLevel, &msDomain, &indivRef, &indivInput, &useModel}) t->button.setBounds(tcol.removeFromTop(25));
    const int kw = fr.getWidth() / 5;
    for (auto* k : {&avgMax, &analytical, &quality, &sideMin, &sideMax}) {
        auto cell = fr.removeFromLeft(kw).reduced(4, 6);
        k->label.setBounds(cell.removeFromBottom(14));
        k->slider.setBounds(cell.withSizeKeepingCentre(std::min(cell.getWidth(), 60), std::min(cell.getHeight(), 60)));
    }
}

// ---- painting -----------------------------------------------------------------------------------------------
float SmartView::xOf(double hz) const {
    return plot.getX() + plot.getWidth() * static_cast<float>(std::log(std::clamp(hz, 20.0, 20000.0) / 20.0) / std::log(1000.0));
}
double SmartView::hzAt(float x) const {
    return 20.0 * std::pow(1000.0, std::clamp((x - plot.getX()) / std::max(plot.getWidth(), 1.f), 0.f, 1.f));
}
float SmartView::yOf(double db) const {
    return plot.getCentreY() - plot.getHeight() * 0.5f * static_cast<float>(std::clamp(db, -rangeDb, rangeDb) / rangeDb);
}

void SmartView::paint(Graphics& g) {
    g.fillAll(background);
    paintGraph(g);
    paintLane(g);
    if (paramValue(params::kSmartLearn) > 0.5f && proc.learnLimitSeconds.load() > 0) {   // learning: how far along
        const double done = std::clamp(proc.learnPassSeconds() / proc.learnLimitSeconds.load(), 0.0, 1.0);
        const auto b = learn.getBounds().toFloat().reduced(6.f, 0.f).withTop(static_cast<float>(learn.getBottom()) + 2.f).withHeight(2.f);
        g.setColour(line);
        g.fillRect(b);
        g.setColour(accent);
        g.fillRect(b.withWidth(b.getWidth() * static_cast<float>(done)));
    }
    if (dropHover) {
        g.setColour(accent.withAlpha(0.12f));
        g.fillRoundedRectangle(plot, 8.f);
        g.setColour(accent);
        g.drawRoundedRectangle(plot.reduced(2.f), 8.f, 2.f);
        g.setFont(FontOptions(15.f));
        g.drawText("Drop to use this file as the input", plot, Justification::centred);
    }
    // group dividers in the control row
    g.setColour(divider);
    for (size_t gi = 1; gi < groups.size(); ++gi)
        g.fillRect(Rectangle<float>(static_cast<float>(groups[gi].getX()), groups[gi].getY() + 10.f, 1.f, groups[gi].getHeight() - 20.f));
    // legend
    auto l = legend.withTrimmedLeft(4.f);
    g.setFont(FontOptions(11.5f));
    for (auto [col, text, filled] : {std::tuple{input, "Input", true}, std::tuple{target, "Target", false}, std::tuple{smart, "Correction", true}}) {
        auto item = l.removeFromLeft(90.f);
        auto sw = item.removeFromLeft(12.f).withSizeKeepingCentre(12.f, filled ? 8.f : 2.f);
        g.setColour(col);
        g.fillRect(sw);
        g.setColour(dim);
        g.drawText(text, item.withTrimmedLeft(5.f), Justification::centredLeft);
    }
    g.drawText("Edges: range, held beyond. Lane: double-click: zone, wheel: strength, right-click: more",
               l.withTrimmedRight(218.f),
               Justification::centredRight);
}

void SmartView::paintGraph(Graphics& g) {
    g.setColour(palette::plot);
    g.fillRoundedRectangle(plot.getUnion(lane).expanded(4.f), 8.f);
    // grid
    g.setFont(FontOptions(11.f));
    for (double f : {50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0}) {
        const float x = xOf(f);
        g.setColour(grid);
        g.drawVerticalLine(static_cast<int>(x), plot.getY(), plot.getBottom());
        g.setColour(dim);
        g.drawText(f < 1000 ? String(static_cast<int>(f)) : String(static_cast<int>(f / 1000)) + "k",
                   Rectangle<float>(x + 3.f, plot.getBottom() - 15.f, 40.f, 14.f), Justification::centredLeft);
    }
    const double dbStep = rangeDb > 20.0 ? 10.0 : 6.0;
    for (double db = -std::floor(rangeDb / dbStep) * dbStep; db <= rangeDb + 1e-9; db += dbStep) {
        const float y = yOf(db);
        if (std::abs(std::abs(db) - rangeDb) < 1e-9) {   // the outer lines: their label inside the plot
            g.setColour(dim);
            g.drawText((db > 0 ? "+" : "") + String(static_cast<int>(db)), Rectangle<float>(plot.getX() + 4.f, db > 0 ? y + 2.f : y - 15.f, 50.f, 13.f),
                       Justification::centredLeft);
            continue;
        }
        g.setColour(db == 0.0 ? line : grid);
        g.drawHorizontalLine(static_cast<int>(y), plot.getX(), plot.getRight());
        g.setColour(dim);
        g.drawText((db > 0 ? "+" : "") + String(static_cast<int>(db)) + (db == 0.0 ? " dB" : ""),
                   Rectangle<float>(plot.getX() + 4.f, y - 14.f, 50.f, 13.f), Justification::centredLeft);
    }
    const auto c = static_cast<size_t>(channel);
    const int step = std::max(1, match::kPoints / std::max(1, static_cast<int>(plot.getWidth())));
    // smoothHalf: running mean over 2 * smoothHalf + 1 grid points (spectra are drawn smoothed, about 1/6 octave)
    auto path = [&](const std::vector<double>& v, double offset, double scale, double add, int smoothHalf = 0) {
        Path p;
        for (int i = 0; i < match::kPoints; i += step) {
            double a = 0;
            int n = 0;
            for (int k = std::max(0, i - smoothHalf); k <= std::min(match::kPoints - 1, i + smoothHalf); ++k, ++n) a += v[static_cast<size_t>(k)];
            const auto pt = Point<float>(xOf(match::gridHz(i)), yOf(add + scale * (a / n - offset)));
            if (i == 0) p.startNewSubPath(pt);
            else p.lineTo(pt);
        }
        return p;
    };
    const bool haveInput = inputDb[c].size() == static_cast<size_t>(match::kPoints);
    const bool haveTarget = targetDb[c].size() == static_cast<size_t>(match::kPoints);
    // spectra: relative to their own mean; reduced scale above the 0 dB line, or the correction's scale
    const bool same = sameScale.getToggleState();
    const double sScale = same ? 1.0 : kSpectrumScale, sAdd = same ? 0.0 : kSpectrumOffsetDb;
    if (haveInput) {
        auto p = path(inputDb[c], meanDb(inputDb[c]), sScale, sAdd, 50);
        Path area = p;
        area.lineTo(plot.getRight(), plot.getBottom());
        area.lineTo(plot.getX(), plot.getBottom());
        area.closeSubPath();
        g.setColour(input.withAlpha(0.2f));
        g.fillPath(area);
        g.setColour(input.brighter(0.3f));
        g.strokePath(p, PathStrokeType(1.f));
    }
    if (haveTarget) {
        g.setColour(target);
        g.strokePath(path(targetDb[c], meanDb(targetDb[c]), sScale, sAdd, 50), PathStrokeType(1.4f));
    }
    // the correction, filled from 0 dB: what the filter does (the curve asked for, dashed, where the filter cannot
    // follow it); the reference level is a gain on top, drawn apart; beyond the range limits the curve holds its
    // value at the limit, drawn dashed there
    if (curveDb[c].size() == static_cast<size_t>(match::kPoints)) {
        const bool haveHeard = heardDb[c].size() == static_cast<size_t>(match::kPoints);
        const auto& shown = haveHeard ? heardDb[c] : curveDb[c];
        auto p = path(shown, levelDb, 1.0, 0.0);
        // the part inside the range limits, solid; outside, dashed
        const double lo = paramValue(rangeId(false)), hi = paramValue(rangeId(true));
        const float x0 = lo <= 20.01 ? plot.getX() : xOf(lo), x1 = hi >= 19999.0 ? plot.getRight() : xOf(hi);
        Path area = p;
        area.lineTo(plot.getRight(), yOf(0.0));
        area.lineTo(plot.getX(), yOf(0.0));
        area.closeSubPath();
        g.setColour(smart.withAlpha(0.25f));
        g.fillPath(area);
        {
            Graphics::ScopedSaveState keep(g);
            g.reduceClipRegion(Rectangle<float>(x0, plot.getY() - 4.f, x1 - x0, plot.getHeight() + 8.f).toNearestInt());
            g.setColour(smart);
            g.strokePath(p, PathStrokeType(2.2f, PathStrokeType::curved, PathStrokeType::rounded));
        }
        if (x0 > plot.getX() + 1.f || x1 < plot.getRight() - 1.f) {
            Path dashed;
            PathStrokeType(1.6f).createDashedStroke(dashed, p, std::array<float, 2>{4.f, 4.f}.data(), 2);
            Graphics::ScopedSaveState keep(g);
            RectangleList<int> outside;
            outside.add(plot.withRight(x0).expanded(0.f, 4.f).toNearestInt());
            outside.add(plot.withLeft(x1).expanded(0.f, 4.f).toNearestInt());
            g.reduceClipRegion(outside);
            g.setColour(smart);
            g.fillPath(dashed);
        }
        if (haveHeard) {   // where the filter falls short of the curve (> 1 dB): the curve asked for, dashed
            double worst = 0.0, below = 0.0;
            for (int i = 0; i < match::kPoints; ++i) {
                const double d = std::abs(heardDb[c][static_cast<size_t>(i)] - curveDb[c][static_cast<size_t>(i)]);
                if (d > worst) worst = d;
                if (d > 1.0) below = std::max(below, match::gridHz(i));
            }
            if (worst > 1.0) {
                Path asked;
                PathStrokeType(1.2f).createDashedStroke(asked, path(curveDb[c], levelDb, 1.0, 0.0), std::array<float, 2>{2.f, 3.f}.data(), 2);
                g.setColour(text.withAlpha(0.7f));
                g.fillPath(asked);
                g.setFont(FontOptions(11.f));
                g.drawText("Below " + hzText(below) + " the filter cannot follow the curve (dotted): raise Quality",
                           Rectangle<float>(plot.getCentreX() - 230.f, plot.getY() + 4.f, 460.f, 13.f), Justification::centred);
            }
        }
        if (std::abs(levelDb) >= 0.05) {   // the reference level, apart from the shape
            g.setColour(smart.brighter(0.4f));
            g.setFont(FontOptions(11.f));
            g.drawText("Reference level " + String(levelDb > 0 ? "+" : "") + String(levelDb, 1) + " dB",
                       Rectangle<float>(plot.getRight() - 180.f, yOf(0.0) + 3.f, 172.f, 13.f), Justification::centredRight);
        }
    }
    if (showPreview && preview[c].size() == static_cast<size_t>(match::kPoints)) {   // what the EQ bands would give
        Path dashed;
        PathStrokeType(2.f).createDashedStroke(dashed, path(preview[c], levelDb, 1.0, 0.0), std::array<float, 2>{6.f, 4.f}.data(), 2);
        g.setColour(accent);
        g.fillPath(dashed);
    }
    // range: shaded outside, a handle at each limit
    for (int h = 0; h < 2; ++h) {
        const double f = paramValue(rangeId(h == 1));
        const bool off = h == 0 ? f <= 20.01 : f >= 19999.0;
        const float x = off ? (h == 0 ? plot.getX() + 1.f : plot.getRight() - 1.f) : xOf(f);
        if (!off) {
            g.setColour(Colour(0xff0f1114).withAlpha(0.7f));
            g.fillRect(h == 0 ? Rectangle<float>(plot.getX(), plot.getY(), x - plot.getX(), plot.getHeight())
                              : Rectangle<float>(x, plot.getY(), plot.getRight() - x, plot.getHeight()));
            g.setColour(dim);
            g.drawText(hzText(f), Rectangle<float>(h == 0 ? x + 4.f : x - 64.f, plot.getY() + 4.f, 60.f, 13.f),
                       h == 0 ? Justification::centredLeft : Justification::centredRight);
        }
        const bool hot = hoverRange == h || dragRange == h;
        g.setColour(hot ? text : dim.withAlpha(off ? 0.5f : 1.f));
        g.drawVerticalLine(static_cast<int>(x), plot.getY(), plot.getBottom());
        g.fillRoundedRectangle(Rectangle<float>(6.f, 16.f).withCentre({x, plot.getBottom() - 12.f}), 2.f);
    }
}

Rectangle<float> SmartView::zoneBounds(int w) const {
    const double f = paramValue(params::weightId(w, "freq"));
    const double h = halfWidthOctaves(paramValue(params::weightId(w, "width")));
    const float x0 = std::max(plot.getX(), xOf(f * std::pow(2.0, -h))), x1 = std::min(plot.getRight(), xOf(f * std::pow(2.0, h)));
    return {x0, lane.getY() + 4.f + w * (kLaneRow + 2.f), std::max(x1 - x0, 24.f), kLaneRow};
}

void SmartView::paintLane(Graphics& g) {
    g.setColour(divider);
    g.drawHorizontalLine(static_cast<int>(lane.getY()), plot.getX(), plot.getRight());
    bool any = false;
    for (int w = 0; w < params::kNumWeights; ++w) {
        if (paramValue(params::weightId(w, "on")) < 0.5f) continue;
        any = true;
        const auto b = zoneBounds(w);
        const int mode = static_cast<int>(paramValue(params::weightId(w, "mode")));
        const bool track = mode != 1, hot = hoverZone == w || dragZone == w;
        g.setColour(track ? accentFill : panel);
        g.fillRoundedRectangle(b, kLaneRow * 0.5f);
        g.setColour(hot ? accentText : (track ? accent : line));
        g.drawRoundedRectangle(b, kLaneRow * 0.5f, 1.f);
        // the zone's centre
        const float cx = xOf(paramValue(params::weightId(w, "freq")));
        g.fillEllipse(Rectangle<float>(4.f, 4.f).withCentre({cx, b.getCentreY()}));
        g.setColour(track ? accentText : dim);
        g.setFont(FontOptions(11.f));
        const int adaptive = static_cast<int>(std::round(paramValue(params::weightId(w, "adaptive"))));
        const String label = "Zone " + String(w + 1) + "  " + String(static_cast<int>(paramValue(params::weightId(w, "strength")))) + " %"
                             + (adaptive > 0 ? "  adaptive " + String(adaptive) : String()) + (mode == 1 ? "  (group only)" : "");
        g.drawText(label, b.reduced(10.f, 0.f), Justification::centredLeft, true);
    }
    if (!any) {
        g.setColour(dim);
        g.setFont(FontOptions(11.5f));
        g.drawText("Weights: none, the whole correction applies. Double-click here to weight a zone.", lane.reduced(6.f, 0.f),
                   Justification::centredLeft);
    }
}

// ---- mouse --------------------------------------------------------------------------------------------------
String SmartView::rangeId(bool high) const {
    if (channel == 1) return high ? params::kMatchFMaxSide : params::kMatchFMinSide;
    return high ? params::kMatchFMax : params::kMatchFMin;
}

int SmartView::rangeHandleAt(Point<float> p) const {
    if (!plot.expanded(4.f).contains(p)) return -1;
    for (int h = 0; h < 2; ++h) {
        const double f = paramValue(rangeId(h == 1));
        const bool off = h == 0 ? f <= 20.01 : f >= 19999.0;
        const float x = off ? (h == 0 ? plot.getX() + 1.f : plot.getRight() - 1.f) : xOf(f);
        if (std::abs(p.x - x) <= 6.f) return h;
    }
    return -1;
}

int SmartView::zoneAt(Point<float> p, int& part) const {
    for (int w = params::kNumWeights - 1; w >= 0; --w) {
        if (paramValue(params::weightId(w, "on")) < 0.5f) continue;
        const auto b = zoneBounds(w);
        if (!b.expanded(3.f, 1.f).contains(p)) continue;
        part = p.x < b.getX() + 8.f ? 1 : (p.x > b.getRight() - 8.f ? 2 : 0);
        return w;
    }
    return -1;
}

void SmartView::mouseMove(const MouseEvent& e) {
    int part = 0;
    const int z = zoneAt(e.position, part), h = rangeHandleAt(e.position);
    if (z != hoverZone || h != hoverRange) {
        hoverZone = z;
        hoverRange = h;
        repaint();
    }
    setMouseCursor(h >= 0 || (z >= 0 && part != 0) ? MouseCursor::LeftRightResizeCursor
                   : z >= 0                        ? MouseCursor::DraggingHandCursor
                                                   : MouseCursor::NormalCursor);
}

void SmartView::mouseDown(const MouseEvent& e) {
    dragRange = rangeHandleAt(e.position);
    if (dragRange >= 0) {
        if (auto* prm = proc.state.getParameter(rangeId(dragRange == 1))) prm->beginChangeGesture();
        return;
    }
    int part = 0;
    const int z = zoneAt(e.position, part);
    if (z < 0) return;
    if (e.mods.isPopupMenu()) {
        PopupMenu m;
        const int mode = static_cast<int>(paramValue(params::weightId(z, "mode")));
        m.addSectionHeader("Zone " + String(z + 1));
        m.addItem(1, "Applies to this track", true, mode == 0);
        m.addItem(2, "Applies to the group only", true, mode == 1);
        m.addItem(3, "Applies to both", true, mode == 2);
        m.addSeparator();
        auto steps = [&](const char* name, int base, float cur) {
            PopupMenu sub;
            for (int k = 0; k <= 10; ++k)
                sub.addItem(base + k, String(k * 10), true, std::abs(cur - static_cast<float>(k * 10)) < 5.f);
            m.addSubMenu(String(name) + ": " + String(static_cast<int>(std::round(cur))), sub);
        };
        steps("Adaptive", 100, paramValue(params::weightId(z, "adaptive")));
        steps("Smoothing", 200, paramValue(params::weightId(z, "smoothing")));
        steps("Width", 300, paramValue(params::weightId(z, "width")));
        m.addSeparator();
        m.addItem(4, "Remove");
        m.showMenuAsync(PopupMenu::Options().withMousePosition(), [this, z](int r) {
            if (r >= 1 && r <= 3) setParam(params::weightId(z, "mode"), static_cast<float>(r - 1));
            if (r == 4) setParam(params::weightId(z, "on"), 0.f);
            if (r >= 100 && r <= 110) setParam(params::weightId(z, "adaptive"), static_cast<float>((r - 100) * 10));
            if (r >= 200 && r <= 210) setParam(params::weightId(z, "smoothing"), static_cast<float>((r - 200) * 10));
            if (r >= 300 && r <= 310) setParam(params::weightId(z, "width"), static_cast<float>((r - 300) * 10));
            repaint();
        });
        return;
    }
    dragZone = z;
    dragPart = part;
    dragStartX = e.position.x;
    dragStartFreq = paramValue(params::weightId(z, "freq"));
    dragStartWidth = paramValue(params::weightId(z, "width"));
    for (const char* n : {"freq", "width"})
        if (auto* prm = proc.state.getParameter(params::weightId(z, n))) prm->beginChangeGesture();
}

void SmartView::mouseDrag(const MouseEvent& e) {
    if (dragRange >= 0) {
        double f = hzAt(e.position.x);
        if (dragRange == 0 && f < 22.0) f = 20.0;
        if (dragRange == 1 && f > 18500.0) f = 20000.0;
        setParam(rangeId(dragRange == 1), static_cast<float>(f), false);
        repaint();
        return;
    }
    if (dragZone < 0) return;
    if (dragPart == 0) {   // move the zone
        const double octaves = (e.position.x - dragStartX) / std::max(1.f, plot.getWidth()) * std::log2(1000.0);
        setParam(params::weightId(dragZone, "freq"), static_cast<float>(std::clamp(dragStartFreq * std::pow(2.0, octaves), 20.0, 20000.0)), false);
    } else {   // resize it around its centre
        const double h = std::abs(std::log2(hzAt(e.position.x) / dragStartFreq));
        setParam(params::weightId(dragZone, "width"), static_cast<float>(std::clamp((h - 1.30) / 0.049, 0.0, 100.0)), false);
    }
    repaint();
}

void SmartView::mouseUp(const MouseEvent&) {
    if (dragRange >= 0)
        if (auto* prm = proc.state.getParameter(rangeId(dragRange == 1))) prm->endChangeGesture();
    if (dragZone >= 0)
        for (const char* n : {"freq", "width"})
            if (auto* prm = proc.state.getParameter(params::weightId(dragZone, n))) prm->endChangeGesture();
    dragRange = dragZone = -1;
    repaint();
}

void SmartView::mouseDoubleClick(const MouseEvent& e) {
    int part = 0;
    const int z = zoneAt(e.position, part);
    if (z >= 0) {   // double-click a zone: remove it
        setParam(params::weightId(z, "on"), 0.f);
        return;
    }
    if (const int h = rangeHandleAt(e.position); h >= 0) {   // double-click a limit: back to no limit
        setParam(rangeId(h == 1), h == 0 ? 20.f : 20000.f);
        return;
    }
    if (!lane.contains(e.position)) return;
    for (int w = 0; w < params::kNumWeights; ++w)
        if (paramValue(params::weightId(w, "on")) < 0.5f) {   // a new zone, centred where clicked
            setParam(params::weightId(w, "freq"), static_cast<float>(hzAt(e.position.x)));
            setParam(params::weightId(w, "mode"), 2.f);
            setParam(params::weightId(w, "on"), 1.f);
            repaint();
            return;
        }
    showMessage("Both zones are in use: double-click one to remove it.");
}

void SmartView::mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& w) {
    int part = 0;
    const int z = zoneAt(e.position, part);
    if (z < 0) return;
    const float s = paramValue(params::weightId(z, "strength")) + (w.deltaY > 0 ? 5.f : -5.f);
    setParam(params::weightId(z, "strength"), std::clamp(s, -100.f, 100.f));
    repaint();
}

// ---- sources ------------------------------------------------------------------------------------------------
void SmartView::showMoreMenu() {
    const auto v = proc.getMatch().view();
    PopupMenu m;
    m.addSectionHeader("Input");
    m.addItem(3, "Input from file... (or drop a file on the graph)");
    m.addItem(4, "Clear input", v.hasInput);
    m.addSeparator();
    m.addSectionHeader("References");
    PopupMenu remove;
    for (int i = 0; i < v.references.size(); ++i) remove.addItem(100 + i, v.references[i]);
    m.addSubMenu("Remove a reference", remove, v.references.size() > 1);
    m.addItem(5, "Tag these references with styles...", !v.references.isEmpty() && v.style.isEmpty());
    m.addItem(2, "Clear references", !v.references.isEmpty());
    m.addSeparator();
    m.addSectionHeader("Learning stops after");
    const int limit = proc.learnLimitSeconds.load();
    for (int sec : {15, 30, 60}) m.addItem(400 + sec, String(sec) + " s", true, limit == sec);
    m.addItem(400, "When Learn is pressed again", true, limit == 0);
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(moreButton), [this](int r) {
        if (r >= 400) proc.learnLimitSeconds = r - 400;
        else if (r >= 100) proc.getMatch().removeReference(r - 100);
        else if (r == 5) askStyles("Tag the references", "Styles of these references, separated by \";\" (e.g. \"Techno; Minimal\").",
                                   [this](const StringArray& st) {
                                       const int n = proc.getMatch().tagReferences(st);
                                       showMessage(n > 0 ? String(n) + " reference" + (n == 1 ? "" : "s") + " tagged: " + st.joinIntoString(", ") + "."
                                                         : String("These references have no file to tag (imported from a saved session)."));
                                   });
        else if (r == 2) proc.getMatch().clearReferences();
        else if (r == 3) chooseFile(kInput);
        else if (r == 4) proc.getMatch().clearInput();
        refresh();
    });
}

// ---- target browser -----------------------------------------------------------------------------------------
String SmartView::currentKey() const {
    if (paramValue(params::kSmartTarget) < 0.5f) {
        if (const auto rk = proc.runtimeProfileKey(); rk.isNotEmpty()) return rk;
        const int n = proc.profileStore.size();
        if (n == 0) return {};
        return "p:" + String(proc.profileStore.get(std::clamp(static_cast<int>(paramValue(params::kSmartProfile)), 0, n - 1)).id);
    }
    return proc.getMatch().view().targetKey;
}

void SmartView::openBrowser() {
    catalog.build(proc.profileStore);   // scanned again on each opening: new files and profiles show up
    browser = std::make_unique<TargetBrowser>(catalog, currentKey());
    browser->onClose = [this] { MessageManager::callAsync([sp = SafePointer<SmartView>(this)] { if (sp) sp->closeBrowser(); }); };
    browser->onChoose = [this](const StringArray& keys, const String& label) {
        MessageManager::callAsync([sp = SafePointer<SmartView>(this), keys, label] {
            if (!sp) return;
            sp->closeBrowser();
            sp->chooseTargets(keys, label);
        });
    };
    browser->onAddFiles = [this](int category) { chooseFile(category == TargetCatalog::kAnalyses ? kIntoGenre : kReferences); };
    browser->onOpenFiles = [this] { openAnalysisFiles(); };
    addAndMakeVisible(*browser);
    browser->setBounds(getLocalBounds());
    browser->grabKeyboardFocus();
}

void SmartView::closeBrowser() {
    browser.reset();
    refresh();
}

void SmartView::chooseTargets(const StringArray& keys, const String& label) {
    if (keys.isEmpty()) return;
    auto& m = proc.getMatch();
    const auto& k = keys[0];
    const auto rest = k.substring(2);
    if (keys.size() == 1 && k.startsWith("p:")) {
        const int idx = proc.profileStore.indexOf(rest);
        if (idx < 0) return;
        proc.clearRuntimeProfile();
        setParam(params::kSmartProfile, static_cast<float>(idx));
        setParam(params::kSmartTarget, 0.f);
    } else if (keys.size() == 1 && (k.startsWith("m:") || k.startsWith("g:"))) {
        if (k.startsWith("m:")) proc.useFolderProfile(File(rest), label, k);
        else proc.useGenreProfile(rest, label, k);
        setParam(params::kSmartTarget, 0.f);
    } else if (keys.size() == 1 && k.startsWith("d:")) {
        m.useFolder(File(rest), label);
        m.setTargetKey(k);
        setParam(params::kSmartTarget, 1.f);
    } else if (keys.size() == 1 && k.startsWith("s:")) {
        m.useStyle(rest, true);
        m.setTargetKey(k);
        setParam(params::kSmartTarget, 1.f);
    } else {
        Array<File> files;
        for (const auto& key : keys)
            if (key.startsWith("f:") || key.startsWith("t:")) files.add(File(key.substring(2)));
        if (files.isEmpty()) return;
        m.useFiles(files, label);
        if (keys.size() == 1) m.setTargetKey(k);
        setParam(params::kSmartTarget, 1.f);
    }
    if (keys.size() == 1) catalog.addRecent(k);
    refresh();
}

void SmartView::openAnalysisFiles() {
    chooser = std::make_unique<FileChooser>("Use analysis files", TargetCatalog::analysesFolder(), "*.manalysis");
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                         [this](const FileChooser& fc) {
                             const auto files = fc.getResults();
                             if (files.isEmpty()) return;
                             closeBrowser();
                             proc.getMatch().useFiles(files, String(files.size()) + " analyses");
                             setParam(params::kSmartTarget, 1.f);
                         });
}

void SmartView::chooseFile(int mode) {
    const bool input = mode == kInput;
    chooser = std::make_unique<FileChooser>(input ? "Input spectrum from a file" : mode == kIntoGenre ? "Add tracks to a genre" : "Add references",
                                            File(), input ? "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.manalysis"
                                                          : "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles
                             | (input ? 0 : FileBrowserComponent::canSelectMultipleItems),
                         [this, mode](const FileChooser& fc) {
                             const auto files = fc.getResults();
                             if (files.isEmpty()) return;
                             if (mode == kInput) {
                                 proc.getMatch().setInputFile(files[0]);
                                 return;
                             }
                             // the files' frequency profiles join the library (no audio is kept) and become the target
                             auto use = [this, files](const StringArray& styles) {
                                 closeBrowser();
                                 auto& m = proc.getMatch();
                                 m.clearReferences();
                                 for (const auto& f : files) m.addReference(f, styles, true);
                                 setParam(params::kSmartTarget, 1.f);
                             };
                             if (mode == kReferences) {
                                 use({});
                                 return;
                             }
                             askGenre(use);
                         });
}

void SmartView::askGenre(std::function<void(const StringArray&)> done) {
    dialog = std::make_unique<AlertWindow>("Add tracks to a genre",
                                           "Genre and sub-genres, separated by \"/\" (e.g. \"EDM / Techno / Minimal Techno\"). The "
                                           "tracks are listed there in Analyses.",
                                           MessageBoxIconType::NoIcon, this);
    dialog->addTextEditor("genre", lastGenre, "Genre:");
    dialog->addButton("Add", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create([this, done](int result) {
        const auto text = dialog ? dialog->getTextEditorContents("genre") : String();
        if (dialog) dialog->setVisible(false);
        if (result != 1) return;
        StringArray parts;
        parts.addTokens(text.replace(String(CharPointer_UTF8("\xe2\x80\xba")), "/").replace(">", "/"), "/", {});
        parts.trim();
        parts.removeEmptyStrings();
        if (parts.isEmpty()) return;
        lastGenre = parts.joinIntoString(" / ");
        const auto style = parts[parts.size() - 1];
        TargetCatalog::setGenre(style, parts.joinIntoString("/"));
        done(StringArray(style));
    }), false);
}

void SmartView::askStyles(const String& title, const String& text, std::function<void(const StringArray&)> done, bool optional) {
    const auto known = MatchEngine::libraryStyles();
    dialog = std::make_unique<AlertWindow>(title, text + (known.isEmpty() ? String() : "\nIn the library: " + known.joinIntoString(", ") + "."),
                                           MessageBoxIconType::NoIcon, this);
    dialog->addTextEditor("styles", lastStyles, "Styles:");
    dialog->addButton(optional ? "Add" : "Tag", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create([this, done, optional](int result) {
        const auto text = dialog ? dialog->getTextEditorContents("styles") : String();
        if (dialog) dialog->setVisible(false);
        if (result != 1) return;
        const auto st = ReferenceLibrary::parseStyles(text);
        if (st.isEmpty() && !optional) return;
        lastStyles = st.joinIntoString("; ");
        done(st);
    }), false);
}

bool SmartView::isInterestedInFileDrag(const StringArray& files) {
    for (const auto& f : files)
        if (File(f).hasFileExtension("wav;aif;aiff;flac;ogg;mp3;manalysis")) return true;
    return false;
}

void SmartView::filesDropped(const StringArray& files, int, int) {
    dropHover = false;
    for (const auto& f : files)
        if (File(f).hasFileExtension("wav;aif;aiff;flac;ogg;mp3;manalysis")) {
            proc.getMatch().setInputFile(File(f));
            showMessage("Input: " + File(f).getFileName() + " (analysing)");
            break;
        }
    repaint();
}

void SmartView::toEqBands() {
    if (proc.canUndoMatchBands() && Time::getMillisecondCounter() < undoUntil) {
        undoUntil = 0;
        showMessage(proc.undoMatchBands());
        return;
    }
    auto plan = proc.planMatchBands();
    if (!plan.ok) {
        showMessage(plan.error);
        return;
    }
    preview = plan.fitted;
    showPreview = true;
    repaint();
    dialog = std::make_unique<AlertWindow>("Write the correction as EQ bands",
                                           plan.report + ".\nThe dashed teal line on the graph is what these bands give. Smart is "
                                                         "turned off; the button offers an Undo for 30 s.",
                                           MessageBoxIconType::NoIcon, this);
    dialog->addButton("Write", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create([this, plan](int result) {
        if (dialog) dialog->setVisible(false);
        showPreview = false;
        if (result == 1) {
            showMessage(proc.applyMatchBands(plan));
            undoUntil = Time::getMillisecondCounter() + 30000;
        }
        repaint();
    }), false);
}

void SmartView::saveProfile() {
    dialog = std::make_unique<AlertWindow>("Save as profile",
                                           "The references' average spectrum becomes a profile. Use \" | \" for a category, "
                                           "e.g. \"Mixes | My references\".",
                                           MessageBoxIconType::NoIcon, this);
    const auto refs = proc.getMatch().view().references;
    const auto style = proc.getMatch().view().style;
    dialog->addTextEditor("name", style.isNotEmpty() ? "Styles | " + style
                                                     : "User | " + (refs.isEmpty() ? String("Reference") : File::createLegalFileName(refs[0])),
                          "Name:");
    dialog->addButton("Save", 1, KeyPress(KeyPress::returnKey));
    dialog->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    dialog->enterModalState(true, ModalCallbackFunction::create([this](int result) {
        const auto name = dialog ? dialog->getTextEditorContents("name").trim() : String();
        if (dialog) dialog->setVisible(false);   // freed by the next dialog or the view
        if (result != 1 || name.isEmpty()) return;
        const auto ref = proc.getMatch().referenceAnalysis();
        if (!ref.defined) {
            showMessage("Add a reference first.");
            return;
        }
        const auto id = "user." + name.toLowerCase().retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789 |").replace(" | ", ".").replace(" ", "-");
        const auto prof = smart::profileFromSpectra(id.toStdString(), name.toStdString(), {match::profileSpectrum(ref)});
        const File file = ProfileStore::folder().getChildFile(File::createLegalFileName(id) + ".json");
        showMessage(ProfileStore::save(prof, file) ? "Saved \"" + name + "\" (listed in new instances)." : "Cannot write " + file.getFullPathName());
    }), false);
}

} // namespace ondas::ui
