// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/MatchEngine.h"
#include "plugin/ProfileStore.h"

#include "plugin/ReferenceLibrary.h"
#include "plugin/TargetCatalog.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include "dsp/LinearPhase.h"
#include "dsp/Smart.h"

namespace ondas {
using namespace juce;

namespace {
using analysisio::decode;
using analysisio::encode;

// what the folder cache is valid for: the files' count, sizes and dates
String folderStamp(const Array<File>& files) {
    int64 bytes = 0, latest = 0;
    for (const auto& f : files) {
        bytes += f.getSize();
        latest = std::max(latest, f.getLastModificationTime().toMilliseconds());
    }
    return String(files.size()) + ":" + String(bytes) + ":" + String(latest);
}
Array<File> folderFiles(const File& folder) {
    auto files = folder.findChildFiles(File::findFiles, true, "*.manalysis;*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    files.sort();
    return files;
}

// several analyses as one: mean of the averages, maximum of the maxima (as "Average analyses" of the files'
// own tool)
match::Analysis mean(const std::vector<const match::Analysis*>& list) {
    match::Analysis m;
    int n = 0;
    for (const auto* a : list) {
        if (!a->defined) continue;
        for (size_t c = 0; c < 2; ++c) {
            if (a->avg[c].size() == static_cast<size_t>(match::kPoints)) {
                if (m.avg[c].empty()) m.avg[c].assign(match::kPoints, 0.0);
                for (size_t i = 0; i < m.avg[c].size(); ++i) m.avg[c][i] += a->avg[c][i];
            }
            if (a->max[c].size() == static_cast<size_t>(match::kPoints)) {
                if (m.max[c].empty()) m.max[c].assign(match::kPoints, 0.0);
                for (size_t i = 0; i < m.max[c].size(); ++i) m.max[c][i] = std::max(m.max[c][i], a->max[c][i]);
            }
        }
        m.seconds += a->seconds;
        ++n;
    }
    if (n == 0) return m;
    for (auto& ch : m.avg)
        for (auto& v : ch) v /= n;
    m.defined = true;
    return m;
}

bool sameCurves(const std::array<std::vector<double>, 2>& a, const std::array<std::vector<double>, 2>& b) {
    for (size_t c = 0; c < 2; ++c) {
        if (a[c].size() != b[c].size()) return false;
        for (size_t i = 0; i < a[c].size(); ++i)
            if (std::abs(a[c][i] - b[c][i]) > 0.02) return false;
    }
    return true;
}
} // namespace

MatchEngine::MatchEngine(SettingsReader reader)
    : Thread("Ondas match"), readSettings(std::move(reader)), ringL(static_cast<size_t>(fifo.getTotalSize())),
      ringR(static_cast<size_t>(fifo.getTotalSize())) {}

MatchEngine::~MatchEngine() { stopThread(5000); }

void MatchEngine::prepare(double rate, int maxBlock, int slots) {
    stopThread(5000);
    sampleRate = rate;
    {
        std::lock_guard<std::mutex> g(lock);
        liveMs.setSampleRate(rate);
        liveLr.setSampleRate(rate);
        appliedValid = false;
    }
    fifo.reset();
    convolution.prepare(rate, maxBlock, slots);
    dirty = true;
    startThread(Priority::low);
}

void MatchEngine::release() { stopThread(5000); }

void MatchEngine::push(const float* left, const float* right, int n, bool waitForRoom) {
    // offline rendering (faster than real time): wait for the worker rather than lose what is being learnt
    for (int t = 0; waitForRoom && fifo.getFreeSpace() < n && t < 4000; ++t) juce::Thread::sleep(1);
    const auto scope = fifo.write(n);   // dropped when the worker is late (analysis only)
    auto copy = [&](int start, int size, int offset) {
        std::copy_n(left + offset, size, ringL.begin() + start);
        std::copy_n((right ? right : left) + offset, size, ringR.begin() + start);
    };
    if (scope.blockSize1 > 0) copy(scope.startIndex1, scope.blockSize1, 0);
    if (scope.blockSize2 > 0) copy(scope.startIndex2, scope.blockSize2, scope.blockSize1);
}

void MatchEngine::process(int slot, float* left, float* right, int n) {
    if (!active.load()) return;
    const bool ms = processMidSide.load() && right != nullptr;
    if (ms)
        for (int i = 0; i < n; ++i) {
            const float m = 0.5f * (left[i] + right[i]), s = 0.5f * (left[i] - right[i]);
            left[i] = m;
            right[i] = s;
        }
    convolution.process(slot, left, right, n);
    if (ms)
        for (int i = 0; i < n; ++i) {
            const float m = left[i], s = right[i];
            left[i] = m + s;
            right[i] = m - s;
        }
}

void MatchEngine::addReference(const File& file, const StringArray& styles, bool keep) {
    // in the background: a track of the library is not analysed again (the library is read there, not here: it is
    // 100+ MB)
    std::lock_guard<std::mutex> g(lock);
    jobs.push_back({file, true, keep, styles});
    currentStyle.clear();
    targetKey.clear();
    notify();
}

void MatchEngine::cancelReferenceJobs() {   // lock held
    jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const Job& j) { return j.reference; }), jobs.end());
    ++generation;
}

void MatchEngine::useFolder(const File& folder, const String& label) {
    const auto files = folderFiles(folder);
    std::lock_guard<std::mutex> g(lock);
    cancelReferenceJobs();
    references.clear();
    referencePaths.clear();
    currentStyle = label;
    rebuildReference();
    if (files.isEmpty()) {
        status = "No analysis or audio file in " + folder.getFullPathName();
        return;
    }
    Job j;
    j.file = folder;
    j.files = files;
    j.label = label;
    j.generation = generation;
    jobs.insert(jobs.begin(), j);
    notify();
}

void MatchEngine::useFiles(const Array<File>& files, const String& label) {
    {
        std::lock_guard<std::mutex> g(lock);
        cancelReferenceJobs();
        references.clear();
        referencePaths.clear();
        rebuildReference();
    }
    for (const auto& f : files) addReference(f);
    std::lock_guard<std::mutex> g(lock);
    currentStyle = files.size() > 1 ? label : String();
}

void MatchEngine::setTargetKey(const String& key) {
    std::lock_guard<std::mutex> g(lock);
    targetKey = key;
}


void MatchEngine::buildProfile(const File& folder, const String& label, const String& key) {
    const auto files = folderFiles(folder);
    std::lock_guard<std::mutex> g(lock);
    jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const Job& j) { return j.profile; }), jobs.end());
    profileReady = false;
    if (files.isEmpty()) {
        status = "No analysis or audio file in " + folder.getFullPathName();
        return;
    }
    Job j;
    j.file = folder;
    j.files = files;
    j.label = label;
    j.key = key;
    j.profile = true;
    j.reference = false;
    j.generation = ++profileGeneration;
    jobs.insert(jobs.begin(), j);
    notify();
}

void MatchEngine::buildGenreProfile(const String& genre, const String& label, const String& key) {
    std::lock_guard<std::mutex> g(lock);
    jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const Job& j) { return j.profile; }), jobs.end());
    profileReady = false;
    Job j;
    j.genre = genre;
    j.label = label;
    j.key = key;
    j.profile = true;
    j.reference = false;
    j.generation = ++profileGeneration;
    jobs.insert(jobs.begin(), j);
    notify();
}

bool MatchEngine::takeProfile(smart::Profile& out, String& key) {
    std::lock_guard<std::mutex> g(lock);
    if (!profileReady) return false;
    profileReady = false;
    out = readyProfile;
    key = readyKey;
    return true;
}

bool MatchEngine::profileFolder(const Job& job, smart::Profile& out) {
    // A genre's profile: the analysis files under its folder and the library's tracks of the genre and its sub-genres,
    // one vote each (every spectrum level-removed, then averaged). The analyses' part is cached per folder.
    const String genre = job.genre.isNotEmpty() ? job.genre : TargetCatalog::genrePathOf(job.file);
    smart::Curve sum{};
    int count = 0;
    auto add = [&](smart::Curve c) {
        double m = 0.0;
        for (double v : c) m += v;
        m /= static_cast<double>(c.size());
        for (size_t i = 0; i < c.size(); ++i) sum[i] += c[i] - m;
        ++count;
    };
    if (!job.files.isEmpty()) {
        const auto stamp = folderStamp(job.files);
        const auto cache = ProfileStore::folder().getParentDirectory().getChildFile("cache/profiles")
                               .getChildFile(String::toHexString(job.file.getFullPathName().hashCode64()) + ".json");
        smart::Profile cached;
        int files = 0;
        if (const auto json = JSON::parse(cache); json["stamp"].toString() == stamp && ProfileStore::fromVar(json["profile"], cached)) {
            files = json["files"];
        } else {
            std::vector<smart::Curve> spectra;
            for (int i = 0; i < job.files.size(); ++i) {
                if (threadShouldExit() || profileGeneration != job.generation) return false;
                {
                    std::lock_guard<std::mutex> g(lock);
                    status = "Building the profile " + job.label + ": " + String(i + 1) + " / " + String(job.files.size()) + " files...";
                }
                Pair p;
                String error;
                if (analyseFile(job.files[i], p, error) && p.ms.defined) spectra.push_back(match::profileSpectrum(p.ms));
            }
            files = static_cast<int>(spectra.size());
            if (files > 0) {
                cached = smart::profileFromSpectra("cache", "cache", spectra);
                auto* o = new DynamicObject();
                o->setProperty("format", "ondas-folder-profile");
                o->setProperty("folder", job.file.getFullPathName());
                o->setProperty("stamp", stamp);
                o->setProperty("files", files);
                o->setProperty("profile", ProfileStore::toVar(cached));
                cache.getParentDirectory().createDirectory();
                cache.replaceWithText(JSON::toString(var(o), true));
            }
        }
        for (int k = 0; k < files; ++k) add(cached.target);   // the analyses' mean, with their weight
    }
    if (genre.isNotEmpty()) {   // the library's tracks (their stored analyses, no audio needed)
        {
            std::lock_guard<std::mutex> g(lock);
            status = "Building the profile " + job.label + ": adding the library's tracks...";
        }
        ReferenceLibrary lib;
        lib.load();
        const auto map = TargetCatalog::genreMap();
        for (const auto& e : lib.entries()) {
            const auto g = TargetCatalog::genreOf(e, lib, map);
            if ((g == genre || g.startsWith(genre + "/")) && e.ms.defined) add(match::profileSpectrum(e.ms));
        }
    }
    if (count == 0 || profileGeneration != job.generation) return false;
    for (auto& v : sum) v /= count;
    // limits and adaptive spreads of the trained styles (the model learnt with them)
    const auto id = (job.genre.isNotEmpty() ? "genre." : "master.") + String::toHexString((job.file.getFullPathName() + genre).hashCode64());
    out = smart::profileFromSpectra(id.toStdString(), ("Master | " + job.label).toStdString(), {sum});
    return true;
}

bool MatchEngine::averageFolder(const Job& job, Pair& out) {
    // cache: keyed by the folder, valid while its files keep their count, sizes and dates
    const String stamp = folderStamp(job.files);
    const auto cache = ProfileStore::folder().getParentDirectory().getChildFile("cache/averages")
                           .getChildFile(String::toHexString(job.file.getFullPathName().hashCode64()) + ".json");
    if (const auto json = JSON::parse(cache); json["stamp"].toString() == stamp) {
        out.ms = decode(json["ms"].toString());
        out.lr = decode(json["lr"].toString());
        if (out.ms.defined) return true;
    }
    std::vector<Pair> all;
    all.reserve(static_cast<size_t>(job.files.size()));
    for (int i = 0; i < job.files.size(); ++i) {
        if (threadShouldExit() || generation != job.generation) return false;
        {
            std::lock_guard<std::mutex> g(lock);
            status = "Averaging " + job.label + ": " + String(i + 1) + " / " + String(job.files.size()) + " files...";
        }
        Pair p;
        String error;
        if (analyseFile(job.files[i], p, error)) all.push_back(std::move(p));
    }
    std::vector<const match::Analysis*> ms, lr;
    for (const auto& p : all) {
        ms.push_back(&p.ms);
        lr.push_back(&p.lr);
    }
    out.ms = mean(ms);
    out.lr = mean(lr);
    if (!out.ms.defined) return false;
    auto* o = new DynamicObject();
    o->setProperty("format", "ondas-average");
    o->setProperty("folder", job.file.getFullPathName());
    o->setProperty("stamp", stamp);
    o->setProperty("files", static_cast<int>(all.size()));
    o->setProperty("ms", encode(out.ms));
    if (out.lr.defined) o->setProperty("lr", encode(out.lr));
    cache.getParentDirectory().createDirectory();
    cache.replaceWithText(JSON::toString(var(o), true));
    return true;
}

void MatchEngine::setInputFile(const File& file) {
    std::lock_guard<std::mutex> g(lock);
    jobs.push_back({file, false});
    notify();
}

void MatchEngine::clearReferences() {
    std::lock_guard<std::mutex> g(lock);
    cancelReferenceJobs();
    references.clear();
    referencePaths.clear();
    currentStyle.clear();
    targetKey.clear();
    rebuildReference();
}

StringArray MatchEngine::libraryStyles(StringArray* counts) {
    ReferenceLibrary lib;
    lib.load();
    const auto st = lib.styles();
    if (counts) {
        counts->clear();
        for (const auto& s : st) counts->add(String(static_cast<int>(lib.withStyle(s).size())));
    }
    return st;
}

int MatchEngine::useStyle(const String& style, bool replace) {
    ReferenceLibrary lib;
    lib.load();
    const auto list = lib.withStyle(style);
    std::lock_guard<std::mutex> g(lock);
    targetKey.clear();
    if (replace || references.empty()) {
        cancelReferenceJobs();
        references.clear();
        referencePaths.clear();
        currentStyle = style;
    } else {
        currentStyle = currentStyle.isEmpty() ? String() : currentStyle + " + " + style;
    }
    for (const auto* e : list) {
        if (referencePaths.contains(e->path)) continue;
        references.emplace_back(e->name, Pair{e->ms, e->lr});
        referencePaths.add(e->path);
    }
    rebuildReference();
    return static_cast<int>(list.size());
}

int MatchEngine::tagReferences(const StringArray& styles) {
    std::lock_guard<std::mutex> g(lock);
    ReferenceLibrary lib;
    lib.load();
    int n = 0;
    for (size_t k = 0; k < references.size(); ++k) {
        const auto path = referencePaths[static_cast<int>(k)];
        if (path.isEmpty()) continue;
        lib.put({path, references[k].first, styles, {}, references[k].second.ms, references[k].second.lr});
        ++n;
    }
    if (n > 0) lib.save();
    return n;
}

void MatchEngine::removeReference(int index) {
    std::lock_guard<std::mutex> g(lock);
    if (index < 0 || index >= static_cast<int>(references.size())) return;
    references.erase(references.begin() + index);
    referencePaths.remove(index);
    currentStyle.clear();
    targetKey.clear();
    rebuildReference();
}

void MatchEngine::clearInput() {
    std::lock_guard<std::mutex> g(lock);
    input = {};
    inputName.clear();
    inputLearnt = false;
    liveMs.reset();
    liveLr.reset();
    dirty = true;
}

void MatchEngine::rebuildReference() {   // lock held
    std::vector<const match::Analysis*> ms, lr;
    for (const auto& r : references) {
        ms.push_back(&r.second.ms);
        lr.push_back(&r.second.lr);
    }
    reference.ms = mean(ms);
    reference.lr = mean(lr);
    dirty = true;
}

String MatchEngine::libraryStamp() {
    const auto f = ReferenceLibrary::file();
    return String(f.getSize()) + ":" + String(f.getLastModificationTime().toMilliseconds());
}

const ReferenceLibrary& MatchEngine::library() {   // worker thread: read again only when the file changed
    if (const auto stamp = libraryStamp(); stamp != workerLibraryStamp) {
        workerLibrary.load();
        workerLibraryStamp = stamp;
    }
    return workerLibrary;
}

bool MatchEngine::analyseFile(const File& f, Pair& out, String& error) {
    return analysisio::analyseFile(f, out.ms, out.lr, error, [this] { return threadShouldExit(); });
}

void MatchEngine::run() {
    std::vector<float> l(8192), r(8192), m(8192), s(8192);
    auto lastLearn = Time::getMillisecondCounter(), lastDynamic = lastLearn;
    while (!threadShouldExit()) {
        // files first (one per pass)
        Job job;
        bool haveJob = false;
        {
            std::lock_guard<std::mutex> g(lock);
            if (!jobs.empty()) {
                job = jobs.front();
                jobs.erase(jobs.begin());
                haveJob = true;
                busy = true;
                status = "Analysing " + job.file.getFileName() + "...";
            }
        }
        if (haveJob && job.profile) {
            smart::Profile prof;
            const bool ok = profileFolder(job, prof);
            std::lock_guard<std::mutex> g(lock);
            busy = !jobs.empty();
            if (profileGeneration == job.generation) {
                status = ok ? String() : job.genre.isNotEmpty() ? "No track of " + job.genre + " in the library"
                                                                : "No usable file in " + job.file.getFullPathName();
                if (ok) {
                    readyProfile = prof;
                    readyKey = job.key;
                    profileReady = true;
                }
            }
        } else if (haveJob && !job.files.isEmpty()) {
            Pair p;
            const bool ok = averageFolder(job, p);
            std::lock_guard<std::mutex> g(lock);
            busy = !jobs.empty();
            if (generation == job.generation) {
                status = ok ? String() : "No usable file in " + job.file.getFullPathName();
                if (ok) {
                    references.clear();
                    referencePaths.clear();
                    references.emplace_back(job.label, std::move(p));
                    referencePaths.add(job.file.getFullPathName());
                    currentStyle = job.label;
                    rebuildReference();
                }
            }
        } else if (haveJob) {
            Pair p;
            String error;
            bool ok = false, known = false;
            if (job.reference) {   // already in the library: its stored analyses
                if (const auto* e = library().find(job.file.getFullPathName())) {
                    p = {e->ms, e->lr};
                    ok = known = true;
                }
            }
            if (!ok) ok = analyseFile(job.file, p, error);
            if (ok && job.reference && (!job.styles.isEmpty() || (job.keep && !known))) {   // kept in the library
                workerLibrary.put({job.file.getFullPathName(), job.file.getFileNameWithoutExtension(), job.styles, {}, p.ms, p.lr});
                workerLibrary.save();
                workerLibraryStamp = libraryStamp();
            }
            std::lock_guard<std::mutex> g(lock);
            busy = !jobs.empty();
            status = ok ? String() : error;
            if (ok && job.reference) {
                references.emplace_back(job.file.getFileNameWithoutExtension(), std::move(p));
                referencePaths.add(job.file.getFullPathName());
                rebuildReference();
            } else if (ok) {
                input = std::move(p);
                inputName = job.file.getFileNameWithoutExtension();
                inputLearnt = false;
                dirty = true;
            }
        }

        const auto st = readSettings();
        if (st.learn && !applied.learn) {   // a new learning pass starts from scratch
            std::lock_guard<std::mutex> g(lock);
            liveMs.reset();
            liveLr.reset();
            inputLearnt = true;
            inputName.clear();
        }
        int got = 0;
        while (fifo.getNumReady() > 0) {
            const int n = std::min(fifo.getNumReady(), static_cast<int>(l.size()));
            const auto scope = fifo.read(n);
            auto take = [&](int start, int size, int offset) {
                std::copy_n(ringL.begin() + start, size, l.begin() + offset);
                std::copy_n(ringR.begin() + start, size, r.begin() + offset);
            };
            if (scope.blockSize1 > 0) take(scope.startIndex1, scope.blockSize1, 0);
            if (scope.blockSize2 > 0) take(scope.startIndex2, scope.blockSize2, scope.blockSize1);
            for (int i = 0; i < n; ++i) {
                m[static_cast<size_t>(i)] = 0.5f * (l[static_cast<size_t>(i)] + r[static_cast<size_t>(i)]);
                s[static_cast<size_t>(i)] = 0.5f * (l[static_cast<size_t>(i)] - r[static_cast<size_t>(i)]);
            }
            if (st.learn || st.dynamic) {
                std::lock_guard<std::mutex> g(lock);
                liveMs.setShortTermTau(st.dynamicSeconds);
                liveLr.setShortTermTau(st.dynamicSeconds);
                liveMs.push(m.data(), s.data(), n);
                liveLr.push(l.data(), r.data(), n);
            }
            got += n;
        }
        const auto now = Time::getMillisecondCounter();
        bool changed = dirty.exchange(false) || !appliedValid || !(st == applied);
        if (st.learn && now - lastLearn > 250) {
            std::lock_guard<std::mutex> g(lock);
            if (liveMs.hasData()) {
                input.ms = liveMs.result();
                input.lr = liveLr.result();
                changed = true;
            }
            lastLearn = now;
        }
        if (st.dynamic && now - lastDynamic > 200) {
            std::lock_guard<std::mutex> g(lock);
            if (liveMs.hasData()) {
                dynamicInput.ms = liveMs.shortTerm();
                dynamicInput.lr = liveLr.shortTerm();
                changed = true;
            }
            lastDynamic = now;
        }
        if (changed) updateKernel(st);
        wait(got > 0 || haveJob ? 10 : 40);
    }
}

void MatchEngine::updateKernel(const Settings& st) {
    std::array<std::vector<double>, 2> c;
    bool haveCurve = false;
    {
        std::lock_guard<std::mutex> g(lock);
        const auto& in = (st.dynamic ? dynamicInput : input).get(st.midSide);
        const auto ref = targetFor(st, in);
        const auto res = match::match(ref, in, st.curve);
        c = res.curve;
        shiftPoints = res.shiftPoints;
        autoShiftPoints = res.autoShiftPoints;
        haveCurve = ref.defined && in.defined;
        // weighting zones; an adaptive zone first moves the correction toward the live response (Mid, or both in L/R)
        const double fallback = 1.0;   // without a zone, the whole correction (Amount sets how much)
        const double amount = std::clamp(st.curve.amount, 0.0, 200.0) / 100.0, limit = std::clamp(st.curve.gainLimitDb, 0.0, 36.0);
        for (size_t chn = 0; chn < c.size(); ++chn) {
            auto& ch = c[chn];
            const bool adaptiveHere = st.profileTarget && st.adaptiveValid && (!st.midSide || chn == 0);
            for (size_t i = 0; i < ch.size(); ++i) {
                const double f = match::gridHz(static_cast<int>(i));
                int zone = -1;
                const double w = smart::weightFactor(st.weights.data(), static_cast<int>(st.weights.size()), f, fallback, zone);
                double v = ch[i];
                if (adaptiveHere && zone >= 0 && st.weights[static_cast<size_t>(zone)].adaptive > 0.0) {
                    const double liveDb = amount * match::softLimit(smart::curveAt(st.adaptiveDb, f), limit);
                    v += smart::adaptiveBlend(st.weights[static_cast<size_t>(zone)].adaptive) * (liveDb - v);
                }
                ch[i] = w * v;
            }
        }
        // after the correction: the reference's loudness (reference targets only; a profile has no level of its own)
        levelDb = 0.0;
        if (st.curve.matchLevel && !st.profileTarget && haveCurve) {
            levelDb = std::clamp(match::loudnessDb(ref) - match::loudnessDb(in, &c), -24.0, 24.0);
            for (auto& ch : c)
                for (auto& v : ch) v += levelDb;
        }
    }
    {   // dynamic mode: the curve moves at most 6 dB per Time window (2 dB/s at 3 s), so it follows the music without
        // pumping; outside it, the curve starts from where it is
        const double nowMs = Time::getMillisecondCounterHiRes();
        const bool ready = haveCurve && slewed[0].size() == c[0].size() && slewed[1].size() == c[1].size();
        if (st.dynamic && ready) {
            const double dt = std::clamp((nowMs - slewAtMs) / 1000.0, 0.0, 1.0);
            const double step = 6.0 / std::max(0.5, st.dynamicSeconds) * dt;
            for (size_t ch = 0; ch < 2; ++ch)
                for (size_t i = 0; i < c[ch].size(); ++i)
                    c[ch][i] = slewed[ch][i] + std::clamp(c[ch][i] - slewed[ch][i], -step, step);
        }
        if (haveCurve) slewed = c;
        slewAtMs = nowMs;
    }
    const int n = match::kernelLength(st.curve.quality, sampleRate);
    const bool kernelChanged = !appliedValid || !sameCurves(c, curves) || n != appliedLength
                               || st.minimumPhase != applied.minimumPhase || st.on != applied.on
                               || st.midSide != applied.midSide;
    {
        std::lock_guard<std::mutex> g(lock);
        curves = c;
    }
    applied = st;
    appliedValid = true;
    if (!st.on || (!haveCurve && st.minimumPhase)) {
        {
            std::lock_guard<std::mutex> g(lock);
            heard = {};
        }
        active = false;
        latencySamples = 0;
        appliedLength = n;
        return;
    }
    if (!kernelChanged && active.load()) return;
    const int irLength = st.minimumPhase ? n : 2 * n;
    AudioBuffer<float> ir(2, irLength);
    std::array<std::vector<double>, 2> response;
    static const std::vector<double> gridFreqs = [] {
        std::vector<double> f(match::kPoints);
        for (int i = 0; i < match::kPoints; ++i) f[static_cast<size_t>(i)] = match::gridHz(i);
        return f;
    }();
    for (int ch = 0; ch < 2; ++ch) {
        const auto h = match::designFilter(haveCurve ? c[static_cast<size_t>(ch)] : std::vector<double>(match::kPoints, 0.0),
                                           sampleRate, n, st.minimumPhase);
        ir.copyFrom(ch, 0, h.data(), irLength);
        // what the filter really does: at low Quality it cannot follow a steep curve in the lowest octave
        if (haveCurve) response[static_cast<size_t>(ch)] = kernelResponseDb(h, sampleRate, gridFreqs);
    }
    {
        std::lock_guard<std::mutex> g(lock);
        heard = std::move(response);
    }
    convolution.load(ir, true);
    appliedLength = n;
    latencySamples = st.minimumPhase ? 0 : n;
    processMidSide = st.midSide;
    active = true;
}

match::Analysis MatchEngine::referenceAnalysis() const {
    std::lock_guard<std::mutex> g(lock);
    return reference.ms;
}

match::Analysis MatchEngine::targetFor(const Settings& st, const match::Analysis& in) const {
    if (st.profileTarget && st.modelValid && in.defined) {   // the reference is the input with the model's correction
        auto r = in;
        for (size_t c = 0; c < 2; ++c) {
            if (st.midSide && c == 1) continue;
            for (size_t i = 0; i < r.avg[c].size(); ++i) {
                const double g = std::pow(10.0, smart::curveAt(st.modelDb, match::gridHz(static_cast<int>(i))) / 20.0);
                r.avg[c][i] *= g;
                if (i < r.max[c].size()) r.max[c][i] *= g;
            }
        }
        return r;
    }
    if (st.profileTarget) return match::profileReference(st.profile, in, st.midSide);
    return reference.get(st.midSide);
}

MatchEngine::View MatchEngine::view() const {
    const auto st = readSettings();
    View v;
    std::lock_guard<std::mutex> g(lock);
    v.midSide = st.midSide;
    const auto& in = (st.dynamic ? dynamicInput : input).get(st.midSide);
    const auto ref = targetFor(st, in);
    v.profileTarget = st.profileTarget;
    v.style = currentStyle;
    v.targetKey = targetKey;
    v.inputLearnt = inputLearnt && input.ms.defined;
    v.inputSeconds = input.ms.defined ? input.ms.seconds : 0.0;
    v.hasReference = ref.defined;
    v.hasInput = in.defined;
    for (int c = 0; c < 2; ++c) {
        if (ref.defined) v.reference[static_cast<size_t>(c)] = match::blendDb(ref, c, st.curve.avgVsMax);
        if (in.defined) v.input[static_cast<size_t>(c)] = match::blendDb(in, c, st.curve.avgVsMax);
        v.curve[static_cast<size_t>(c)] = curves[static_cast<size_t>(c)];
        v.heard[static_cast<size_t>(c)] = heard[static_cast<size_t>(c)];
    }
    for (const auto& r : references) v.references.add(r.first);
    v.shiftSemitones = shiftPoints / match::kPointsPerSemitone;
    v.autoShiftSemitones = autoShiftPoints / match::kPointsPerSemitone;
    if (st.dynamic) v.inputLabel = "live (" + String(st.dynamicSeconds, 1) + " s window)";
    else if (inputLearnt && input.ms.defined) v.inputLabel = "learnt (" + String(static_cast<int>(input.ms.seconds)) + " s)";
    else v.inputLabel = inputName;
    v.levelDb = levelDb;
    v.status = status;
    v.busy = busy;
    return v;
}

ValueTree MatchEngine::toState() const {
    std::lock_guard<std::mutex> g(lock);
    ValueTree t("MATCH");
    t.setProperty("style", currentStyle, nullptr);
    if (targetKey.isNotEmpty()) t.setProperty("target", targetKey, nullptr);
    for (const auto& r : references) {
        ValueTree c("REFERENCE");
        c.setProperty("name", r.first, nullptr);
        c.setProperty("path", referencePaths[static_cast<int>(&r - references.data())], nullptr);
        c.setProperty("ms", encode(r.second.ms), nullptr);
        if (r.second.lr.defined) c.setProperty("lr", encode(r.second.lr), nullptr);
        t.appendChild(c, nullptr);
    }
    if (input.ms.defined) {
        ValueTree c("INPUT");
        c.setProperty("name", inputName, nullptr);
        c.setProperty("learnt", inputLearnt, nullptr);
        c.setProperty("ms", encode(input.ms), nullptr);
        if (input.lr.defined) c.setProperty("lr", encode(input.lr), nullptr);
        t.appendChild(c, nullptr);
    }
    return t;
}

void MatchEngine::fromState(const ValueTree& t) {
    std::lock_guard<std::mutex> g(lock);
    references.clear();
    referencePaths.clear();
    cancelReferenceJobs();
    currentStyle = t["style"].toString();
    targetKey = t["target"].toString();
    input = {};
    inputName.clear();
    inputLearnt = false;
    for (const auto& c : t) {
        Pair p{decode(c["ms"].toString()), decode(c["lr"].toString())};
        if (!p.ms.defined) continue;
        if (c.hasType("REFERENCE")) {
            references.emplace_back(c["name"].toString(), std::move(p));
            referencePaths.add(c["path"].toString());
        }
        else if (c.hasType("INPUT")) {
            input = std::move(p);
            inputName = c["name"].toString();
            inputLearnt = c["learnt"];
        }
    }
    rebuildReference();
}

} // namespace ondas
