// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/ProfileStore.h"

namespace ondas {
using namespace juce;

namespace {
bool readCurve(const var& v, const Array<var>* grid, smart::Curve& out) {
    const auto* a = v.getArray();
    if (a == nullptr || a->isEmpty()) return false;
    if (grid == nullptr || grid->size() != a->size()) {   // already on our grid
        if (a->size() != smart::kGridSize) return false;
        for (int i = 0; i < smart::kGridSize; ++i) out[static_cast<size_t>(i)] = (*a)[i];
        return true;
    }
    // re-sample from the file's grid (log-frequency interpolation)
    for (int i = 0; i < smart::kGridSize; ++i) {
        const double f = smart::gridHz(i);
        int k = 1;
        while (k < grid->size() - 1 && static_cast<double>((*grid)[k]) < f) ++k;
        const double f0 = (*grid)[k - 1], f1 = (*grid)[k];
        const double t = std::clamp(std::log(f / f0) / std::log(f1 / f0), 0.0, 1.0);
        out[static_cast<size_t>(i)] = static_cast<double>((*a)[k - 1]) * (1 - t) + static_cast<double>((*a)[k]) * t;
    }
    return true;
}

var curveVar(const smart::Curve& c) {
    Array<var> a;
    for (double v : c) a.add(std::round(v * 1000.0) / 1000.0);
    return a;
}
} // namespace

File ProfileStore::folder() {
    const auto xdg = SystemStats::getEnvironmentVariable("XDG_DATA_HOME", {});
    const File base = xdg.isNotEmpty() ? File(xdg) : File::getSpecialLocation(File::userHomeDirectory).getChildFile(".local/share");
    return base.getChildFile("OndasEQ/profiles");
}

bool ProfileStore::load(const File& file, smart::Profile& p) { return fromVar(JSON::parse(file), p); }

bool ProfileStore::fromVar(const var& json, smart::Profile& p) {
    if (json["format"].toString() != "ondas-profile") return false;
    p = smart::pinkProfile();
    p.id = json["id"].toString().toStdString();
    p.name = json["name"].toString().toStdString();
    if (json.hasProperty("scale")) p.scale = json["scale"];
    const auto* grid = json["grid_hz"].getArray();
    if (!readCurve(json["target_db"], grid, p.target)) return false;
    readCurve(json["max_boost_db"], grid, p.maxBoost);
    readCurve(json["max_cut_db"], grid, p.maxCut);
    readCurve(json["spread_up"], grid, p.spreadUp);
    readCurve(json["spread_down"], grid, p.spreadDown);
    return !p.id.empty() && !p.name.empty();
}

File ProfileStore::modelFile() { return folder().getParentDirectory().getChildFile("models/smart.json"); }

bool ProfileStore::loadModel(const File& file, smart::Model& m, String& error) {
    if (!file.existsAsFile()) {
        error = "no model file";
        return false;
    }
    return loadModel(JSON::parse(file), m, error);
}

bool ProfileStore::loadModel(const var& json, smart::Model& m, String& error) {
    if (json["format"].toString() != "ondas-smart-model" || json["arch"].toString() != "conv1d-ctx-v1") {
        error = "not an Ondas smart model (conv1d-ctx-v1)";
        return false;
    }
    m = {};
    m.width = json.hasProperty("width") ? static_cast<int>(json["width"]) : 32;
    m.residual = json.hasProperty("residual_on_rule") ? static_cast<bool>(json["residual_on_rule"]) : false;
    m.ruleK = json.hasProperty("rule_k") ? static_cast<double>(json["rule_k"]) : 0.5;
    const auto& w = json["weights"];
    auto conv = [&](const char* name, smart::Model::Conv& c) {
        const auto& wv = w[Identifier(String(name) + ".weight")];
        const auto& bv = w[Identifier(String(name) + ".bias")];
        const auto* shape = wv["shape"].getArray();
        const auto* wa = wv["values"].getArray();
        const auto* ba = bv["values"].getArray();
        if (!shape || shape->size() != 3 || !wa || !ba) return false;
        c.out = (*shape)[0];
        c.in = (*shape)[1];
        c.k = (*shape)[2];
        c.w.resize(static_cast<size_t>(wa->size()));
        for (int i = 0; i < wa->size(); ++i) c.w[static_cast<size_t>(i)] = static_cast<float>(static_cast<double>((*wa)[i]));
        c.b.resize(static_cast<size_t>(ba->size()));
        for (int i = 0; i < ba->size(); ++i) c.b[static_cast<size_t>(i)] = static_cast<float>(static_cast<double>((*ba)[i]));
        return true;
    };
    if (!conv("c1", m.c1) || !conv("c2", m.c2) || !conv("c3", m.c3) || !conv("out", m.o) || !m.valid()) {
        error = "incomplete weights";
        return false;
    }
    const auto& t = json["trained_on"];
    String d = String(json["mode"].toString() == "selfsup" ? "self-supervised, " : "") + String(static_cast<int>(t["tracks"])) + " tracks";
    if (const auto* st = t["styles"].getArray()) {
        StringArray names;
        for (const auto& s : *st) names.add(s.toString());
        if (!names.isEmpty()) d << " (" << names.joinIntoString(", ") << ")";
    }
    m.description = d.toStdString();
    return true;
}

bool ProfileStore::save(const smart::Profile& p, const File& file) {
    file.getParentDirectory().createDirectory();
    return file.replaceWithText(JSON::toString(toVar(p)));
}

var ProfileStore::toVar(const smart::Profile& p) {
    auto* o = new DynamicObject();
    o->setProperty("format", "ondas-profile");
    o->setProperty("version", 1);
    o->setProperty("id", String(p.id));
    o->setProperty("name", String(p.name));
    o->setProperty("scale", p.scale);
    o->setProperty("grid_hz", curveVar(smart::grid()));
    o->setProperty("target_db", curveVar(p.target));
    o->setProperty("max_boost_db", curveVar(p.maxBoost));
    o->setProperty("max_cut_db", curveVar(p.maxCut));
    o->setProperty("spread_up", curveVar(p.spreadUp));
    o->setProperty("spread_down", curveVar(p.spreadDown));
    return var(o);
}

int ProfileStore::setRuntime(const smart::Profile& p) const {
    std::lock_guard<std::mutex> g(runtimeLock);
    runtimeProfile = p;
    return kRuntime + ++runtimeIndex;
}

bool ProfileStore::runtime(smart::Profile& out) const {
    std::lock_guard<std::mutex> g(runtimeLock);
    if (runtimeIndex == 0) return false;
    out = runtimeProfile;
    return true;
}

ProfileStore::ProfileStore() {
    profiles.push_back(smart::pinkProfile());
    auto files = folder().findChildFiles(File::findFiles, false, "*.json");
    files.sort();
    for (const auto& f : files) {
        smart::Profile p;
        if (static_cast<int>(profiles.size()) < kMaxProfiles && load(f, p) && indexOf(p.id) < 0) profiles.push_back(p);
    }
}

smart::Profile ProfileStore::get(int index) const {
    if (index >= kRuntime) {
        std::lock_guard<std::mutex> g(runtimeLock);
        if (runtimeIndex > 0) return runtimeProfile;
        index = 0;
    }
    return profiles[static_cast<size_t>(std::clamp(index, 0, size() - 1))];
}

int ProfileStore::indexOf(const String& id) const {
    for (size_t i = 0; i < profiles.size(); ++i)
        if (String(profiles[i].id) == id) return static_cast<int>(i);
    return -1;
}

StringArray ProfileStore::names() const {
    StringArray s;
    for (const auto& p : profiles) s.add(p.name);
    return s;
}

} // namespace ondas
