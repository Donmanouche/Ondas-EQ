// Ondas EQ — one instance's part in its group, independent of the transport:
// - every member says hello twice a second (layer, track name, when it joined the group);
// - every member elects the same leader: the member that joined first (ties: lowest uuid); when the leader
//   leaves, the next one takes over;
// - members send their observation (last 256 analysed frames) to the group once a second;
// - the leader runs the Deriver on the observations of all members, once a second, and sends each member its
//   response; a member keeps only responses from its current leader, and drops them after 5 s;
// - members send their activity (how much they play now, per octave band) about 30 times a second: a member's
//   cut follows the activity of the tracks it is for (dynamic unmasking).
// Not thread-safe (GroupLink serialises calls). JUCE-free.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "group/Deriver.h"
#include "group/Observation.h"
#include "group/Protocol.h"

namespace ondas::group {

struct MemberInfo {
    Uuid uuid{};
    std::string name;
    unmask::Layer layer = unmask::Layer::Middle;
    uint64_t joinedAtMs = 0;
    int group = -1;
    bool hasObservation = false;   // the leader holds its complete observation (else: what it announces)
    bool learning = false;
    bool self = false, leader = false;   // leader: of its own group, as far as this instance can tell
    std::shared_ptr<const Display> display;   // what its overview shows (null until heard)
};

class GroupNode {
public:
    struct Timing {
        double hello = 0.5, display = 0.5, observation = 1.0, derive = 1.0, peerTimeout = 3.0, responseTimeout = 5.0, forget = 10.0;
        double activity = 0.033, activityTimeout = 0.5;
    };

    explicit GroupNode(std::unique_ptr<Deriver> deriver, Uuid id = randomUuid());

    // group -1 = not in a group; `wallMs` (ms since the epoch, shared by all processes) dates a group change
    void setLocal(int group, unmask::Layer layer, const std::string& name, uint64_t wallMs);
    void setObservation(Observation o);
    void setLearning(bool on) { localLearning = on; }
    void setActivity(const std::array<float, kActivityBands>& a) {
        localActivity = a;
        localActivityValid = true;
    }
    void setDisplay(Display d) { localDisplay = std::make_shared<const Display>(std::move(d)); }
    // to another instance (sent at the next tick); a command to this instance is queued at once
    void sendCommand(const Command& c);
    // commands received for this instance since the last call
    std::vector<Command> takeCommands();

    void receive(const uint8_t* data, size_t size, double now);
    // timers: appends the messages to send
    void tick(double now, std::vector<Bytes>& out);

    [[nodiscard]] const Uuid& uuid() const { return id; }
    [[nodiscard]] int group() const { return localGroup; }
    [[nodiscard]] bool isLeader() const { return localGroup >= 0 && leaderId == id; }
    [[nodiscard]] std::vector<MemberInfo> members(double now) const;   // this group's members, self included
    [[nodiscard]] std::vector<MemberInfo> instances(double now) const; // every instance seen, any group, self first
    // this track's response from its leader (dB, full impact), or nothing (not grouped, alone, stale)
    [[nodiscard]] std::optional<smart::Curve> response(double now) const;
    // with the response: the tracks it is for and their shares
    [[nodiscard]] std::vector<CutSource> sources(double now) const { return response(now) ? lastSources : std::vector<CutSource>{}; }
    // a member's activity (0..1 per band), or nothing (unknown, or not heard for activityTimeout)
    [[nodiscard]] std::optional<std::array<float, kActivityBands>> activityOf(const Uuid& member, double now) const;

private:
    struct Peer {
        Uuid uuid{};
        int group = -1;
        Hello hello;
        double lastSeen = 0;
        Observation observation;            // last complete one
        uint32_t assemblingId = 0;
        Observation assembling;
        std::vector<bool> received;         // frames received for `assembling`
        std::shared_ptr<const Display> display;
        std::array<float, kActivityBands> activity{};
        double activityAt = -1e9;
    };
    Peer* find(const Uuid& u);
    void elect(double now);
    void derive(double now, std::vector<Bytes>& out);
    [[nodiscard]] bool alive(const Peer& p, double now) const {
        return p.group == localGroup && localGroup >= 0 && now - p.lastSeen < timing.peerTimeout;
    }

    std::unique_ptr<Deriver> deriver;
    Uuid id;
    Timing timing;
    int localGroup = -1;
    unmask::Layer localLayer = unmask::Layer::Middle;
    std::string localName;
    bool localLearning = false;
    std::vector<Command> outgoing, incoming;
    uint64_t joinedAtMs = 0;
    Observation localObservation;
    uint32_t observationId = 0, helloSeq = 0, responseSeq = 0;
    double nextHello = 0, nextDisplay = 0, nextObservation = 0, nextDerive = 0;
    std::shared_ptr<const Display> localDisplay;
    uint32_t displaySeq = 0;
    std::vector<Peer> peers;
    Uuid leaderId{};
    std::optional<smart::Curve> lastResponse;
    std::vector<CutSource> lastSources;
    std::array<float, kActivityBands> localActivity{};
    bool localActivityValid = false;
    uint32_t activitySeq = 0;
    double nextActivity = 0;
    double responseAt = -1e9;
};

} // namespace ondas::group
