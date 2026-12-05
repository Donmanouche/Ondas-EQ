// Ondas EQ — the Smart tab's target browser, drawn over the tab: categories on the left (favourites, recent, master
// profiles, imported profiles, analyses, my references), the targets on the right with a search box,
// Genre > Sub-genre drilling, a star for favourites and, where several targets can be averaged, check boxes and
// "Use selected". Choosing a target closes it.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "plugin/TargetCatalog.h"

namespace ondas::ui {

class TargetBrowser final : public juce::Component, private juce::ListBoxModel {
public:
    TargetBrowser(TargetCatalog& catalog, const juce::String& currentKey);
    ~TargetBrowser() override;

    // keys of the chosen targets (several: averaged) and a label for several
    std::function<void(const juce::StringArray& keys, const juce::String& label)> onChoose;
    std::function<void(int category)> onAddFiles;   // analyses (into a genre) or my references
    std::function<void()> onOpenFiles, onClose;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;
    bool keyPressed(const juce::KeyPress& k) override;

    void showCategory(int category);
    [[nodiscard]] juce::Rectangle<int> panelArea() const { return frame; }

private:
    int getNumRows() override { return static_cast<int>(rows.size()); }
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent& e) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent& e) override;

    void fill();   // rows from the open branch or the search
    void open(const TargetNode* n);
    void choose(const TargetNode& n);
    void updateButtons();
    [[nodiscard]] juce::Rectangle<int> categoryRow(int c) const;

    TargetCatalog& catalog;
    juce::String current;
    int category = TargetCatalog::kMaster;
    const TargetNode* branch = nullptr;   // the open branch (nullptr: the category's root)
    std::vector<const TargetNode*> rows;
    juce::StringArray checked;

    juce::Rectangle<int> frame, side, header;
    juce::TextEditor searchBox;
    juce::TextButton back{"Back"}, useSelected, addFiles{"Add files..."}, openFiles{"Open files..."}, close{"Close"};
    juce::ListBox list;
};

} // namespace ondas::ui
