// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/PluginEditor.h"

#include "plugin/PluginProcessor.h"
#include "ui/Logo.h"

namespace ondas {
OndasEditor::OndasEditor(OndasProcessor& p) : AudioProcessorEditor(p) {
    setLookAndFeel(&look);
    const auto tabColour = ui::palette::background;
    auto add = [&](const char* name, juce::Component* view) {
        view->setLookAndFeel(&look);   // before it is parented: its controls are made with this look
        tabs.addTab(name, tabColour, view, true);
    };
    add("EQ", new ui::EqView(p));
    add("Smart", new ui::SmartView(p));
    add("Group", new ui::GroupView(p));
    tabs.setTabBarDepth(32);
    tabs.setOutline(0);
    tabs.setIndent(8);
    addAndMakeVisible(tabs);
    {   // tools: undo / redo, A / B, presets
        auto& proc = p;
        undoButton.setTooltip("Undo the last change (Ctrl+Z).");
        redoButton.setTooltip("Redo (Ctrl+Shift+Z).");
        aButton.setTooltip("Settings A. Switching keeps the current settings in their slot.");
        bButton.setTooltip("Settings B. Switching keeps the current settings in their slot.");
        copyButton.setTooltip("Copies the current settings into the other slot.");
        presetsButton.setTooltip("EQ presets: the bands and the output gain.");
        undoButton.onClick = [&proc] { proc.undo(); };
        redoButton.onClick = [&proc] { proc.redo(); };
        aButton.onClick = [&proc] { proc.selectAB(0); };
        bButton.onClick = [&proc] { proc.selectAB(1); };
        copyButton.onClick = [&proc] { proc.copyABToOther(); };
        presetsButton.onClick = [this] { showPresetsMenu(); };
        undoButton.setConnectedEdges(juce::Button::ConnectedOnRight);
        redoButton.setConnectedEdges(juce::Button::ConnectedOnLeft);
        aButton.setConnectedEdges(juce::Button::ConnectedOnRight);
        bButton.setConnectedEdges(juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
        copyButton.setConnectedEdges(juce::Button::ConnectedOnLeft);
        for (auto* b : {&aButton, &bButton}) {
            b->setClickingTogglesState(false);
            b->setRadioGroupId(9201);
        }
        for (auto* b : {&undoButton, &redoButton, &aButton, &bButton, &copyButton, &presetsButton}) toolbar.addAndMakeVisible(*b);
        addAndMakeVisible(toolbar);
    }
    addMouseListener(this, true);   // every click: an undo checkpoint first
    setWantsKeyboardFocus(true);
    setResizable(true, true);
    setResizeLimits(kMinW, kMinH, kMaxW, kMaxH);
    // the size this instance had (saved in the project), else the last size used by any instance, else the default
    auto size = p.editorSize();
    if (size.x <= 0) {
        const auto json = juce::JSON::parse(OndasProcessor::editorDefaultsFile());
        size = {static_cast<int>(json["width"]), static_cast<int>(json["height"])};
    }
    if (size.x <= 0 || size.y <= 0) size = {960, 680};
    ready = true;
    startTimerHz(8);
    setSize(std::clamp(size.x, kMinW, kMaxW), std::clamp(size.y, kMinH, kMaxH));
}

OndasEditor::~OndasEditor() {
    // remembered for new instances
    auto* o = new juce::DynamicObject();
    o->setProperty("width", getWidth());
    o->setProperty("height", getHeight());
    const auto f = OndasProcessor::editorDefaultsFile();
    f.getParentDirectory().createDirectory();
    f.replaceWithText(juce::JSON::toString(juce::var(o)));
    setLookAndFeel(nullptr);
}

void OndasEditor::paint(juce::Graphics& g) { g.fillAll(ui::palette::background); }

void OndasEditor::paintOverChildren(juce::Graphics& g) {
    // in the tab bar, before the tabs, at the views' scale
    g.addTransform(tabs.getTransform());
    ui::paintLogo(g, {16.f, 0.f, kLogoWidth - 24.f, 32.f}, ui::palette::accent, 22.f);
}

void OndasEditor::resized() {
    // the views are laid out for 960 x 680 and scaled with the window as a whole (text, controls and lines grow
    // with it); the layout fills the window's proportions at that scale
    const double s = std::clamp(std::min(getWidth() / 960.0, getHeight() / 680.0), 0.75, 2.5);
    tabs.setTransform(juce::AffineTransform::scale(static_cast<float>(s)));
    tabs.setBounds(0, 0, static_cast<int>(std::ceil(getWidth() / s)), static_cast<int>(std::ceil(getHeight() / s)));
    if (ready) static_cast<OndasProcessor&>(processor).setEditorSize(getWidth(), getHeight());
    // the tools, laid out at the 960 x 680 scale like the views
    const float w = static_cast<float>(tabs.getWidth());
    toolbar.setTransform(juce::AffineTransform::scale(static_cast<float>(s)));
    toolbar.setBounds(static_cast<int>(w - kToolsWidth), 0, static_cast<int>(kToolsWidth) - 10, 32);
    auto r = toolbar.getLocalBounds().withSizeKeepingCentre(toolbar.getWidth(), 22);
    presetsButton.setBounds(r.removeFromRight(74));
    r.removeFromRight(12);
    copyButton.setBounds(r.removeFromRight(62));
    bButton.setBounds(r.removeFromRight(30));
    aButton.setBounds(r.removeFromRight(30));
    r.removeFromRight(12);
    redoButton.setBounds(r.removeFromRight(52));
    undoButton.setBounds(r.removeFromRight(52));
}

void OndasEditor::timerCallback() {
    auto& p = static_cast<OndasProcessor&>(processor);
    undoButton.setEnabled(p.canUndo());
    redoButton.setEnabled(p.canRedo());
    aButton.setToggleState(p.currentAB() == 0, juce::dontSendNotification);
    bButton.setToggleState(p.currentAB() == 1, juce::dontSendNotification);
    const juce::String copy = p.currentAB() == 0 ? "A to B" : "B to A";
    if (copyButton.getButtonText() != copy) copyButton.setButtonText(copy);
}

void OndasEditor::mouseDown(const juce::MouseEvent& e) {
    // a click about to change something: what it changes can be undone (the undo/redo buttons excepted)
    for (auto* b : {&undoButton, &redoButton})
        if (e.eventComponent == b) return;
    static_cast<OndasProcessor&>(processor).checkpoint();
}

bool OndasEditor::keyPressed(const juce::KeyPress& k) {
    auto& p = static_cast<OndasProcessor&>(processor);
    const auto mods = k.getModifiers();
    if (mods.isCommandDown() && (k.getKeyCode() == 'Z' || k.getKeyCode() == 'z')) return mods.isShiftDown() ? p.redo() : p.undo();
    if (mods.isCommandDown() && (k.getKeyCode() == 'Y' || k.getKeyCode() == 'y')) return p.redo();
    return false;
}

void OndasEditor::showPresetsMenu() {
    auto& p = static_cast<OndasProcessor&>(processor);
    juce::PopupMenu m;
    m.addSectionHeader("EQ presets: bands and output gain");
    m.addItem(1, "Save as preset...");
    const auto files = OndasProcessor::presetsFolder().findChildFiles(juce::File::findFiles, false, "*.json");
    juce::Array<juce::File> sorted(files);
    struct ByName { static int compareElements(const juce::File& a, const juce::File& b) { return a.getFileName().compareNatural(b.getFileName()); } } cmp;
    sorted.sort(cmp);
    if (!sorted.isEmpty()) m.addSeparator();
    for (int i = 0; i < sorted.size(); ++i) m.addItem(100 + i, sorted[i].getFileNameWithoutExtension());
    m.addSeparator();
    m.addItem(2, "Open the presets folder");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(presetsButton), [this, &p, sorted](int r) {
        if (r >= 100 && r - 100 < sorted.size()) p.loadBandPreset(sorted[r - 100]);
        else if (r == 2) {
            OndasProcessor::presetsFolder().createDirectory();
            OndasProcessor::presetsFolder().startAsProcess();
        } else if (r == 1) {
            dialog = std::make_unique<juce::AlertWindow>("Save as preset", "The bands and the output gain, under this name.",
                                                         juce::MessageBoxIconType::NoIcon, this);
            dialog->addTextEditor("name", "My EQ", "Name:");
            dialog->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
            dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
            dialog->enterModalState(true, juce::ModalCallbackFunction::create([this, &p](int result) {
                const auto name = dialog ? dialog->getTextEditorContents("name").trim() : juce::String();
                if (dialog) dialog->setVisible(false);
                if (result == 1 && name.isNotEmpty()) p.saveBandPreset(name);
            }), false);
        }
    });
}
} // namespace ondas
