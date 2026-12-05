// Ondas EQ — reference library: tracks analysed once for matching, each tagged with styles, kept in
// ~/.local/share/OndasEQ/library.json (analyses stored compressed). Matching toward a style uses the average of its
// tracks. Shared by the plug-in and the ondas_profile tool; not thread-safe (one owner per process).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <vector>

#include "dsp/Match.h"

namespace ondas {

namespace analysisio {
// analysis <-> compact text (seconds ":" base64 of zlib float32)
juce::String encode(const match::Analysis& a);
match::Analysis decode(const juce::String& text);
// an audio file (WAV, AIFF, FLAC, Ogg, MP3) analysed in both matching domains, or an analysis file (.manalysis,
// Mid/Side only); `stop` is polled between chunks
bool analyseFile(const juce::File& f, match::Analysis& ms, match::Analysis& lr, juce::String& error,
                 const std::function<bool()>& stop = [] { return false; });
} // namespace analysisio

class ReferenceLibrary {
public:
    struct Entry {
        juce::String path, name;
        juce::StringArray styles;
        juce::String genre;   // "Genre/Sub-genre/..." (empty: from its styles, see TargetCatalog::genreMap)
        match::Analysis ms, lr;
    };

    static juce::File file();
    // false when missing or unreadable (the library is then empty). Without analyses: only paths, names, styles and
    // genres, read from a small index kept next to the library (rebuilt from it when stale; the library is 100+ MB),
    // and such a library cannot be saved.
    bool load(bool withAnalyses = true);
    bool save() const;
    static juce::File indexFile();   // <data>/OndasEQ/library-index.json

    [[nodiscard]] const std::vector<Entry>& entries() const { return items; }
    [[nodiscard]] juce::StringArray styles() const;   // sorted, unique, case kept from first use
    [[nodiscard]] std::vector<const Entry*> withStyle(const juce::String& style) const;
    [[nodiscard]] const Entry* find(const juce::String& path) const;
    // adds or replaces by path; styles of an existing entry are merged, its genre kept unless a new one is given
    void put(Entry e);
    bool setStyles(const juce::String& path, const juce::StringArray& styles);
    // the genre path ("EDM/Techno/Minimal Techno"); its last part becomes the track's style
    bool setGenre(const juce::String& path, const juce::String& genre);
    // "EDM / Techno > Minimal Techno" -> "EDM/Techno/Minimal Techno"
    static juce::String parseGenre(const juce::String& text);
    bool remove(const juce::String& path);
    // "Techno; Minimal , House" -> {"Techno", "Minimal", "House"}
    static juce::StringArray parseStyles(const juce::String& text);

private:
    std::vector<Entry> items;
    bool analysesLoaded = true;
    bool loadIndex();
    void saveIndex() const;
};

} // namespace ondas
