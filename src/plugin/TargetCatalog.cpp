// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/TargetCatalog.h"

#include "plugin/ProfileStore.h"
#include "plugin/ReferenceLibrary.h"

#include <set>

namespace ondas {
using namespace juce;

namespace {
const String kSep = String(CharPointer_UTF8(" \xe2\x80\xba "));   // " > "
const char* kFilePattern = "*.manalysis;*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3";

std::unique_ptr<TargetNode> leaf(const String& key, const String& name, const String& detail, const String& path,
                                 bool checkable = false) {
    auto n = std::make_unique<TargetNode>();
    n->key = key;
    n->name = name;
    n->detail = detail;
    n->path = path;
    n->checkable = checkable;
    return n;
}

std::unique_ptr<TargetNode> branch(const String& name, const String& path) { return leaf({}, name, {}, path); }

// the branch for `parts` under `root` (created as needed)
TargetNode& branchAt(TargetNode& root, const StringArray& parts) {
    TargetNode* at = &root;
    String path;
    for (const auto& p : parts) {
        path = path.isEmpty() ? p : path + kSep + p;
        TargetNode* next = nullptr;
        for (auto& c : at->children)
            if (c->isBranch() && c->name == p) next = c.get();
        at = next ? next : &at->add(branch(p, path));
    }
    return *at;
}

String countText(int n, const char* one, const char* many) { return String(n) + " " + (n == 1 ? one : many); }

int countFiles(const File& dir) {
    int n = 0;
    for (const auto& e : RangedDirectoryIterator(dir, true, kFilePattern, File::findFiles)) {
        ignoreUnused(e);
        ++n;
    }
    return n;
}

// a folder of analysis files: Genres (withFiles false) lists folders, each used as the average of its files;
// Analyses (withFiles true) lists the files too
void addFolder(TargetNode& parent, const File& dir, const String& path, bool withFiles) {
    auto subs = dir.findChildFiles(File::findDirectories, false);
    subs.sort();
    auto files = dir.findChildFiles(File::findFiles, false, kFilePattern);
    files.sort();
    const int total = countFiles(dir);
    if (total == 0) return;
    const auto name = dir.getFileName();
    const auto here = path.isEmpty() ? name : path + kSep + name;
    const auto detail = countText(total, "file", "files");
    if (subs.isEmpty() && !withFiles) {
        parent.add(leaf("m:" + dir.getFullPathName(), name, detail, here));
        return;
    }
    auto& b = parent.add(branch(name, here));
    b.detail = detail;
    if (!withFiles) b.add(leaf("m:" + dir.getFullPathName(), "All of " + name, detail, here));
    for (const auto& s : subs) addFolder(b, s, here, withFiles);
    if (withFiles)
        for (const auto& f : files) b.add(leaf("f:" + f.getFullPathName(), f.getFileNameWithoutExtension(), {}, here, true));
}

// the analyses folder's top level, skipping single-folder levels (a pack holding the genres)
File analysesTop(File dir) {
    for (int guard = 0; guard < 4; ++guard) {
        const auto subs = dir.findChildFiles(File::findDirectories, false);
        if (subs.size() != 1 || !dir.findChildFiles(File::findFiles, false, kFilePattern).isEmpty()) break;
        dir = subs[0];
    }
    return dir;
}

void addTop(TargetNode& root, const File& top, bool withFiles) {
    auto subs = top.findChildFiles(File::findDirectories, false);
    subs.sort();
    for (const auto& s : subs) addFolder(root, s, {}, withFiles);
    auto files = top.findChildFiles(File::findFiles, false, kFilePattern);
    files.sort();
    if (withFiles)
        for (const auto& f : files) root.add(leaf("f:" + f.getFullPathName(), f.getFileNameWithoutExtension(), {}, {}, true));
}
} // namespace

String TargetCatalog::categoryName(int c) {
    switch (c) {
        case kFavourites: return "Favourites";
        case kRecent: return "Recent";
        case kMaster: return "Master profiles";
        case kImported: return "Smart EQ 4 profiles";
        case kAnalyses: return "Analyses";
        case kReferences: return "My references";
        default: return {};
    }
}

File TargetCatalog::analysesFolder() { return ProfileStore::folder().getParentDirectory().getChildFile("analyses"); }
String TargetCatalog::genrePathOf(const File& folder) {
    const auto top = analysesTop(analysesFolder());
    if (!folder.isAChildOf(top)) return {};
    return folder.getRelativePathFrom(top).replaceCharacter(File::getSeparatorChar(), '/');
}

File TargetCatalog::prefsFile() { return ProfileStore::folder().getParentDirectory().getChildFile("targets.json"); }
File TargetCatalog::genresFile() { return ProfileStore::folder().getParentDirectory().getChildFile("genres.json"); }

std::map<String, String> TargetCatalog::genreMap() {
    std::map<String, String> m;
    const auto json = JSON::parse(genresFile());
    if (auto* o = json["genres"].getDynamicObject()) {
        for (const auto& p : o->getProperties()) m[p.name.toString().toLowerCase()] = p.value.toString();
        return m;
    }
    // defaults: the styles of the tracks learnt so far
    const char* defaults[][2] = {{"Techno", "EDM/Techno"},
                                 {"Minimal Techno", "EDM/Techno/Minimal Techno"},
                                 {"Melodic Techno", "EDM/Techno/Melodic Techno"},
                                 {"Dark Ambient Techno", "EDM/Techno/Dark Ambient Techno"},
                                 {"Drum and bass", "EDM/Drum & Bass"},
                                 {"Drum & Bass", "EDM/Drum & Bass"},
                                 {"Jungle", "EDM/Drum & Bass/Jungle"},
                                 {"Atmospheric Drum & Bass", "EDM/Drum & Bass/Atmospheric Drum & Bass"},
                                 {"Ambient", "EDM/Ambient"},
                                 {"Dark Ambient", "EDM/Ambient/Dark Ambient"},
                                 {"Electronica", "EDM/Electronica"},
                                 {"IDM", "EDM/Electronica/IDM"}};
    auto* o = new DynamicObject();
    for (const auto& d : defaults) {
        m[String(d[0]).toLowerCase()] = d[1];
        o->setProperty(d[0], d[1]);
    }
    auto* root = new DynamicObject();
    root->setProperty("format", "ondas-genres");
    root->setProperty("genres", var(o));
    genresFile().getParentDirectory().createDirectory();
    genresFile().replaceWithText(JSON::toString(var(root)));
    return m;
}

String TargetCatalog::genreOf(const ReferenceLibrary::Entry& e, const ReferenceLibrary& lib, const std::map<String, String>& map) {
    if (e.genre.isNotEmpty()) return e.genre;
    String best;
    int bestDepth = 0;
    size_t bestCount = 0;
    for (const auto& st : e.styles) {
        const auto it = map.find(st.toLowerCase());
        const String g = it != map.end() ? it->second : "EDM/" + st;
        const int depth = StringArray::fromTokens(g, "/", {}).size();
        const size_t count = lib.withStyle(st).size();
        if (depth > bestDepth || (depth == bestDepth && count < bestCount)) {
            best = g;
            bestDepth = depth;
            bestCount = count;
        }
    }
    return best;
}

void TargetCatalog::setGenre(const String& style, const String& path) {
    genreMap();   // the file exists from here on
    auto json = JSON::parse(genresFile());
    if (auto* o = json["genres"].getDynamicObject()) {
        o->setProperty(style, path);
        genresFile().replaceWithText(JSON::toString(json));
    }
}

namespace {
// what the catalog is made from: rebuilt only when one of these changes
String sourcesSignature() {
    String sig;
    auto add = [&sig](const File& f) { sig << f.getFullPathName() << '=' << f.getSize() << '@' << f.getLastModificationTime().toMilliseconds() << ';'; };
    add(ReferenceLibrary::file());
    add(TargetCatalog::genresFile());
    add(ProfileStore::modelFile());
    const auto top = TargetCatalog::analysesFolder();
    if (top.isDirectory()) {   // folders only: a file added or removed changes its folder's date
        add(top);
        for (const auto& d : RangedDirectoryIterator(top, true, "*", File::findDirectories)) add(d.getFile());
    }
    return sig;
}
} // namespace

void TargetCatalog::build(const ProfileStore& profiles) {
    const auto sig = sourcesSignature();
    if (sig == builtFrom && !byKey.empty()) {   // nothing changed since the last opening
        loadPrefs();
        return;
    }
    for (auto& r : roots) r.children.clear();
    byKey.clear();

    // profiles: the neutral one and the universal one head the master profiles; trained styles are not listed
    std::unique_ptr<TargetNode> universal;
    for (int i = 0; i < profiles.size(); ++i) {
        const auto p = profiles.get(i);
        const String id(p.id), name(p.name);
        if (id.startsWith("style.")) continue;
        StringArray parts;
        parts.addTokens(name, "|", {});
        parts.trim();
        parts.removeEmptyStrings();
        if (parts.isEmpty()) continue;
        if (id.startsWith("ondas.")) {
            root(kMaster).add(leaf("p:" + id, parts[0], "built-in", parts[0]));
            continue;
        }
        if (id.startsWith("ref.") && parts.size() == 2 && parts[1] == "Universal")   // also at the top of the master profiles
            universal = leaf("p:" + id, "Universal", "profile", "Universal");
        const bool imported = id.startsWith("ref.");
        if (parts.size() > 1 && (imported ? parts[0] == "Ref" : parts[0] == "User")) parts.remove(0);
        const auto last = parts[parts.size() - 1];
        parts.remove(parts.size() - 1);
        const auto path = parts.joinIntoString(kSep);
        branchAt(root(imported ? kImported : kReferences), parts)
            .add(leaf("p:" + id, last, "profile", path.isEmpty() ? last : path + kSep + last));
    }

    if (universal) root(kMaster).add(std::move(universal));

    // the reference library and the genres the installed model learnt (all the library's genres without a model)
    ReferenceLibrary lib;
    lib.load(false);   // names and genres only (from the index)
    const auto genres = genreMap();
    std::set<String> learnt;
    const var model = JSON::parse(ProfileStore::modelFile());   // kept: the paths below point into it
    if (const auto* paths = model["trained_on"]["paths"].getArray())
        for (const auto& v : *paths) learnt.insert(v.toString());
    std::map<String, int> trained;   // genre path (and each parent) -> tracks
    for (const auto& e : lib.entries()) {
        StringArray parts;
        parts.addTokens(genreOf(e, lib, genres), "/", {});
        parts.trim();
        parts.removeEmptyStrings();
        if (parts.isEmpty()) {   // no genre: my references
            root(kReferences).add(leaf("t:" + e.path, e.name, "reference", "My references", true));
            continue;
        }
        if (!learnt.empty() && learnt.count(e.path) == 0) continue;
        for (int d = 1; d <= parts.size(); ++d) ++trained[parts.joinIntoString("/", 0, d)];
    }

    // master profiles: the trained genres (their folders are created when missing), each from its analysis files
    // when its folder has some, else from its tracks in the library
    const auto top = analysesTop(analysesFolder());
    for (const auto& [path, count] : trained) {   // sorted: parents before children
        StringArray parts;
        parts.addTokens(path, "/", {});
        const auto name = parts[parts.size() - 1];
        // a genre added by the user gets its folder, where analysis files can be put later
        const File folder = top.isDirectory() ? top.getChildFile(path) : File();
        if (top.isDirectory() && !folder.isDirectory()) folder.createDirectory();
        const bool master = folder.isDirectory() && countFiles(folder) > 0;
        const String key = master ? "m:" + folder.getFullPathName() : "g:" + path;
        // the profile: the analysis files under the folder and the library's tracks of the genre and its sub-genres
        const String detail = master ? countText(countFiles(folder), "analysis", "analyses") + " + " + countText(count, "track", "tracks")
                                     : countText(count, "track", "tracks");
        const auto shown = parts.joinIntoString(kSep);
        const bool hasChildren = trained.upper_bound(path + "/") != trained.end()
                                 && trained.upper_bound(path + "/")->first.startsWith(path + "/");
        if (hasChildren) {
            auto& b = branchAt(root(kMaster), parts);
            b.detail = detail;
            b.add(leaf(key, "All of " + name, detail, shown));
        } else {
            StringArray up = parts;
            up.remove(up.size() - 1);
            branchAt(root(kMaster), up).add(leaf(key, name, detail, shown));
        }
    }

    // analyses: the analysis files one by one (the library's tracks are no longer listed there)
    if (top.isDirectory()) addTop(root(kAnalyses), top, true);

    for (int c = kFirstBrowsed; c < kNumCategories; ++c) index(root(c));
    loadPrefs();
    builtFrom = sourcesSignature();   // after building: the genre folders it may have created count as seen
}

void TargetCatalog::index(const TargetNode& n) {
    for (const auto& c : n.children) {
        if (!c->isBranch()) byKey.emplace(c->key, c.get());
        index(*c);
    }
}

const TargetNode* TargetCatalog::find(const String& key) const {
    const auto it = byKey.find(key);
    return it == byKey.end() ? nullptr : it->second;
}

std::vector<const TargetNode*> TargetCatalog::search(const String& text, int limit) const {
    StringArray words;
    words.addTokens(text.toLowerCase(), " ", {});
    words.removeEmptyStrings();
    std::vector<const TargetNode*> out;
    if (words.isEmpty()) return out;
    for (int c = kFirstBrowsed; c < kNumCategories && static_cast<int>(out.size()) < limit; ++c) {
        std::function<void(const TargetNode&)> walk = [&](const TargetNode& n) {
            for (const auto& ch : n.children) {
                if (static_cast<int>(out.size()) >= limit) return;
                if (!ch->isBranch()) {
                    const auto hay = (ch->path + " " + ch->name).toLowerCase();
                    bool all = true;
                    for (const auto& w : words) all = all && hay.contains(w);
                    if (all) out.push_back(ch.get());
                }
                walk(*ch);
            }
        };
        walk(roots[static_cast<size_t>(c)]);
    }
    return out;
}

void TargetCatalog::setFavourite(const String& key, bool on) {
    if (on) favourites.addIfNotAlreadyThere(key);
    else favourites.removeString(key);
    savePrefs();
    rebuildLists();
}

void TargetCatalog::addRecent(const String& key) {
    if (key.isEmpty()) return;
    recent.removeString(key);
    recent.insert(0, key);
    while (recent.size() > kMaxRecent) recent.remove(recent.size() - 1);
    savePrefs();
    rebuildLists();
}

void TargetCatalog::loadPrefs() {
    favourites.clear();
    recent.clear();
    const auto json = JSON::parse(prefsFile());
    if (const auto* a = json["favourites"].getArray())
        for (const auto& v : *a) favourites.addIfNotAlreadyThere(v.toString());
    if (const auto* a = json["recent"].getArray())
        for (const auto& v : *a) recent.addIfNotAlreadyThere(v.toString());
    rebuildLists();
}

void TargetCatalog::savePrefs() const {
    auto* o = new DynamicObject();
    Array<var> f, r;
    for (const auto& k : favourites) f.add(k);
    for (const auto& k : recent) r.add(k);
    o->setProperty("format", "ondas-targets");
    o->setProperty("favourites", f);
    o->setProperty("recent", r);
    prefsFile().getParentDirectory().createDirectory();
    prefsFile().replaceWithText(JSON::toString(var(o), true));
}

void TargetCatalog::rebuildLists() {
    for (int c : {kFavourites, kRecent}) {
        auto& r = root(c);
        r.children.clear();
        for (const auto& k : c == kFavourites ? favourites : recent)
            if (const auto* n = find(k)) r.add(leaf(n->key, n->name, n->detail, n->path));
    }
}

} // namespace ondas
