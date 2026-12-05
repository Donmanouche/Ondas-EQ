// Ondas EQ — zero-configuration transport for the group protocol (group/GroupNode): a loopback-only UDP
// multicast group shared by all the instances of the machine, across processes (hosts that sandbox plug-ins).
// A background thread receives messages and runs the node's timers. JUCE-free, POSIX sockets.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "group/GroupNode.h"

namespace ondas::group {

inline constexpr const char* kMulticastAddress = "239.255.42.99";
inline constexpr int kPort = 47999;

class GroupLink {
public:
    explicit GroupLink(std::unique_ptr<Deriver> deriver = std::make_unique<MaskingDeriver>());
    ~GroupLink();

    // safe from any thread except the audio thread
    void setLocal(int group, unmask::Layer layer, const std::string& trackName);
    void setObservation(Observation o);
    void setLearning(bool on);
    void setDisplay(Display d);
    void sendCommand(const Command& c);
    [[nodiscard]] std::vector<Command> takeCommands();
    [[nodiscard]] std::optional<smart::Curve> response() const;
    [[nodiscard]] std::vector<CutSource> sources() const;
    void setActivity(const std::array<float, kActivityBands>& a);
    [[nodiscard]] std::optional<std::array<float, kActivityBands>> activityOf(const Uuid& member) const;
    [[nodiscard]] std::vector<MemberInfo> members() const;
    [[nodiscard]] std::vector<MemberInfo> instances() const;
    [[nodiscard]] bool isLeader() const;
    [[nodiscard]] Uuid uuid() const;
    [[nodiscard]] bool isRunning() const { return running.load(); }

private:
    void loop();
    int sock = -1;
    std::atomic<bool> running{false}, stop{false};
    std::thread thread;
    mutable std::mutex lock;
    GroupNode node;
};

} // namespace ondas::group
