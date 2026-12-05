// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ui/TargetBrowser.h"

#include "ui/Look.h"

namespace ondas::ui {
using namespace juce;
using namespace palette;

namespace {
constexpr int kSideWidth = 176, kCategoryHeight = 30, kRowHeight = 26;
const String kStar = String(CharPointer_UTF8("\xe2\x98\x85")), kChevron = String(CharPointer_UTF8("\xe2\x80\xba"));

String hint(int category) {
    switch (category) {
        case TargetCatalog::kFavourites: return "No favourite yet: click the star of a target.";
        case TargetCatalog::kRecent: return "No recent target yet.";
        case TargetCatalog::kMaster:
        case TargetCatalog::kAnalyses: return "No analysis file yet: put .manalysis files, in Genre / Sub-genre folders, in "
                                              + TargetCatalog::analysesFolder().getFullPathName();
        case TargetCatalog::kImported: return "No imported profile in the profile folder.";
        case TargetCatalog::kReferences: return "No reference yet: add audio files (WAV, FLAC, Ogg, MP3...); Ondas keeps their frequency profile.";
        default: return "Nothing here.";
    }
}
} // namespace

TargetBrowser::TargetBrowser(TargetCatalog& c, const String& currentKey) : catalog(c), current(currentKey) {
    setWantsKeyboardFocus(true);
    searchBox.setTextToShowWhenEmpty("Search all targets", dim);
    searchBox.onTextChange = [this] { fill(); };
    searchBox.onEscapeKey = [this] {
        if (searchBox.isEmpty()) {
            if (onClose) onClose();
        } else searchBox.clear();
    };
    back.onClick = [this] { open(branch ? branch->parent : nullptr); };
    useSelected.getProperties().set(kPrimary, true);
    useSelected.onClick = [this] {
        if (checked.isEmpty() || !onChoose) return;
        const bool refs = category == TargetCatalog::kReferences;
        onChoose(checked, String(checked.size()) + (refs ? " references" : " analyses"));
    };
    addFiles.onClick = [this] {
        if (onAddFiles) onAddFiles(category);
    };
    openFiles.setTooltip("Uses analysis files from another folder.");
    openFiles.onClick = [this] {
        if (onOpenFiles) onOpenFiles();
    };
    close.onClick = [this] {
        if (onClose) onClose();
    };
    list.setModel(this);
    list.setRowHeight(kRowHeight);
    list.setColour(ListBox::backgroundColourId, palette::plot);
    list.setOutlineThickness(0);
    for (Component* comp : {static_cast<Component*>(&searchBox), static_cast<Component*>(&back), static_cast<Component*>(&useSelected),
                            static_cast<Component*>(&addFiles), static_cast<Component*>(&openFiles), static_cast<Component*>(&close),
                            static_cast<Component*>(&list)})
        addAndMakeVisible(comp);

    // open where the current target is
    int start = TargetCatalog::kMaster;
    const TargetNode* at = nullptr;
    if (const auto* n = catalog.find(current)) {
        at = n->parent;
        const TargetNode* top = n;
        while (top->parent) top = top->parent;
        for (int c = TargetCatalog::kFirstBrowsed; c < TargetCatalog::kNumCategories; ++c)
            if (top == &catalog.root(c)) start = c;
    }
    showCategory(start);
    if (at && at->parent) open(at);
}

TargetBrowser::~TargetBrowser() { list.setModel(nullptr); }

void TargetBrowser::showCategory(int c) {
    category = std::clamp(c, 0, TargetCatalog::kNumCategories - 1);
    branch = nullptr;
    checked.clear();
    if (!searchBox.isEmpty()) searchBox.clear();
    fill();
    resized();
    repaint();
}

void TargetBrowser::open(const TargetNode* n) {
    branch = n && n->parent ? n : nullptr;   // a root is shown as the category itself
    fill();
    repaint();
}

void TargetBrowser::fill() {
    rows.clear();
    const auto q = searchBox.getText().trim();
    if (q.isNotEmpty()) rows = catalog.search(q);
    else {
        const auto& n = branch ? *branch : catalog.root(category);
        for (const auto& ch : n.children) rows.push_back(ch.get());
    }
    list.updateContent();
    list.repaint();
    updateButtons();
}

void TargetBrowser::updateButtons() {
    const bool searching = searchBox.getText().trim().isNotEmpty();
    back.setVisible(branch != nullptr && !searching);
    const bool multi = !searching && (category == TargetCatalog::kAnalyses || category == TargetCatalog::kReferences);
    useSelected.setVisible(multi);
    useSelected.setEnabled(!checked.isEmpty());
    useSelected.setButtonText(checked.isEmpty() ? String("Use selected") : "Use selected (" + String(checked.size()) + ")");
    addFiles.setVisible((category == TargetCatalog::kReferences || category == TargetCatalog::kAnalyses) && !searching);
    addFiles.setTooltip(category == TargetCatalog::kAnalyses
                            ? "Analyses tracks (audio files) into a genre: Ondas keeps their frequency profile, then uses them."
                            : "Adds audio files to your references: Ondas keeps their frequency profile, then uses them.");
    openFiles.setVisible(category == TargetCatalog::kAnalyses && !searching);
    resized();
}

Rectangle<int> TargetBrowser::categoryRow(int c) const {
    return {side.getX() + 6, side.getY() + 40 + c * kCategoryHeight + (c >= TargetCatalog::kFirstBrowsed ? 10 : 0), side.getWidth() - 12,
            kCategoryHeight - 2};
}

void TargetBrowser::resized() {
    const auto b = getLocalBounds();
    frame = b.reduced(std::max(16, (b.getWidth() - 760) / 2), std::max(12, (b.getHeight() - 470) / 2)).withY(b.getY() + 46);
    frame.setHeight(std::min(frame.getHeight(), b.getBottom() - frame.getY() - 12));
    auto r = frame.reduced(1);
    side = r.removeFromLeft(kSideWidth);
    r.reduce(12, 10);
    auto top = r.removeFromTop(28);
    close.setBounds(top.removeFromRight(64));
    top.removeFromRight(8);
    searchBox.setBounds(top);
    r.removeFromTop(8);
    header = r.removeFromTop(26);
    auto h = header;
    back.setBounds(back.isVisible() ? h.removeFromLeft(64).withSizeKeepingCentre(64, 22) : Rectangle<int>());
    auto foot = r.removeFromBottom(28);
    r.removeFromBottom(8);
    useSelected.setBounds(foot.removeFromRight(140));
    foot.removeFromRight(8);
    if (addFiles.isVisible()) addFiles.setBounds(foot.removeFromLeft(110));
    foot.removeFromLeft(8);
    if (openFiles.isVisible()) openFiles.setBounds(foot.removeFromLeft(110));
    list.setBounds(r);
}

void TargetBrowser::paint(Graphics& g) {
    g.fillAll(Colours::black.withAlpha(0.45f));
    const auto pf = frame.toFloat();
    g.setColour(background);
    g.fillRoundedRectangle(pf, 10.f);
    g.setColour(palette::panel);
    g.fillRoundedRectangle(side.toFloat().withTrimmedRight(-1.f), 10.f);
    g.fillRect(side.toFloat().withTrimmedLeft(side.getWidth() - 12.f));
    g.setColour(line);
    g.drawRoundedRectangle(pf.reduced(0.5f), 10.f, 1.f);
    // categories
    g.setColour(text);
    g.setFont(FontOptions(14.f, Font::bold));
    g.drawText("Target", side.withHeight(38).reduced(14, 0), Justification::centredLeft);
    const bool searching = searchBox.getText().trim().isNotEmpty();
    for (int c = 0; c < TargetCatalog::kNumCategories; ++c) {
        const auto row = categoryRow(c);
        const bool on = c == category && !searching;
        if (on) {
            g.setColour(accentFill);
            g.fillRoundedRectangle(row.toFloat(), 6.f);
        }
        g.setColour(on ? accentText : text);
        g.setFont(FontOptions(13.f));
        g.drawText(TargetCatalog::categoryName(c), row.reduced(10, 0), Justification::centredLeft);
        int n = 0;
        if (c == TargetCatalog::kFavourites || c == TargetCatalog::kRecent) n = static_cast<int>(catalog.root(c).children.size());
        if (n > 0) {
            g.setColour(dim);
            g.setFont(FontOptions(11.f));
            g.drawText(String(n), row.reduced(10, 0), Justification::centredRight);
        }
    }
    g.setColour(divider);
    g.fillRect(side.getX() + 14, categoryRow(TargetCatalog::kFirstBrowsed).getY() - 6, side.getWidth() - 28, 1);
    // header: where we are
    g.setColour(dim);
    g.setFont(FontOptions(12.f));
    auto h = header.withTrimmedLeft(back.isVisible() ? 72 : 2);
    const String where = searching ? String(static_cast<int>(rows.size())) + " results"
                         : branch   ? TargetCatalog::categoryName(category) + " " + kChevron + " " + branch->path
                                    : TargetCatalog::categoryName(category);
    g.drawText(where, h, Justification::centredLeft, true);
    if (rows.empty()) {
        g.setColour(dim);
        g.drawFittedText(searching ? String("No target matches.") : hint(category), list.getBounds().reduced(16), Justification::centredTop, 3);
    }
}

void TargetBrowser::paintListBoxItem(int row, Graphics& g, int width, int height, bool) {
    if (row < 0 || row >= static_cast<int>(rows.size())) return;
    const auto& n = *rows[static_cast<size_t>(row)];
    auto r = Rectangle<int>(0, 0, width, height).reduced(6, 1);
    const bool isCurrent = !n.isBranch() && n.key == current;
    if (isCurrent) {
        g.setColour(accentFill);
        g.fillRoundedRectangle(r.toFloat(), 5.f);
    }
    r.removeFromLeft(6);
    const bool searching = searchBox.getText().trim().isNotEmpty();
    if (n.checkable && !searching) {
        const auto box = r.removeFromLeft(16).withSizeKeepingCentre(13, 13).toFloat();
        const bool on = checked.contains(n.key);
        g.setColour(on ? accent : line);
        if (on) g.fillRoundedRectangle(box, 3.f);
        else g.drawRoundedRectangle(box, 3.f, 1.2f);
        if (on) {
            Path tick;
            tick.startNewSubPath(box.getX() + 3.f, box.getCentreY());
            tick.lineTo(box.getX() + 5.5f, box.getBottom() - 3.5f);
            tick.lineTo(box.getRight() - 3.f, box.getY() + 3.5f);
            g.setColour(background);
            g.strokePath(tick, PathStrokeType(1.6f));
        }
        r.removeFromLeft(6);
    }
    // star (targets), chevron (branches)
    auto right = r.removeFromRight(24);
    if (n.isBranch()) {
        g.setColour(dim);
        g.setFont(FontOptions(16.f));
        g.drawText(kChevron, right, Justification::centred);
    } else {
        const bool fav = catalog.isFavourite(n.key);
        g.setColour(fav ? mid : line);
        g.setFont(FontOptions(14.f));
        g.drawText(kStar, right, Justification::centred);
    }
    g.setFont(FontOptions(11.5f));
    const String detail = searching && n.path.isNotEmpty() && n.path != n.name ? n.path : n.detail;
    const int dw = detail.isEmpty() ? 0 : std::min(r.getWidth() / 2, GlyphArrangement::getStringWidthInt(g.getCurrentFont(), detail) + 12);
    g.setColour(dim);
    g.drawText(detail, r.removeFromRight(dw), Justification::centredRight, true);
    g.setColour(isCurrent ? accentText : text);
    g.setFont(FontOptions(13.f, n.isBranch() ? Font::bold : Font::plain));
    g.drawText(n.name, r, Justification::centredLeft, true);
}

void TargetBrowser::listBoxItemClicked(int row, const MouseEvent& e) {
    if (row < 0 || row >= static_cast<int>(rows.size())) return;
    const auto& n = *rows[static_cast<size_t>(row)];
    const int width = list.getVisibleRowWidth();
    if (n.isBranch()) {
        if (searchBox.getText().trim().isNotEmpty()) searchBox.clear();
        open(&n);
        return;
    }
    if (e.x > width - 36) {   // the star
        catalog.setFavourite(n.key, !catalog.isFavourite(n.key));
        if (category == TargetCatalog::kFavourites) fill();
        list.repaint();
        repaint();
        return;
    }
    if (n.checkable && searchBox.getText().trim().isEmpty()) {
        if (checked.contains(n.key)) checked.removeString(n.key);
        else checked.add(n.key);
        updateButtons();
        list.repaintRow(row);
        return;
    }
    choose(n);
}

void TargetBrowser::listBoxItemDoubleClicked(int row, const MouseEvent& e) {
    if (row < 0 || row >= static_cast<int>(rows.size())) return;
    const auto& n = *rows[static_cast<size_t>(row)];
    if (!n.isBranch() && n.checkable && e.x <= list.getVisibleRowWidth() - 36) choose(n);   // one alone
}

void TargetBrowser::choose(const TargetNode& n) {
    if (onChoose) onChoose(StringArray(n.key), n.path.isNotEmpty() ? n.path : n.name);
}

void TargetBrowser::mouseDown(const MouseEvent& e) {
    const auto p = e.getPosition();
    if (!frame.contains(p)) {
        if (onClose) onClose();
        return;
    }
    for (int c = 0; c < TargetCatalog::kNumCategories; ++c)
        if (categoryRow(c).contains(p)) showCategory(c);
}

bool TargetBrowser::keyPressed(const KeyPress& k) {
    if (k == KeyPress::escapeKey) {
        if (onClose) onClose();
        return true;
    }
    return false;
}

} // namespace ondas::ui
