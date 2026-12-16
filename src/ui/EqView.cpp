// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/EqView.h"
#include "ui/Look.h"

#include "dsp/LinearPhase.h"
#include "dsp/Match.h"
#include "dsp/Smart.h"
#include "plugin/PluginProcessor.h"

namespace ondas::ui {
using namespace juce;

namespace {
// the palette of the other tabs: the EQ curve in the green of a correction (as on the Smart tab), the input spectrum
// grey, the output pale green, the smart correction teal; Mid amber and Side violet as everywhere
const Colour kBackground = palette::background, kPlot = palette::plot, kGrid = palette::grid, kText = palette::text, kDim = palette::dim,
    kCurve = palette::smart, kSide = palette::side, kMid = palette::mid, kPre = palette::input, kPost{0xffa8cfae}, kSmart = palette::accent,
    kMatch{0xffe08a4f};
constexpr float kHandle = 7.f;
const char* kTypeNames[kNumBandTypes] = {"Bell", "Flat Top", "Low Cut", "High Cut", "Low Shelf", "High Shelf", "Tilt"};
const char* kModeNames[3] = {"Stereo", "Mid", "Side"};

Colour bandColour(ChannelMode m) { return m == ChannelMode::Mid ? kMid : (m == ChannelMode::Side ? kSide : kCurve); }
// toggled colours of the Mid and Side buttons (fill, text)
const Colour kMidFill{0xff4a3e22}, kSideFill{0xff3d2f4d}, kSideText{0xffd4b5ee};
void tint(Button& b, int channel) {
    if (channel == 0) return;
    b.getProperties().set(ui::kOnFill, static_cast<int64>((channel == 1 ? kMidFill : kSideFill).getARGB()));
    b.getProperties().set(ui::kOnText, static_cast<int64>((channel == 1 ? kMid : kSideText).getARGB()));
}
void fill(ComboBox& box, AudioProcessorParameter* p) {
    box.clear(dontSendNotification);
    if (auto* c = dynamic_cast<AudioParameterChoice*>(p))
        for (int i = 0; i < c->choices.size(); ++i) box.addItem(c->choices[i], i + 1);
}
} // namespace

EqView::EqView(OndasProcessor& p) : proc(p) {
    title.setText("EQ", dontSendNotification);
    title.setFont(FontOptions(20.f, Font::bold));
    title.setColour(Label::textColourId, kText);
    addAndMakeVisible(title);

    const double ranges[3] = {12.0, 18.0, 30.0};
    for (int i = 0; i < 3; ++i) {
        auto& b = rangeButtons[i];
        b.setButtonText(String::fromUTF8("\xc2\xb1") + String(static_cast<int>(ranges[i])));
        b.setClickingTogglesState(true);
        b.setRadioGroupId(9001);
        b.setConnectedEdges(i == 0 ? Button::ConnectedOnRight : i == 1 ? Button::ConnectedOnLeft | Button::ConnectedOnRight : Button::ConnectedOnLeft);
        b.onClick = [this, r = ranges[i]] {
            rangeDb = r;
            repaint();
        };
        addAndMakeVisible(b);
    }
    rangeButtons[1].setToggleState(true, dontSendNotification);
    for (int i = 0; i < 3; ++i) {   // the view: Stereo, Mid, Side
        auto& b = viewButtons[i];
        b.setButtonText(kModeNames[i]);
        b.setClickingTogglesState(true);
        b.setRadioGroupId(9002);
        b.setConnectedEdges(i == 0 ? Button::ConnectedOnRight : i == 1 ? Button::ConnectedOnLeft | Button::ConnectedOnRight : Button::ConnectedOnLeft);
        tint(b, i);
        b.onClick = [this, i] { setView(i); };
        addAndMakeVisible(b);
    }
    viewButtons[0].setTooltip("Every band, with the Mid and Side responses where they differ.");
    viewButtons[1].setTooltip("The Mid channel: its curve, its analyser, its bands and the stereo ones.");
    viewButtons[2].setTooltip("The Side channel: its curve, its analyser, its bands and the stereo ones.");

    auto attachToggle = [this](Toggle& t, const char* id, const String& text) {
        t.button.setButtonText(text);
        t.button.setColour(ToggleButton::textColourId, kText);
        t.button.setColour(ToggleButton::tickColourId, palette::accent);
        if (id) t.attachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(proc.state, id, t.button);
        addAndMakeVisible(t.button);
    };
    attachToggle(bypass, params::kBypass, "Bypass");
    attachToggle(linear, params::kLinearPhase, "Linear phase");
    attachToggle(analyser, nullptr, "Analyser");
    attachToggle(autoGain, params::kAutoGain, "Auto gain");
    autoGain.button.setTooltip("Compensates the loudness change of the curves (bands, smart, match) on pink noise, K-weighted.");
    analyser.button.setToggleState(true, dontSendNotification);
    fill(linearLength.box, proc.state.getParameter(params::kLinearLength));
    linearLength.attachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(proc.state, params::kLinearLength, linearLength.box);
    linearLength.box.setTooltip("Linear-phase filter length: Normal (2048 samples of latency at 48 kHz), High (4 times) or Very "
                                "high (16 times). Longer is accurate lower down; the curve shows what the filter does.");
    addAndMakeVisible(linearLength.box);
    analyser.button.onClick = [this] { visibilityChanged(); };

    auto setupKnob = [this](Knob& k, const String& name) {
        k.slider.setTextBoxStyle(Slider::TextBoxBelow, false, 72, 18);
        k.slider.setColour(Slider::rotarySliderFillColourId, palette::accent);
        k.label.setText(name, dontSendNotification);
        k.label.setJustificationType(Justification::centred);
        k.label.setFont(FontOptions(12.f));
        k.label.setColour(Label::textColourId, kDim);
        addAndMakeVisible(k.slider);
        addAndMakeVisible(k.label);
    };
    setupKnob(output, "Output");
    output.attachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc.state, params::kOutput, output.slider);
    output.slider.getProperties().set(ui::kBipolar, true);
    msTitle.setText("Mid/Side", dontSendNotification);
    msTitle.setColour(Label::textColourId, kText);
    msTitle.setFont(FontOptions(13.f, Font::bold));
    addAndMakeVisible(msTitle);
    setupKnob(msBalance, "Balance");
    msBalance.attachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc.state, params::kMsBalance, msBalance.slider);
    msBalance.slider.getProperties().set(ui::kBipolar, true);
    msBalance.slider.setTooltip("Mid/Side balance: left more Side (only the Side fully left), right more Mid (only the Mid fully right).");
    setupKnob(sidePan, "Side pan");
    sidePan.attachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc.state, params::kSidePan, sidePan.slider);
    sidePan.slider.getProperties().set(ui::kBipolar, true);
    soloMid.setConnectedEdges(Button::ConnectedOnRight);
    soloSide.setConnectedEdges(Button::ConnectedOnLeft);
    soloMid.setTooltip("Listen to the Mid only.");
    soloSide.setTooltip("Listen to the Side only.");
    auto solo = [this](int which) {
        const int cur = static_cast<int>(proc.state.getRawParameterValue(params::kMsSolo)->load());
        beginGesture(params::kMsSolo);
        setParam(params::kMsSolo, static_cast<float>(cur == which ? 0 : which));
        endGesture(params::kMsSolo);
    };
    soloMid.onClick = [solo] { solo(1); };
    soloSide.onClick = [solo] { solo(2); };
    addAndMakeVisible(soloMid);
    addAndMakeVisible(soloSide);
    for (auto [k, n] : {std::pair{&bandFreq, "Freq"}, std::pair{&bandGain, "Gain"}, std::pair{&bandQ, "Q"},
                        std::pair{&bandThreshold, "Thresh"}, std::pair{&bandRatio, "Ratio"}, std::pair{&bandAttack, "Attack"},
                        std::pair{&bandRelease, "Release"}, std::pair{&bandRange, "Range"}})
        setupKnob(*k, n);
    bandRange.slider.setTooltip("Dynamic range: the largest gain change the dynamic band adds (0: static).");
    bandThreshold.slider.setTooltip("Dynamic threshold: the level above which the band acts.");
    bandTitle.setFont(FontOptions(16.f, Font::bold));
    bandTitle.setColour(Label::textColourId, kText);
    addAndMakeVisible(bandTitle);
    attachToggle(bandOn, nullptr, "On");
    attachToggle(bandDyn, nullptr, "Dynamic");
    for (auto* c : {&bandType, &bandSlope}) addAndMakeVisible(c->box);
    for (int i = 0; i < 3; ++i) {   // the selected band's channel
        auto& b = modeButtons[i];
        b.setButtonText(kModeNames[i]);
        b.setRadioGroupId(9003);
        b.setConnectedEdges(i == 0 ? Button::ConnectedOnRight : i == 1 ? Button::ConnectedOnLeft | Button::ConnectedOnRight : Button::ConnectedOnLeft);
        tint(b, i);
        b.setTooltip("The channel this band acts on.");
        b.onClick = [this, i] {
            if (selected < 0) return;
            const auto id = params::bandId(selected, "mode");
            beginGesture(id);
            setParam(id, static_cast<float>(i));
            endGesture(id);
            updateCurves();
            if (!bandShown(selected)) setView(0);   // it left this view: show it in the stereo one
            repaint();
        };
        addChildComponent(b);
    }

    setComponentID("eqview");
    setWantsKeyboardFocus(false);
    updateCurves();
    bindBandControls();
    setView(proc.eqView.load());
    startTimerHz(30);
}

EqView::~EqView() {
    stopTimer();
    proc.preTap.setEnabled(false);
    proc.postTap.setEnabled(false);
}

void EqView::visibilityChanged() {
    const bool on = isShowing() && analyser.button.getToggleState();
    proc.preTap.setEnabled(on);
    proc.postTap.setEnabled(on);
}

// ---- coordinates ------------------------------------------------------------------------------------------
float EqView::xOf(double hz) const {
    return plot.getX() + plot.getWidth() * static_cast<float>(std::log(hz / 20.0) / std::log(1000.0));
}
double EqView::hzAt(float x) const {
    return std::clamp(20.0 * std::pow(1000.0, (x - plot.getX()) / static_cast<double>(plot.getWidth())), 20.0, 20000.0);
}
float EqView::yOf(double db) const { return plot.getCentreY() - static_cast<float>(db / rangeDb) * plot.getHeight() * 0.5f; }
double EqView::dbAt(float y) const { return (plot.getCentreY() - y) / (plot.getHeight() * 0.5) * rangeDb; }
float EqView::yOfSpectrum(double db, double hz) const {
    // spectra: -90..+6 dBFS over the height, tilted +3 dB/octave around 1 kHz (pink noise reads flat)
    const double tilted = db + 3.0 * std::log2(hz / 1000.0);
    return plot.getBottom() - static_cast<float>((tilted + 90.0) / 96.0) * plot.getHeight();
}
bool EqView::usesGain(BandType t) { return t != BandType::LowCut && t != BandType::HighCut; }

Point<float> EqView::handlePos(const BandParams& b) const {
    return {xOf(b.freq), usesGain(b.type) ? yOf(std::clamp(b.gainDb, -rangeDb, rangeDb)) : static_cast<float>(plot.getCentreY())};
}

int EqView::bandAt(Point<float> p) const {
    int best = -1;
    float bestD = kHandle * 2.0f;
    for (int b = 0; b < kNumBands; ++b) {
        if (!bandShown(b)) continue;
        const float d = handlePos(params[static_cast<size_t>(b)]).getDistanceFrom(p);
        if (d < bestD) {
            bestD = d;
            best = b;
        }
    }
    return best;
}

// ---- parameters -------------------------------------------------------------------------------------------
void EqView::setParam(const String& id, float plain) {
    if (auto* prm = proc.state.getParameter(id)) prm->setValueNotifyingHost(prm->convertTo0to1(plain));
}
void EqView::setParamGesture(const String& id, float plain) {
    beginGesture(id);
    setParam(id, plain);
    endGesture(id);
}
void EqView::beginGesture(const String& id) {
    if (auto* prm = proc.state.getParameter(id)) prm->beginChangeGesture();
}
void EqView::endGesture(const String& id) {
    if (auto* prm = proc.state.getParameter(id)) prm->endChangeGesture();
}

bool EqView::bandShown(int b) const {
    const auto& p = params[static_cast<size_t>(b)];
    return p.on && (view == 0 || p.mode == ChannelMode::Stereo || static_cast<int>(p.mode) == view);
}

void EqView::setView(int v) {
    view = std::clamp(v, 0, 2);
    proc.eqView = view;
    for (int i = 0; i < 3; ++i) viewButtons[i].setToggleState(i == view, dontSendNotification);
    proc.preTap.setSide(view == 2);
    proc.postTap.setSide(view == 2);
    if (selected >= 0 && !bandShown(selected)) selectBand(-1);
    repaint();
}

void EqView::selectBand(int band) {
    if (band == selected) return;
    selected = band;
    bindBandControls();
    repaint();
}

void EqView::bindBandControls() {
    const bool has = selected >= 0;
    for (auto* c : std::initializer_list<Component*>{&bandTitle, &bandOn.button, &bandDyn.button, &bandType.box, &bandSlope.box,
                                                     &modeButtons[0], &modeButtons[1], &modeButtons[2]})
        c->setVisible(has);
    for (auto* k : {&bandFreq, &bandGain, &bandQ, &bandThreshold, &bandRatio, &bandAttack, &bandRelease, &bandRange}) {
        k->attachment.reset();
        k->slider.setVisible(has);
        k->label.setVisible(has);
    }
    for (auto* t : {&bandOn, &bandDyn}) t->attachment.reset();
    for (auto* c : {&bandType, &bandSlope}) c->attachment.reset();
    if (!has) return;
    auto id = [this](const char* name) { return params::bandId(selected, name); };
    bandTitle.setText("Band " + String(selected + 1), dontSendNotification);
    auto& st = proc.state;
    bandOn.attachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(st, id("on"), bandOn.button);
    bandDyn.attachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(st, id("dyn"), bandDyn.button);
    fill(bandType.box, st.getParameter(id("type")));
    fill(bandSlope.box, st.getParameter(id("slope")));
    bandType.attachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(st, id("type"), bandType.box);
    bandSlope.attachment = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(st, id("slope"), bandSlope.box);
    const std::pair<Knob*, const char*> knobs[] = {{&bandFreq, "freq"},          {&bandGain, "gain"},     {&bandQ, "q"},
                                                    {&bandThreshold, "thresh"},   {&bandRatio, "ratio"},   {&bandAttack, "attack"},
                                                    {&bandRelease, "release"},    {&bandRange, "range"}};
    for (auto [k, n] : knobs) k->attachment = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(st, id(n), k->slider);
    resized();
}

// ---- data -------------------------------------------------------------------------------------------------
void EqView::updateCurves() {
    const double sr = proc.currentRate();
    String sig = String(plot.getWidth()) + "|" + String(sr) + "|" + String(proc.state.getRawParameterValue(params::kOutput)->load());
    for (int b = 0; b < kNumBands; ++b) {
        params[static_cast<size_t>(b)] = proc.bandParams(b);
        dynGain[static_cast<size_t>(b)] = params[static_cast<size_t>(b)].dynOn ? proc.dynamicGainDb(b) : 0.0;
        const auto& p = params[static_cast<size_t>(b)];
        if (p.on)
            sig << "|" << b << static_cast<int>(p.type) << p.freq << p.gainDb << p.q << static_cast<int>(p.mode) << p.slopeDbOct
                << "d" << std::round(dynGain[static_cast<size_t>(b)] * 10.0);   // a dynamic band moves the curve
    }
    // smart and match curves (cheap: recomputed each time)
    showSmart = proc.state.getRawParameterValue(params::kSmartOn)->load() > 0.5f;
    showMatch = false;
    const int w = std::max(plot.getWidth(), 2);
    if (static_cast<int>(freqs.size()) != w) freqs.assign(static_cast<size_t>(w), 0.0);
    for (int i = 0; i < w; ++i) freqs[static_cast<size_t>(i)] = 20.0 * std::pow(1000.0, i / static_cast<double>(w - 1));
    smartDb.assign(freqs.size(), 0.0);
    smartSideDb.assign(freqs.size(), 0.0);
    matchDb.assign(freqs.size(), 0.0);
    smartSideDiffers = false;
    if (showSmart) {   // the correction (profile or reference target, as the filter does it) plus the group response
        const auto g = proc.getSmart().displayCurve();
        const auto v = proc.getMatch().view();
        const auto pick = [&](int c) -> const std::vector<double>& {
            return v.heard[static_cast<size_t>(c)].size() == static_cast<size_t>(match::kPoints) ? v.heard[static_cast<size_t>(c)]
                                                                                                 : v.curve[static_cast<size_t>(c)];
        };
        const auto& c0 = pick(0);
        const auto& c1 = pick(1);
        const bool has0 = c0.size() == static_cast<size_t>(match::kPoints), has1 = c1.size() == static_cast<size_t>(match::kPoints);
        for (size_t i = 0; i < freqs.size(); ++i) {
            const double a = has0 ? match::curveAt(c0, freqs[i]) : 0.0, b = has1 ? match::curveAt(c1, freqs[i]) : a;
            const double gr = smart::curveAt(g, freqs[i]);
            // Mid / Side domain: each channel its curve; Left / Right: their mean on both
            smartDb[i] = gr + (v.midSide ? a : 0.5 * (a + b));
            smartSideDb[i] = gr + (v.midSide ? b : 0.5 * (a + b));
            smartSideDiffers |= std::abs(smartDb[i] - smartSideDb[i]) > 0.1;
        }
    }
    const bool isLinear = proc.state.getRawParameterValue(params::kLinearPhase)->load() > 0.5f;
    sig << "|lin" << int(isLinear) << static_cast<int>(proc.state.getRawParameterValue(params::kLinearLength)->load());
    if (sig == signature) return;
    signature = sig;
    const double out = proc.state.getRawParameterValue(params::kOutput)->load();
    for (int c = 0; c < 3; ++c) {
        liveDb[static_cast<size_t>(c)].assign(freqs.size(), out);
        staticDb[static_cast<size_t>(c)].assign(freqs.size(), out);
    }
    hasSide = false;
    hasDynamic = false;
    std::vector<double> still(freqs.size());
    for (int b = 0; b < kNumBands; ++b) {
        const auto& p = params[static_cast<size_t>(b)];
        auto& bd = bandDb[static_cast<size_t>(b)];
        bd.assign(freqs.size(), 0.0);
        if (!p.on) continue;
        // the curve follows the band's live dynamic gain; the static curve stays as a guide
        auto live = p;
        const double dg = dynGain[static_cast<size_t>(b)];
        if (std::abs(dg) > 0.05) {
            live.gainDb += dg;
            hasDynamic = true;
        }
        Equalizer::bandMagnitudeDb(live, sr, freqs, bd);
        Equalizer::bandMagnitudeDb(p, sr, freqs, still);
        hasSide |= p.mode != ChannelMode::Stereo;
        // a stereo band is in every response, a Mid or Side band in its channel's
        for (int c = 0; c < 3; ++c) {
            if (!(p.mode == ChannelMode::Stereo || static_cast<int>(p.mode) == c)) continue;
            for (size_t i = 0; i < freqs.size(); ++i) {
                liveDb[static_cast<size_t>(c)][i] += bd[i];
                staticDb[static_cast<size_t>(c)][i] += still[i];
            }
        }
    }
    // linear phase: what the designed filters do (they fall short of narrow low bands); recomputed when the bands
    // rest, kept while a handle moves
    if (isLinear) {
        if (dragging < 0) updateLinearDelta();
        if (linearDelta[0].size() == freqs.size())
            for (int c = 0; c < 3; ++c)
                for (size_t i = 0; i < freqs.size(); ++i) {
                    const double d = linearDelta[c == 2 ? 1 : 0][i];
                    liveDb[static_cast<size_t>(c)][i] += d;
                    staticDb[static_cast<size_t>(c)][i] += d;
                }
    }
}

void EqView::updateLinearDelta() {
    // the static bands only (a dynamic band's movement is applied outside the linear-phase filter)
    const double sr = proc.currentRate();
    const auto& bands = params;
    String sig = String(freqs.size()) + "|" + String(sr) + "|" + String(proc.state.getRawParameterValue(params::kLinearLength)->load());
    for (int b = 0; b < kNumBands; ++b) {
        const auto& p = bands[static_cast<size_t>(b)];
        if (p.on) sig << "|" << b << static_cast<int>(p.type) << p.freq << p.gainDb << p.q << static_cast<int>(p.mode) << p.slopeDbOct;
    }
    if (sig == linearSignature && linearDelta[0].size() == freqs.size()) return;
    linearSignature = sig;
    const int factor = kLinearLengthFactors[std::clamp(static_cast<int>(proc.state.getRawParameterValue(params::kLinearLength)->load()), 0, 2)];
    const auto k = designLinearPhase(bands, sr, nullptr, factor);
    const auto mid = kernelResponseDb(k.mid, sr, freqs), side = kernelResponseDb(k.side, sr, freqs);
    std::vector<double> idealMid(freqs.size(), 0.0), idealSide(freqs.size(), 0.0), one(freqs.size());
    for (const auto& b : bands) {
        if (!b.on) continue;
        Equalizer::bandMagnitudeDb(b, sr, freqs, one);
        for (size_t i = 0; i < freqs.size(); ++i) {
            if (b.mode != ChannelMode::Side) idealMid[i] += one[i];
            if (b.mode != ChannelMode::Mid) idealSide[i] += one[i];
        }
    }
    for (int c = 0; c < 2; ++c) linearDelta[static_cast<size_t>(c)].assign(freqs.size(), 0.0);
    for (size_t i = 0; i < freqs.size(); ++i) {
        // only where the response is audible: a cut's deep stop band is left as drawn
        if (idealMid[i] > -40.0) linearDelta[0][i] = mid[i] - idealMid[i];
        if (idealSide[i] > -40.0) linearDelta[1][i] = side[i] - idealSide[i];
    }
}

void EqView::timerCallback() {
    const double sr = proc.currentRate();
    const int solo = static_cast<int>(proc.state.getRawParameterValue(params::kMsSolo)->load());
    soloMid.setToggleState(solo == 1, dontSendNotification);
    soloSide.setToggleState(solo == 2, dontSendNotification);
    const bool want = isShowing() && analyser.button.getToggleState();   // the taps run only while seen
    if (want != proc.preTap.isEnabled()) {
        proc.preTap.setEnabled(want);
        proc.postTap.setEnabled(want);
    }
    if (analyser.button.getToggleState()) {
        proc.preTap.update(sr);
        proc.postTap.update(sr);
    }
    const auto agText = autoGain.button.getToggleState() ? String::formatted("Auto gain %+.1f dB", proc.autoGainDb()) : String("Auto gain");
    if (autoGain.button.getButtonText() != agText) autoGain.button.setButtonText(agText);
    if (analyser.button.getToggleState()) updatePeaks();
    // a handle held still for a moment: its band alone, until the button is released
    if (dragging >= 0 && !listening && Time::getMillisecondCounter() - pressAt > 350
        && lastDragPos.getDistanceFrom(pressPos) < 4.f) {
        listening = true;
        proc.auditionBand = dragging;
    }
    updateCurves();
    if (selected >= 0) {
        const auto& p = params[static_cast<size_t>(selected)];
        for (int i = 0; i < 3; ++i) modeButtons[i].setToggleState(static_cast<int>(p.mode) == i, dontSendNotification);
        const auto t = "Band " + String(selected + 1) + String::fromUTF8(" \xc2\xb7 ") + kTypeNames[static_cast<int>(p.type)];
        if (bandTitle.getText() != t) bandTitle.setText(t, dontSendNotification);
    }
    repaint(plot.expanded(kHandle * 2));
}

// ---- painting ---------------------------------------------------------------------------------------------
std::vector<double> EqView::pixelSpectrum(const std::vector<float>& db, double binHz) const {
    const int w = plot.getWidth();
    if (db.empty() || w < 2) return {};
    const int nb = static_cast<int>(db.size());
    std::vector<double> v(static_cast<size_t>(w)), out(static_cast<size_t>(w));
    for (int i = 0; i < w; ++i) {
        const double f = 20.0 * std::pow(1000.0, i / static_cast<double>(w - 1));
        const double lo = f * std::pow(2.0, -1.0 / 12.0) / binHz, hi = f * std::pow(2.0, 1.0 / 12.0) / binHz;
        const int k0 = std::clamp(static_cast<int>(std::ceil(lo)), 1, nb - 1), k1 = std::clamp(static_cast<int>(std::floor(hi)), 1, nb - 1);
        if (k1 >= k0) {
            double pw = 0.0;
            for (int k = k0; k <= k1; ++k) pw += std::pow(10.0, db[static_cast<size_t>(k)] / 10.0);
            v[static_cast<size_t>(i)] = 10.0 * std::log10(pw / (k1 - k0 + 1));
        } else {
            const double x = std::clamp(f / binHz, 1.0, nb - 2.0);
            const int k = static_cast<int>(x);
            v[static_cast<size_t>(i)] = db[static_cast<size_t>(k)] + (x - k) * (db[static_cast<size_t>(k + 1)] - db[static_cast<size_t>(k)]);
        }
    }
    const int half = std::max(2, w / 160);
    for (int i = 0; i < w; ++i) {
        double a = 0.0;
        int n = 0;
        for (int k = std::max(0, i - half); k <= std::min(w - 1, i + half); ++k, ++n) a += v[static_cast<size_t>(k)];
        out[static_cast<size_t>(i)] = a / n;
    }
    return out;
}

void EqView::updatePeaks() {
    const auto cur = pixelSpectrum(proc.preTap.spectrumDb(), proc.preTap.binHz());
    if (cur.empty()) return;
    const auto now = Time::getMillisecondCounter();
    const double fall = 3.0 * (now - holdAt) / 1000.0;   // the hold falls 3 dB a second
    holdAt = now;
    if (holdDb.size() != cur.size()) holdDb = cur;
    for (size_t i = 0; i < cur.size(); ++i) holdDb[i] = std::max(cur[i], holdDb[i] - fall);
    // the most prominent peaks of the held input: 6 dB or more above the mean of the 2/3 octave on each side
    const int w = static_cast<int>(cur.size());
    const double pxPerOct = w / std::log2(1000.0);
    const int side = std::max(3, static_cast<int>(pxPerOct * 2.0 / 3.0));
    std::vector<Peak> found;
    for (int i = side; i < w - side; ++i) {
        const double f = 20.0 * std::pow(1000.0, i / static_cast<double>(w - 1));
        if (f < 40.0 || f > 16000.0) continue;
        bool top = true;
        for (int k = std::max(0, i - 3); k <= std::min(w - 1, i + 3) && top; ++k) top = k == i || holdDb[static_cast<size_t>(k)] < holdDb[static_cast<size_t>(i)];
        if (!top) continue;
        double around = 0.0;
        for (int k = 1; k <= side; ++k) around += holdDb[static_cast<size_t>(i - k)] + holdDb[static_cast<size_t>(i + k)];
        around /= 2.0 * side;
        if (holdDb[static_cast<size_t>(i)] - around >= 6.0 && holdDb[static_cast<size_t>(i)] > -80.0) found.push_back({f, holdDb[static_cast<size_t>(i)] - around});
    }
    std::sort(found.begin(), found.end(), [](const Peak& a, const Peak& b) { return a.db > b.db; });
    if (found.size() > 4) found.resize(4);
    peaks = found;
}

Point<float> EqView::peakMarker(int k) const {
    if (k < 0 || k >= static_cast<int>(peaks.size()) || holdDb.empty()) return {};
    const float x = xOf(peaks[static_cast<size_t>(k)].hz);
    const int i = std::clamp(static_cast<int>(x - plot.getX()), 0, static_cast<int>(holdDb.size()) - 1);
    return {x, yOfSpectrum(holdDb[static_cast<size_t>(i)], peaks[static_cast<size_t>(k)].hz) - 10.f};
}

int EqView::peakAt(Point<float> p) const {
    if (!analyser.button.getToggleState()) return -1;
    for (size_t k = 0; k < peaks.size(); ++k) {
        const float x = xOf(peaks[k].hz);
        const int i = std::clamp(static_cast<int>(x - plot.getX()), 0, std::max(0, static_cast<int>(holdDb.size()) - 1));
        const float y = holdDb.empty() ? plot.getY() : yOfSpectrum(holdDb[static_cast<size_t>(i)], peaks[k].hz) - 10.f;
        if (std::abs(p.x - x) < 9.f && std::abs(p.y - y) < 12.f) return static_cast<int>(k);
    }
    return -1;
}

void EqView::paintSpectrum(Graphics& g, const std::vector<float>& db, double binHz, Colour colour, bool filled) {
    // drawn as in the Smart tab: about 1/6 octave of smoothing, a soft fill under the input, thin lines
    if (db.empty()) return;
    const int w = plot.getWidth();
    if (w < 2) return;
    const int nb = static_cast<int>(db.size());
    std::vector<double> v(static_cast<size_t>(w));
    for (int i = 0; i < w; ++i) {
        // power average over +-1/12 octave around the pixel's frequency; interpolation where that holds no bin
        const double f = 20.0 * std::pow(1000.0, i / static_cast<double>(w - 1));
        const double lo = f * std::pow(2.0, -1.0 / 12.0) / binHz, hi = f * std::pow(2.0, 1.0 / 12.0) / binHz;
        const int k0 = std::clamp(static_cast<int>(std::ceil(lo)), 1, nb - 1), k1 = std::clamp(static_cast<int>(std::floor(hi)), 1, nb - 1);
        if (k1 >= k0) {
            double pw = 0.0;
            for (int k = k0; k <= k1; ++k) pw += std::pow(10.0, db[static_cast<size_t>(k)] / 10.0);
            v[static_cast<size_t>(i)] = 10.0 * std::log10(pw / (k1 - k0 + 1));
        } else {
            const double x = std::clamp(f / binHz, 1.0, nb - 2.0);
            const int k = static_cast<int>(x);
            v[static_cast<size_t>(i)] = db[static_cast<size_t>(k)] + (x - k) * (db[static_cast<size_t>(k + 1)] - db[static_cast<size_t>(k)]);
        }
    }
    // a short running mean along the pixels removes the remaining ripple
    const int half = std::max(2, w / 160);
    Path p;
    for (int i = 0; i < w; i += 2) {
        double a = 0.0;
        int n = 0;
        for (int k = std::max(0, i - half); k <= std::min(w - 1, i + half); ++k, ++n) a += v[static_cast<size_t>(k)];
        const double f = 20.0 * std::pow(1000.0, i / static_cast<double>(w - 1));
        const float y = std::clamp(yOfSpectrum(a / n, f), static_cast<float>(plot.getY()), static_cast<float>(plot.getBottom()));
        if (i == 0) p.startNewSubPath(static_cast<float>(plot.getX()), y);
        else p.lineTo(static_cast<float>(plot.getX() + i), y);
    }
    if (filled) {
        Path area = p;
        area.lineTo(static_cast<float>(plot.getRight()), static_cast<float>(plot.getBottom()));
        area.lineTo(static_cast<float>(plot.getX()), static_cast<float>(plot.getBottom()));
        area.closeSubPath();
        g.setColour(colour.withAlpha(0.2f));
        g.fillPath(area);
        g.setColour(colour.brighter(0.3f));
        g.strokePath(p, PathStrokeType(1.0f, PathStrokeType::curved, PathStrokeType::rounded));
    } else {
        g.setColour(colour.withAlpha(0.85f));
        g.strokePath(p, PathStrokeType(1.2f, PathStrokeType::curved, PathStrokeType::rounded));
    }
}

void EqView::paintPlot(Graphics& g) {
    const auto r = plot.toFloat();
    g.setColour(kPlot);
    g.fillRoundedRectangle(r.expanded(4.f), 6.f);
    g.setFont(FontOptions(11.f));
    for (double f : {30.0, 50.0, 100.0, 200.0, 300.0, 500.0, 1000.0, 2000.0, 3000.0, 5000.0, 10000.0, 20000.0}) {
        const float x = xOf(f);
        g.setColour(kGrid);
        g.drawVerticalLine(static_cast<int>(x), r.getY(), r.getBottom());
        g.setColour(kDim);
        g.drawText(f < 1000 ? String(static_cast<int>(f)) : String(static_cast<int>(f / 1000)) + "k",
                   Rectangle<float>(x + 2, r.getBottom() - 14, 30, 14), Justification::left);
    }
    const double step = rangeDb > 20 ? 10.0 : 6.0;
    for (double db = -std::floor(rangeDb / step) * step; db <= rangeDb + 1e-9; db += step) {
        const float y = yOf(db);
        g.setColour(std::abs(db) < 1e-9 ? kGrid.brighter(0.35f) : kGrid);
        g.drawHorizontalLine(static_cast<int>(y), r.getX(), r.getRight());
        g.setColour(kDim);
        const float ly = db > rangeDb - 1e-9 ? y + 2 : y - 13;   // the top label goes under its line
        g.drawText((db > 0 ? "+" : "") + String(static_cast<int>(db)), Rectangle<float>(r.getX() + 2, ly, 30, 12), Justification::left);
    }
    // spectra
    if (analyser.button.getToggleState()) {
        paintSpectrum(g, proc.preTap.spectrumDb(), proc.preTap.binHz(), kPre, true);
        paintSpectrum(g, proc.postTap.spectrumDb(), proc.postTap.binHz(), kPost, false);
    }
    if (analyser.button.getToggleState() && holdDb.size() == static_cast<size_t>(plot.getWidth())) {
        // the input's peak hold, thin and dotted; its prominent peaks marked (double-click one: a band there)
        Path hold;
        for (int i = 0; i < plot.getWidth(); i += 2) {
            const double f = 20.0 * std::pow(1000.0, i / static_cast<double>(plot.getWidth() - 1));
            const float y = std::clamp(yOfSpectrum(holdDb[static_cast<size_t>(i)], f), static_cast<float>(plot.getY()), static_cast<float>(plot.getBottom()));
            if (i == 0) hold.startNewSubPath(static_cast<float>(plot.getX()), y);
            else hold.lineTo(static_cast<float>(plot.getX() + i), y);
        }
        Path dotted;
        PathStrokeType(1.f).createDashedStroke(dotted, hold, std::array<float, 2>{1.5f, 2.5f}.data(), 2);
        g.setColour(kPre.brighter(0.6f).withAlpha(0.7f));
        g.fillPath(dotted);
        g.setFont(FontOptions(10.5f));
        for (const auto& pk : peaks) {
            const float x = xOf(pk.hz);
            const int i = std::clamp(static_cast<int>(x - plot.getX()), 0, plot.getWidth() - 1);
            const float y = std::max(static_cast<float>(plot.getY()) + 22.f, yOfSpectrum(holdDb[static_cast<size_t>(i)], pk.hz) - 10.f);
            Path tri;
            tri.addTriangle(x - 4.f, y - 4.f, x + 4.f, y - 4.f, x, y + 2.f);
            g.setColour(kText.withAlpha(0.85f));
            g.fillPath(tri);
            g.drawText(pk.hz < 1000 ? String(roundToInt(pk.hz)) : String(pk.hz / 1000.0, 1) + "k", Rectangle<float>(x - 24.f, y - 18.f, 48.f, 12.f),
                       Justification::centred);
        }
    }
    auto curvePath = [&](const std::vector<double>& v) {
        Path p;
        for (size_t i = 0; i < v.size(); ++i) {
            const float y = std::clamp(yOf(v[i]), r.getY() - 2.f, r.getBottom() + 2.f);
            if (i == 0) p.startNewSubPath(r.getX(), y);
            else p.lineTo(r.getX() + static_cast<float>(i), y);
        }
        return p;
    };
    if (showSmart) {   // the smart correction: the Mid one, the Side one in the Side view (and in the Stereo view when it differs)
        auto dottedCurve = [&](const std::vector<double>& v, Colour col) {
            g.setColour(col);
            Path dotted;
            PathStrokeType(1.5f).createDashedStroke(dotted, curvePath(v), std::array<float, 2>{2.f, 3.f}.data(), 2);
            g.fillPath(dotted);
        };
        if (view != 2) dottedCurve(smartDb, kSmart.withAlpha(0.8f));
        if (view == 2 || (view == 0 && smartSideDiffers)) dottedCurve(smartSideDb, view == 2 ? kSmart.withAlpha(0.8f) : kSmart.interpolatedWith(kSide, 0.5f).withAlpha(0.8f));
    }
    if (showMatch) {
        g.setColour(kMatch.withAlpha(0.8f));
        g.strokePath(curvePath(matchDb), PathStrokeType(1.5f));
    }
    auto closeTo0 = [&](Path p) {
        p.lineTo(r.getRight(), yOf(0));
        p.lineTo(r.getX(), yOf(0));
        p.closeSubPath();
        return p;
    };
    // selected band's own curve
    if (selected >= 0 && bandShown(selected) && !bandDb[static_cast<size_t>(selected)].empty()) {
        g.setColour(bandColour(params[static_cast<size_t>(selected)].mode).withAlpha(0.15f));
        g.fillPath(closeTo0(curvePath(bandDb[static_cast<size_t>(selected)])));
    }
    const Colour viewColour[3] = {kCurve, kMid, kSide};
    const auto& main = liveDb[static_cast<size_t>(view)];
    if (view == 0) {   // the stereo bands' curve, and the whole Mid and Side responses where they differ
        if (hasSide) {
            g.setColour(kCurve.withAlpha(0.08f));
            g.fillPath(closeTo0(curvePath(main)));
            g.setColour(kMid.withAlpha(0.95f));
            g.strokePath(curvePath(liveDb[1]), PathStrokeType(1.6f));
            g.setColour(kSide.withAlpha(0.95f));
            g.strokePath(curvePath(liveDb[2]), PathStrokeType(1.6f));
        }
    } else {           // this channel's whole response; the other one dashed and faint
        if (hasSide) {
            const int other = 3 - view;
            g.setColour(viewColour[other].withAlpha(0.45f));
            Path dashed;
            PathStrokeType(1.2f).createDashedStroke(dashed, curvePath(liveDb[static_cast<size_t>(other)]), std::array<float, 2>{5.f, 4.f}.data(), 2);
            g.fillPath(dashed);
        }
        g.setColour(viewColour[view].withAlpha(0.13f));
        g.fillPath(closeTo0(curvePath(main)));
    }
    if (hasDynamic) {   // where the curve rests: the dynamic bands move away from it with the signal
        const auto& rest = staticDb[static_cast<size_t>(view)];
        g.setColour(viewColour[view].withAlpha(0.35f));
        g.strokePath(curvePath(rest), PathStrokeType(1.2f));
        g.setColour(viewColour[view].withAlpha(0.12f));
        Path fill = curvePath(main);
        for (int i = static_cast<int>(rest.size()) - 1; i >= 0; --i)
            fill.lineTo(r.getX() + static_cast<float>(i), std::clamp(yOf(rest[static_cast<size_t>(i)]), r.getY() - 2.f, r.getBottom() + 2.f));
        fill.closeSubPath();
        g.fillPath(fill);
    }
    g.setColour(viewColour[view]);
    g.strokePath(curvePath(main), PathStrokeType(2.4f));
    if (view == 0 && hasSide && !liveDb[1].empty()) {   // M and S tags at the right end of their curves
        const float ym = std::clamp(yOf(liveDb[1].back()), r.getY() + 10.f, r.getBottom() - 10.f);
        const float ysd = std::clamp(yOf(liveDb[2].back()), r.getY() + 10.f, r.getBottom() - 10.f);
        const float apart = std::abs(ym - ysd) < 16.f ? 8.f : 0.f;
        for (auto [y, col, t] : {std::tuple{ym - apart, kMid, "M"}, std::tuple{ysd + apart, kSide, "S"}}) {
            const auto tag = Rectangle<float>(16.f, 14.f).withCentre({r.getRight() - 12.f, y});
            g.setColour(col);
            g.fillRoundedRectangle(tag, 3.f);
            g.setColour(kPlot);
            g.setFont(FontOptions(10.f, Font::bold));
            g.drawText(t, tag, Justification::centred);
        }
    }
    // a Side low cut: what it makes mono
    if (view == 2) {
        for (int b = 0; b < kNumBands; ++b) {
            const auto& p = params[static_cast<size_t>(b)];
            if (!p.on || p.mode != ChannelMode::Side || p.type != BandType::LowCut) continue;
            g.setColour(kSide.withAlpha(0.9f));
            g.setFont(FontOptions(11.f));
            g.drawText("mono below " + String(static_cast<int>(std::round(p.freq))) + " Hz",
                       Rectangle<float>(xOf(p.freq) - 124.f, r.getBottom() - 32.f, 120.f, 14.f), Justification::centredRight);
        }
    }
    // handles: a stereo band seen in the Mid or Side view is hollow (it acts on both channels)
    for (int b = 0; b < kNumBands; ++b) {
        if (!bandShown(b)) continue;
        const auto& p = params[static_cast<size_t>(b)];
        const auto c = handlePos(p);
        const auto col = bandColour(p.mode);
        const bool shared = view != 0 && p.mode == ChannelMode::Stereo;
        const auto disc = Rectangle<float>(kHandle * 2, kHandle * 2).withCentre(c);
        if (shared) {
            g.setColour(kPlot);
            g.fillEllipse(disc);
            g.setColour(b == selected ? col : col.darker(0.2f));
            g.drawEllipse(disc.reduced(0.8f), 1.6f);
        } else {
            g.setColour(b == selected ? col : col.darker(0.4f));
            g.fillEllipse(disc);
        }
        if (b == selected || b == hovered) {
            g.setColour(kText);
            g.drawEllipse(Rectangle<float>(kHandle * 2 + 4, kHandle * 2 + 4).withCentre(c), 1.5f);
        }
        g.setColour(shared ? col : Colours::black);
        g.setFont(FontOptions(10.f, Font::bold));
        g.drawText(String(b + 1), disc, Justification::centred);
    }
    // what the plot shows, top left (clear of the dB labels)
    const String caption = view == 1 ? "Mid: the Mid channel's curve and analyser"
                           : view == 2 ? "Side: the Side channel's curve and analyser"
                           : hasSide ? "Mid and Side responses shown where they differ" : String();
    if (caption.isNotEmpty()) {
        g.setColour(view == 0 ? kDim : viewColour[view]);
        g.setFont(FontOptions(11.f));
        g.drawText(caption, Rectangle<float>(r.getX() + 40.f, r.getY() + 4.f, 320.f, 14.f), Justification::centredLeft);
    }
    // the pointer: its frequency, the curve there, the input level there
    if (plot.contains(pointer.toInt()) && dragging < 0) {
        const double f = hzAt(pointer.x);
        const int i = std::clamp(static_cast<int>(pointer.x - plot.getX()), 0, std::max(0, static_cast<int>(main.size()) - 1));
        g.setColour(kText.withAlpha(0.18f));
        g.drawVerticalLine(static_cast<int>(pointer.x), r.getY(), r.getBottom());
        String t = (f < 1000 ? String(roundToInt(f)) + " Hz" : String(f / 1000.0, 2) + " kHz") + "   EQ " + (main.empty() ? String("0.0") : String(main[static_cast<size_t>(i)], 1))
                   + " dB";
        if (analyser.button.getToggleState()) {
            const auto in = pixelSpectrum(proc.preTap.spectrumDb(), proc.preTap.binHz());
            if (static_cast<size_t>(i) < in.size()) t << "   In " << String(in[static_cast<size_t>(i)], 0) << " dB";
        }
        g.setFont(FontOptions(11.f));
        const float tw = GlyphArrangement::getStringWidth(g.getCurrentFont(), t) + 12.f;
        auto box = Rectangle<float>(tw, 16.f).withPosition(pointer.x + 10.f, r.getBottom() - 36.f);
        if (box.getRight() > r.getRight()) box.setX(pointer.x - 10.f - tw);
        g.setColour(kPlot.withAlpha(0.9f));
        g.fillRoundedRectangle(box, 3.f);
        g.setColour(kText);
        g.drawText(t, box, Justification::centred);
    }
    if (listening && dragging >= 0) {   // which band is heard alone
        g.setColour(bandColour(params[static_cast<size_t>(dragging)].mode));
        g.setFont(FontOptions(12.f, Font::bold));
        g.drawText("Listening to band " + String(dragging + 1), Rectangle<float>(r.getCentreX() - 120.f, r.getY() + 20.f, 240.f, 16.f), Justification::centred);
    }
    // legend
    std::vector<std::pair<Colour, const char*>> items;
    if (analyser.button.getToggleState()) {
        items.push_back({kPre, "In"});
        items.push_back({kPost, "Out"});
    }
    if (showSmart) items.push_back({kSmart, "Smart"});
    if (hasSide) {
        items.push_back({kMid, "Mid"});
        items.push_back({kSide, "Side"});
    }
    auto l = Rectangle<float>(r.getRight() - 68.f * static_cast<float>(items.size()), r.getY() + 4, 68.f * static_cast<float>(items.size()), 14);
    for (auto [col, text] : items) {
        auto item = l.removeFromLeft(68);
        g.setColour(col);
        g.fillRect(item.removeFromLeft(12).withSizeKeepingCentre(12, 3));
        g.setColour(kDim);
        g.setFont(FontOptions(11.f));
        g.drawText(text, item.withTrimmedLeft(4), Justification::centredLeft);
    }
}

void EqView::paint(Graphics& g) {
    g.fillAll(kBackground);
    paintPlot(g);
}

void EqView::resized() {
    auto r = getLocalBounds().reduced(16, 10);
    auto top = r.removeFromTop(30);
    title.setBounds(top.removeFromLeft(46));
    for (auto& b : viewButtons) b.setBounds(top.removeFromLeft(58).withSizeKeepingCentre(58, 24));
    for (int i = 2; i >= 0; --i) rangeButtons[i].setBounds(top.removeFromRight(44).withSizeKeepingCentre(44, 24));
    top.removeFromRight(14);
    analyser.button.setBounds(top.removeFromRight(ui::toggleWidth(analyser.button)));
    top.removeFromRight(8);
    linearLength.box.setBounds(top.removeFromRight(92).withSizeKeepingCentre(92, 24));
    top.removeFromRight(4);
    linear.button.setBounds(top.removeFromRight(ui::toggleWidth(linear.button)));
    top.removeFromRight(8);
    bypass.button.setBounds(top.removeFromRight(ui::toggleWidth(bypass.button)));
    top.removeFromRight(8);
    autoGain.button.setBounds(top.removeFromRight(std::min(140, std::max(0, top.getWidth()))));
    auto panel = r.removeFromBottom(132);
    r.removeFromBottom(10);
    plot = r.reduced(4);
    // selected band panel
    auto out = panel.removeFromRight(90);
    output.label.setBounds(out.removeFromTop(16));
    output.slider.setBounds(out.reduced(4, 0));
    panel.removeFromRight(6);
    auto ms = panel.removeFromRight(170);
    msTitle.setBounds(ms.removeFromTop(20));
    auto soloRow = ms.removeFromBottom(24);
    soloRow.removeFromLeft(10);
    soloMid.setBounds(soloRow.removeFromLeft(70));
    soloSide.setBounds(soloRow.removeFromLeft(70));
    ms.removeFromBottom(4);
    for (auto* k : {&msBalance, &sidePan}) {
        auto cell = ms.removeFromLeft(85).reduced(3, 0);
        k->label.setBounds(cell.removeFromTop(16));
        k->slider.setBounds(cell);
    }
    panel.removeFromRight(10);
    auto left = panel.removeFromLeft(220);
    bandTitle.setBounds(left.removeFromTop(24));
    auto row = left.removeFromTop(24);
    bandOn.button.setBounds(row.removeFromLeft(60));
    bandDyn.button.setBounds(row);
    left.removeFromTop(4);
    bandType.box.setBounds(left.removeFromTop(24).withTrimmedRight(10));
    left.removeFromTop(4);
    auto row2 = left.removeFromTop(24).withTrimmedRight(10);
    for (auto& b : modeButtons) b.setBounds(row2.removeFromLeft(42));
    row2.removeFromLeft(4);
    bandSlope.box.setBounds(row2);
    Knob* knobs[] = {&bandFreq, &bandGain, &bandQ, &bandThreshold, &bandRatio, &bandAttack, &bandRelease, &bandRange};
    const int kw = panel.getWidth() / 8;
    for (auto* k : knobs) {
        auto cell = panel.removeFromLeft(kw).reduced(3, 0);
        k->label.setBounds(cell.removeFromTop(16));
        k->slider.setBounds(cell.removeFromTop(std::min(cell.getHeight(), 88)));   // the value right under its knob
    }
    signature.clear();
    updateCurves();
}

// ---- mouse ------------------------------------------------------------------------------------------------
void EqView::mouseExit(const MouseEvent&) {
    pointer = {-1.f, -1.f};
    repaint(plot.expanded(kHandle * 2));
}

void EqView::mouseMove(const MouseEvent& e) {
    pointer = e.position;
    repaint(plot.expanded(kHandle * 2));
    const int h = bandAt(e.position);
    if (h != hovered) {
        hovered = h;
        repaint(plot.expanded(kHandle * 2));
    }
}

void EqView::mouseDown(const MouseEvent& e) {
    if (!plot.expanded(kHandle).contains(e.getPosition())) return;
    const int b = bandAt(e.position);
    if (e.mods.isPopupMenu()) {
        if (b >= 0) {
            selectBand(b);
            showBandMenu(b);
        }
        return;
    }
    selectBand(b);
    if (b < 0) return;
    dragging = b;
    pressAt = Time::getMillisecondCounter();
    pressPos = lastDragPos = e.position;
    dragStart = e.position;
    dragStartFreq = params[static_cast<size_t>(b)].freq;
    dragStartGain = params[static_cast<size_t>(b)].gainDb;
    beginGesture(params::bandId(b, "freq"));
    beginGesture(params::bandId(b, "gain"));
}

void EqView::mouseDrag(const MouseEvent& e) {
    if (dragging < 0) return;
    lastDragPos = e.position;
    const float k = e.mods.isShiftDown() ? 0.25f : 1.0f;   // fine adjustment
    const auto d = (e.position - dragStart) * k;
    const double hz = hzAt(xOf(dragStartFreq) + d.x);
    setParam(params::bandId(dragging, "freq"), static_cast<float>(hz));
    if (usesGain(params[static_cast<size_t>(dragging)].type))
        setParam(params::bandId(dragging, "gain"), static_cast<float>(std::clamp(dbAt(yOf(dragStartGain) + d.y), -24.0, 24.0)));
    updateCurves();
    repaint();
}

void EqView::mouseUp(const MouseEvent&) {
    if (listening) {
        listening = false;
        proc.auditionBand = -1;
    }
    if (dragging < 0) return;
    endGesture(params::bandId(dragging, "freq"));
    endGesture(params::bandId(dragging, "gain"));
    dragging = -1;
}

void EqView::mouseDoubleClick(const MouseEvent& e) {
    if (!plot.contains(e.getPosition())) return;
    if (const int b = bandAt(e.position); b >= 0) {   // remove
        setParamGesture(params::bandId(b, "on"), 0.f);
        selectBand(-1);
        return;
    }
    const int pk = peakAt(e.position);   // on a peak marker: a narrow cut on that peak
    for (int b = 0; b < kNumBands; ++b) {
        if (params[static_cast<size_t>(b)].on) continue;
        setParamGesture(params::bandId(b, "type"), static_cast<float>(BandType::Bell));
        setParamGesture(params::bandId(b, "freq"), static_cast<float>(pk >= 0 ? peaks[static_cast<size_t>(pk)].hz : hzAt(e.position.x)));
        setParamGesture(params::bandId(b, "gain"), pk >= 0 ? -3.f : static_cast<float>(std::clamp(dbAt(e.position.y), -24.0, 24.0)));
        setParamGesture(params::bandId(b, "q"), pk >= 0 ? 4.f : 0.7f);
        setParamGesture(params::bandId(b, "dyn"), 0.f);
        setParamGesture(params::bandId(b, "mode"), static_cast<float>(view));   // on the view's channel
        setParamGesture(params::bandId(b, "on"), 1.f);
        updateCurves();
        selectBand(b);
        return;
    }
}

void EqView::mouseWheelMove(const MouseEvent& e, const MouseWheelDetails& w) {
    int b = bandAt(e.position);
    if (b < 0) b = selected;
    if (b < 0 || !params[static_cast<size_t>(b)].on) return;
    const auto id = params::bandId(b, "q");
    const double q = params[static_cast<size_t>(b)].q * std::pow(2.0, w.deltaY * (e.mods.isShiftDown() ? 0.5 : 2.0));
    beginGesture(id);
    setParam(id, static_cast<float>(std::clamp(q, 0.01, 20.0)));
    endGesture(id);
    updateCurves();
    repaint();
}

void EqView::showBandMenu(int b) {
    const auto& p = params[static_cast<size_t>(b)];
    PopupMenu types, modes, slopes, menu;
    for (int t = 0; t < kNumBandTypes; ++t) types.addItem(100 + t, kTypeNames[t], true, static_cast<int>(p.type) == t);
    for (int m = 0; m < 3; ++m) modes.addItem(200 + m, kModeNames[m], true, static_cast<int>(p.mode) == m);
    for (size_t s = 0; s < params::kSlopes.size(); ++s)
        slopes.addItem(300 + static_cast<int>(s), String(params::kSlopes[s]) + " dB/oct", true, p.slopeDbOct == params::kSlopes[s]);
    menu.addSectionHeader("Band " + String(b + 1));
    menu.addSubMenu("Type", types);
    menu.addSubMenu("Channel", modes);
    menu.addSubMenu("Slope (cuts)", slopes, p.type == BandType::LowCut || p.type == BandType::HighCut);
    menu.addItem(400, "Dynamic", true, p.dynOn);
    menu.addSeparator();
    menu.addItem(500, "Remove");
    menu.showMenuAsync(PopupMenu::Options().withTargetScreenArea(Rectangle<int>(Desktop::getMousePosition(), Desktop::getMousePosition())),
                       [this, b, dyn = p.dynOn](int r) {
                           if (r >= 100 && r < 100 + kNumBandTypes) setParamGesture(params::bandId(b, "type"), static_cast<float>(r - 100));
                           else if (r >= 200 && r < 203) setParamGesture(params::bandId(b, "mode"), static_cast<float>(r - 200));
                           else if (r >= 300 && r < 300 + static_cast<int>(params::kSlopes.size()))
                               setParamGesture(params::bandId(b, "slope"), static_cast<float>(r - 300));
                           else if (r == 400) setParamGesture(params::bandId(b, "dyn"), dyn ? 0.f : 1.f);
                           else if (r == 500) {
                               setParamGesture(params::bandId(b, "on"), 0.f);
                               selectBand(-1);
                           }
                           updateCurves();
                           repaint();
                       });
}

} // namespace ondas::ui
