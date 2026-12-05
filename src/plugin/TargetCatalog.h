// Ondas EQ — the Smart tab's targets, as the target browser lists them:
// - Master profiles: the built-in neutral profile, the universal imported profile, and the genres the installed model
//   learnt (Genre > Sub-genre), each a smart profile made from the analysis files of its folder in
//   <data>/OndasEQ/analyses (created when missing), or from its tracks in the library while that folder is empty;
// - Imported profiles: the profiles converted from another EQ's files (ids "ref.*");
// - Analyses: the analysis files one by one, in their Genre > Sub-genre folders; one or several (averaged);
// - My references: the library tracks without a genre (frequency profiles of imported audio) and the profiles saved
//   by the user.
// The trained style profiles ("style.*") and the library's tracks with a genre are not listed. Favourites and recent
// targets are kept in <data>/OndasEQ/targets.json.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_core/juce_core.h>

#include "plugin/ReferenceLibrary.h"

#include <map>
#include <memory>
#include <vector>

namespace ondas {
class ProfileStore;

struct TargetNode {
    // key: "p:<profile id>", "m:<folder as a profile>", "g:<library genre as a profile>", "d:<folder averaged>", "f:<file>", "s:<library style>",
    // "t:<library track>"; empty for a branch
    juce::String key, name, detail;
    juce::String path;   // "Genre > Sub-genre" (for search results and recent targets)
    bool checkable = false;   // several can be used together (averaged)
    std::vector<std::unique_ptr<TargetNode>> children;
    TargetNode* parent = nullptr;

    [[nodiscard]] bool isBranch() const { return key.isEmpty(); }
    TargetNode& add(std::unique_ptr<TargetNode> n) {
        n->parent = this;
        children.push_back(std::move(n));
        return *children.back();
    }
};

class TargetCatalog {
public:
    enum Category { kFavourites, kRecent, kMaster, kImported, kAnalyses, kReferences, kNumCategories };
    static constexpr int kFirstBrowsed = kMaster;   // categories from here on are scanned (the others are lists)
    static juce::String categoryName(int c);

    // scans the profile store, the analyses folder and the reference library
    void build(const ProfileStore& profiles);

    [[nodiscard]] TargetNode& root(int category) { return roots[static_cast<size_t>(category)]; }
    [[nodiscard]] const TargetNode* find(const juce::String& key) const;
    // every target whose name or path contains all words of `text` (at most `limit`)
    [[nodiscard]] std::vector<const TargetNode*> search(const juce::String& text, int limit = 200) const;

    static juce::File analysesFolder();   // <data>/OndasEQ/analyses
    // the genre path of a folder of the analyses ("EDM/Techno"; empty when outside them)
    static juce::String genrePathOf(const juce::File& folder);
    static juce::File prefsFile();        // <data>/OndasEQ/targets.json
    static juce::File genresFile();       // <data>/OndasEQ/genres.json

    // style -> "Genre/Sub-genre/..." of the library tracks (created with the defaults when missing)
    static std::map<juce::String, juce::String> genreMap();
    static void setGenre(const juce::String& style, const juce::String& path);
    // a library track's genre path: its own, else the most precise of its styles' (a tie: the rarer style in the
    // library, e.g. "Atmospheric Drum & Bass" over "Jungle")
    static juce::String genreOf(const ReferenceLibrary::Entry& e, const ReferenceLibrary& lib,
                                const std::map<juce::String, juce::String>& map = genreMap());

    // favourites and recent targets (keys)
    [[nodiscard]] bool isFavourite(const juce::String& key) const { return favourites.contains(key); }
    void setFavourite(const juce::String& key, bool on);
    void addRecent(const juce::String& key);
    [[nodiscard]] const juce::StringArray& recentKeys() const { return recent; }
    void loadPrefs();
    void savePrefs() const;

    static constexpr int kMaxRecent = 12;

private:
    void index(const TargetNode& n);
    void rebuildLists();   // favourites and recent from their keys

    std::array<TargetNode, kNumCategories> roots;
    std::map<juce::String, const TargetNode*> byKey;
    juce::StringArray favourites, recent;
    juce::String builtFrom;   // signature of the sources the catalog was built from
};

} // namespace ondas
