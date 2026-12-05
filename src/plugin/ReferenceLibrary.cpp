// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/ReferenceLibrary.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include "dsp/AnalysisFile.h"

namespace ondas {
using namespace juce;

namespace analysisio {
namespace {
bool juceInflate(const uint8_t* d, size_t n, std::vector<uint8_t>& out) {
    MemoryInputStream in(d, n, false);
    GZIPDecompressorInputStream z(&in, false, GZIPDecompressorInputStream::zlibFormat);
    MemoryBlock mb;
    z.readIntoMemoryBlock(mb);
    if (z.isExhausted() == false || mb.getSize() == 0) return false;
    out.assign(static_cast<const uint8_t*>(mb.getData()), static_cast<const uint8_t*>(mb.getData()) + mb.getSize());
    return true;
}
} // namespace

String encode(const match::Analysis& a) {
    if (!a.defined) return {};
    MemoryOutputStream raw;
    for (const auto* set : {&a.avg, &a.max})
        for (const auto& ch : *set)
            for (int i = 0; i < match::kPoints; ++i)
                raw.writeFloat(ch.size() == static_cast<size_t>(match::kPoints) ? static_cast<float>(ch[static_cast<size_t>(i)]) : 0.f);
    MemoryOutputStream z;
    {
        GZIPCompressorOutputStream gz(z, 9, GZIPCompressorOutputStream::windowBitsRaw);
        gz.write(raw.getData(), raw.getDataSize());
    }
    return String(a.seconds) + ":" + z.getMemoryBlock().toBase64Encoding();
}

match::Analysis decode(const String& text) {
    match::Analysis a;
    if (!text.containsChar(':')) return a;
    MemoryBlock z;
    if (!z.fromBase64Encoding(text.fromFirstOccurrenceOf(":", false, false))) return a;
    MemoryInputStream zin(z, false);
    GZIPDecompressorInputStream gz(&zin, false, GZIPDecompressorInputStream::deflateFormat);
    MemoryBlock raw;
    gz.readIntoMemoryBlock(raw);
    if (raw.getSize() != static_cast<size_t>(4 * match::kPoints) * sizeof(float)) return a;
    MemoryInputStream in(raw, false);
    for (auto* set : {&a.avg, &a.max})
        for (auto& ch : *set) {
            ch.resize(match::kPoints);
            for (auto& v : ch) v = in.readFloat();
        }
    a.defined = true;
    a.seconds = text.upToFirstOccurrenceOf(":", false, false).getDoubleValue();
    return a;
}

bool analyseFile(const File& f, match::Analysis& msOut, match::Analysis& lrOut, String& error, const std::function<bool()>& stop) {
    if (f.hasFileExtension("manalysis")) {
        MemoryBlock mb;
        if (!f.loadFileAsData(mb)) {
            error = "cannot read " + f.getFileName();
            return false;
        }
        std::vector<uint8_t> bytes(static_cast<const uint8_t*>(mb.getData()), static_cast<const uint8_t*>(mb.getData()) + mb.getSize());
        match::ImportedAnalysis imported;
        std::string why;
        if (!match::readAnalysisFile(bytes, juceInflate, imported, why)) {
            error = f.getFileName() + ": " + String(why);
            return false;
        }
        msOut = match::fromImported(imported);
        lrOut = {};   // the file holds one domain (Mid/Side in its default mode)
        return true;
    }
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(f));
    if (!reader) {
        error = "cannot read " + f.getFileName() + " (WAV, AIFF, FLAC, Ogg or MP3)";
        return false;
    }
    match::Analyzer ms(reader->sampleRate), lr(reader->sampleRate);
    const int chunk = 1 << 16;
    AudioBuffer<float> buf(2, chunk);
    std::vector<float> m(chunk), s(chunk);
    for (int64 pos = 0; pos < reader->lengthInSamples && !stop(); pos += chunk) {
        const int n = static_cast<int>(std::min<int64>(chunk, reader->lengthInSamples - pos));
        reader->read(&buf, 0, n, pos, true, true);
        const float* l = buf.getReadPointer(0);
        const float* r = reader->numChannels > 1 ? buf.getReadPointer(1) : l;
        for (int i = 0; i < n; ++i) {
            m[static_cast<size_t>(i)] = 0.5f * (l[i] + r[i]);
            s[static_cast<size_t>(i)] = 0.5f * (l[i] - r[i]);
        }
        ms.push(m.data(), s.data(), n);
        lr.push(l, r, n);
    }
    if (!ms.hasData()) {
        error = f.getFileName() + " is too short";
        return false;
    }
    msOut = ms.result();
    lrOut = lr.result();
    return true;
}
} // namespace analysisio

File ReferenceLibrary::file() {
    const auto xdg = SystemStats::getEnvironmentVariable("XDG_DATA_HOME", {});
    const File base = xdg.isNotEmpty() ? File(xdg) : File::getSpecialLocation(File::userHomeDirectory).getChildFile(".local/share");
    return base.getChildFile("OndasEQ/library.json");
}

File ReferenceLibrary::indexFile() { return file().getSiblingFile("library-index.json"); }

namespace {
String libraryStamp() {   // what the index is valid for
    const auto f = ReferenceLibrary::file();
    return String(f.getSize()) + ":" + String(f.getLastModificationTime().toMilliseconds());
}
} // namespace

bool ReferenceLibrary::loadIndex() {
    const auto json = JSON::parse(indexFile());
    if (json["format"].toString() != "ondas-library-index" || json["stamp"].toString() != libraryStamp()) return false;
    items.clear();
    if (const auto* list = json["tracks"].getArray())
        for (const auto& v : *list) {
            Entry e;
            e.path = v["path"].toString();
            e.name = v["name"].toString();
            if (const auto* st = v["styles"].getArray())
                for (const auto& s : *st) e.styles.add(s.toString());
            e.genre = v["genre"].toString();
            if (e.name.isNotEmpty()) items.push_back(std::move(e));
        }
    return true;
}

void ReferenceLibrary::saveIndex() const {
    auto* root = new DynamicObject();
    root->setProperty("format", "ondas-library-index");
    root->setProperty("stamp", libraryStamp());
    Array<var> list;
    for (const auto& e : items) {
        auto* o = new DynamicObject();
        o->setProperty("path", e.path);
        o->setProperty("name", e.name);
        Array<var> st;
        for (const auto& s : e.styles) st.add(s);
        o->setProperty("styles", st);
        if (e.genre.isNotEmpty()) o->setProperty("genre", e.genre);
        list.add(var(o));
    }
    root->setProperty("tracks", list);
    indexFile().replaceWithText(JSON::toString(var(root)));
}

bool ReferenceLibrary::load(bool withAnalyses) {
    analysesLoaded = withAnalyses;
    if (!withAnalyses && loadIndex()) return true;
    items.clear();
    const auto json = JSON::parse(file());
    if (json["format"].toString() != "ondas-library") return false;
    if (const auto* list = json["tracks"].getArray())
        for (const auto& v : *list) {
            Entry e;
            e.path = v["path"].toString();
            e.name = v["name"].toString();
            if (const auto* st = v["styles"].getArray())
                for (const auto& s : *st) e.styles.add(s.toString());
            e.genre = v["genre"].toString();
            if (withAnalyses) {
                e.ms = analysisio::decode(v["ms"].toString());
                e.lr = analysisio::decode(v["lr"].toString());
                if (!e.ms.defined) continue;
            } else if (!v.hasProperty("ms")) {
                continue;
            }
            if (e.name.isNotEmpty()) items.push_back(std::move(e));
        }
    saveIndex();
    return true;
}

bool ReferenceLibrary::save() const {
    if (!analysesLoaded) return false;   // loaded from the index: the analyses would be lost
    auto* root = new DynamicObject();
    root->setProperty("format", "ondas-library");
    root->setProperty("version", 1);
    Array<var> list;
    for (const auto& e : items) {
        auto* o = new DynamicObject();
        o->setProperty("path", e.path);
        o->setProperty("name", e.name);
        Array<var> st;
        for (const auto& s : e.styles) st.add(s);
        o->setProperty("styles", st);
        if (e.genre.isNotEmpty()) o->setProperty("genre", e.genre);
        o->setProperty("ms", analysisio::encode(e.ms));
        if (e.lr.defined) o->setProperty("lr", analysisio::encode(e.lr));
        list.add(var(o));
    }
    root->setProperty("tracks", list);
    const auto f = file();
    f.getParentDirectory().createDirectory();
    const bool ok = f.replaceWithText(JSON::toString(var(root), true));
    if (ok) saveIndex();
    return ok;
}

StringArray ReferenceLibrary::parseStyles(const String& text) {
    StringArray out;
    for (auto s : StringArray::fromTokens(text, ";,", "\""))
        if (s = s.trim(); s.isNotEmpty() && !out.contains(s, true)) out.add(s);
    return out;
}

StringArray ReferenceLibrary::styles() const {
    StringArray out;
    for (const auto& e : items)
        for (const auto& s : e.styles)
            if (!out.contains(s, true)) out.add(s);
    out.sortNatural();
    return out;
}

std::vector<const ReferenceLibrary::Entry*> ReferenceLibrary::withStyle(const String& style) const {
    std::vector<const Entry*> out;
    for (const auto& e : items)
        if (e.styles.contains(style, true)) out.push_back(&e);
    return out;
}

const ReferenceLibrary::Entry* ReferenceLibrary::find(const String& path) const {
    for (const auto& e : items)
        if (e.path == path) return &e;
    return nullptr;
}

void ReferenceLibrary::put(Entry e) {
    for (auto& x : items)
        if (x.path == e.path) {
            for (const auto& s : x.styles)
                if (!e.styles.contains(s, true)) e.styles.add(s);
            if (e.genre.isEmpty()) e.genre = x.genre;
            x = std::move(e);
            return;
        }
    items.push_back(std::move(e));
}

bool ReferenceLibrary::setStyles(const String& path, const StringArray& styles) {
    for (auto& x : items)
        if (x.path == path) {
            x.styles = styles;
            return true;
        }
    return false;
}

bool ReferenceLibrary::setGenre(const String& path, const String& genre) {
    const auto g = parseGenre(genre);
    for (auto& x : items)
        if (x.path == path) {
            x.genre = g;
            if (g.isNotEmpty()) x.styles = StringArray(g.fromLastOccurrenceOf("/", false, false));
            return true;
        }
    return false;
}

String ReferenceLibrary::parseGenre(const String& text) {
    StringArray parts;
    parts.addTokens(text.replace(String(CharPointer_UTF8("\xe2\x80\xba")), "/").replace(">", "/"), "/", {});
    parts.trim();
    parts.removeEmptyStrings();
    return parts.joinIntoString("/");
}

bool ReferenceLibrary::remove(const String& path) {
    const auto before = items.size();
    items.erase(std::remove_if(items.begin(), items.end(), [&](const Entry& e) { return e.path == path; }), items.end());
    return items.size() != before;
}

} // namespace ondas
