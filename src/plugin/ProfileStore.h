// Ondas EQ — smart profiles: the built-in neutral profile plus the user's JSON profiles
// ($XDG_DATA_HOME/OndasEQ/profiles, default ~/.local/share/OndasEQ/profiles).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <juce_core/juce_core.h>

#include <mutex>

#include "dsp/Smart.h"
#include "dsp/SmartModel.h"

namespace ondas {

class ProfileStore {
public:
    ProfileStore();   // loads the profile folder once

    [[nodiscard]] int size() const { return static_cast<int>(profiles.size()); }
    // index >= kRuntime: the runtime profile (a copy: it can change at any time)
    [[nodiscard]] smart::Profile get(int index) const;
    [[nodiscard]] int indexOf(const juce::String& id) const;   // -1 when missing
    [[nodiscard]] juce::StringArray names() const;

    static juce::File folder();
    // JSON format "ondas-profile" v1 (grid_hz, target_db, max_boost_db, max_cut_db, spread_up, spread_down, scale; values are
    // re-sampled when the grid differs)
    static bool load(const juce::File& file, smart::Profile& out);
    static bool save(const smart::Profile& p, const juce::File& file);

    static constexpr int kMaxProfiles = 128;

    // The runtime profile: made while the plug-in runs (a folder of analyses), not in the profile list. Each new one
    // gets a new index (kRuntime + n), so that what was derived from the previous one is derived again.
    static constexpr int kRuntime = 1 << 20;
    int setRuntime(const smart::Profile& p) const;
    [[nodiscard]] bool runtime(smart::Profile& out) const;

    // the JSON object of a profile (as saved in files)
    static juce::var toVar(const smart::Profile& p);
    static bool fromVar(const juce::var& json, smart::Profile& out);

    // the trained smart model (tools/ondas_train): <data>/OndasEQ/models/smart.json
    static juce::File modelFile();
    static bool loadModel(const juce::File& file, smart::Model& out, juce::String& error);
    static bool loadModel(const juce::var& json, smart::Model& out, juce::String& error);

private:
    std::vector<smart::Profile> profiles;
    mutable std::mutex runtimeLock;
    mutable smart::Profile runtimeProfile{};
    mutable int runtimeIndex = 0;   // 0: none
};

} // namespace ondas
