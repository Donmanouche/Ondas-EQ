// Ondas EQ — group overview. Left: the group's tracks by layer (Front / Middle / Back) and the free instances, each
// as a card with its input spectrum, its total curve and the group's cut (the frequencies it gives up); cards are
// dragged between layers or out of the group, and clicking one shows it on the right. Right: two mini EQs, this
// track and the selected one, with their bands editable from here (other instances are edited remotely).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "group/GroupNode.h"

namespace ondas {
class OndasProcessor;

namespace ui {

class GroupView final : public juce::Component, public juce::DragAndDropContainer, private juce::Timer {
public:
    explicit GroupView(OndasProcessor& p);
    ~GroupView() override;
    void paint(juce::Graphics& g) override;
    void resized() override;

    static juce::String displayName(const group::MemberInfo& m);
    static juce::String uuidText(const group::Uuid& u);
    // the track picture shared by the cards and the mini EQs: spectrum, curve, group cut
    static void paintTrack(juce::Graphics& g, juce::Rectangle<float> r, const group::Display* d, double rangeDb, bool grid);

    class Card;
    class Row;
    class MiniEq;

    void select(const group::Uuid& u);   // shown in the lower mini EQ
    void send(const group::Uuid& target, group::Command::Action a, int grp = -1,
              unmask::Layer layer = unmask::Layer::Middle, bool value = false);
    void sendParam(const group::Uuid& target, const juce::String& id, float value);
    // hearing what one track gives up to the group (one track at a time); `on` false: none
    void setListen(const group::Uuid& target, bool on);
    [[nodiscard]] bool isListened(const group::Uuid& u) const;

private:
    void timerCallback() override;
    void refresh();
    void dropped(int rowIndex, const juce::String& uuid);   // 0..2 = layers, 3 = free instances
    void joinFromCombo();
    void createGroup();
    void learnAll();
    void dissolve();
    [[nodiscard]] int localGroup() const;
    [[nodiscard]] unmask::Layer localLayer() const;
    [[nodiscard]] const group::MemberInfo* findMember(const group::Uuid& u) const;

    OndasProcessor& proc;
    std::vector<group::MemberInfo> instances;
    group::Uuid selected{};
    bool hasSelection = false;
    juce::Label title, status, impactLabel, depthLabel;
    juce::Slider depth;   // the group's depth, sent to every member
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> depthAttachment;
    void sendDepth();
    size_t membersSeen = 0;
    group::Uuid listenTarget{};
    bool listenOn = false;
    juce::ComboBox groupBox;
    juce::TextButton createButton{"Create new group"}, learnButton{"Learn all"}, dissolveButton{"Dissolve group"};
    juce::Slider impact;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> impactAttachment;
    juce::ToggleButton dynamicToggle{"Dynamic"};
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> dynamicAttachment;
    std::array<std::unique_ptr<Row>, 4> rows;
    juce::Component rowsContent;   // before the viewport: it outlives it
    juce::Viewport rowsViewport;   // the layers scroll when the window is short
    std::unique_ptr<MiniEq> mineEq, otherEq;
    juce::Rectangle<int> divider;
    juce::String lastSignature;
};

} // namespace ui
} // namespace ondas
