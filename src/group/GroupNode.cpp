// SPDX-License-Identifier: AGPL-3.0-or-later
#include "group/GroupNode.h"

#include <algorithm>

namespace ondas::group {
using smart::kGridSize;

GroupNode::GroupNode(std::unique_ptr<Deriver> d, Uuid u) : deriver(std::move(d)), id(u) {}

void GroupNode::setLocal(int group, unmask::Layer layer, const std::string& name, uint64_t wallMs) {
    group = group >= 0 && group < kGroups ? group : -1;
    if (group != localGroup) {
        localGroup = group;
        joinedAtMs = wallMs;
        lastResponse.reset();
        nextHello = nextObservation = 0;   // tell the new group at once
    }
    if (layer != localLayer) nextHello = 0;
    localLayer = layer;
    localName = name.substr(0, 63);
}

void GroupNode::setObservation(Observation o) {
    if (o == localObservation) return;
    localObservation = std::move(o);
    ++observationId;
    nextObservation = 0;
}

void GroupNode::sendCommand(const Command& c) {
    if (c.target == id) incoming.push_back(c);
    else outgoing.push_back(c);
}

std::vector<Command> GroupNode::takeCommands() {
    std::vector<Command> c;
    c.swap(incoming);
    return c;
}

GroupNode::Peer* GroupNode::find(const Uuid& u) {
    auto it = std::find_if(peers.begin(), peers.end(), [&](const Peer& p) { return p.uuid == u; });
    return it == peers.end() ? nullptr : &*it;
}

void GroupNode::receive(const uint8_t* d, size_t n, double now) {
    Header h;
    if (!decodeHeader(d, n, h) || h.sender == id) return;
    if (h.kind == Kind::Hello) {
        Hello m;
        if (!decodeHello(d, n, m)) return;
        Peer* p = find(h.sender);
        if (!p) {
            peers.push_back({});
            p = &peers.back();
            p->uuid = h.sender;
        }
        if (p->group != h.group) p->observation = {};   // a new group: its old observation is not for this one
        p->group = h.group;
        p->hello = m;
        p->lastSeen = now;
        return;
    }
    if (h.kind == Kind::Display) {   // every instance shows in every overview
        Display m;
        Peer* p = find(h.sender);
        if (p && decodeDisplay(d, n, m)) p->display = std::make_shared<const Display>(std::move(m));
        return;
    }
    if (h.kind == Kind::Command) {   // from any instance's group view, grouped or not
        Command c;
        if (decodeCommand(d, n, c) && c.target == id && incoming.size() < 64) incoming.push_back(c);
        return;
    }
    if (h.group < 0 || h.group != localGroup) return;
    if (h.kind == Kind::Observation) {
        ObservationChunk c;
        Peer* p = find(h.sender);
        if (!p || !decodeObservationChunk(d, n, c)) return;   // unknown members wait for their hello
        if (c.id != p->assemblingId || p->assembling.frames != c.frames) {
            p->assemblingId = c.id;
            p->assembling.frames = c.frames;
            p->assembling.values.assign(static_cast<size_t>(c.frames * kGridSize), 0.0f);
            p->assembling.times.assign(static_cast<size_t>(c.frames), 0.0);
            p->received.assign(static_cast<size_t>(c.frames), false);
        }
        std::copy(c.values.begin(), c.values.end(), p->assembling.values.begin() + static_cast<long>(c.firstFrame) * kGridSize);
        std::copy(c.times.begin(), c.times.end(), p->assembling.times.begin() + c.firstFrame);
        std::fill_n(p->received.begin() + c.firstFrame, c.count, true);
        if (c.frames > 0 && std::all_of(p->received.begin(), p->received.end(), [](bool b) { return b; }))
            p->observation = p->assembling;
        return;
    }
    if (h.kind == Kind::Activity) {
        Activity a;
        Peer* p = find(h.sender);
        if (p && decodeActivity(d, n, a)) {
            p->activity = a.bands;
            p->activityAt = now;
        }
        return;
    }
    Response r;
    if (!decodeResponse(d, n, r) || r.target != id || h.sender != leaderId) return;
    lastResponse = r.curveDb;
    lastSources = r.sources;
    responseAt = now;
}

void GroupNode::elect(double now) {
    if (localGroup < 0) {
        leaderId = {};
        return;
    }
    Uuid best = id;
    uint64_t bestJoined = joinedAtMs;
    for (const auto& p : peers)
        if (alive(p, now)
            && (p.hello.joinedAtMs < bestJoined || (p.hello.joinedAtMs == bestJoined && p.uuid < best))) {
            best = p.uuid;
            bestJoined = p.hello.joinedAtMs;
        }
    if (best != leaderId) lastResponse.reset();   // responses from the old leader no longer count
    leaderId = best;
}

void GroupNode::derive(double now, std::vector<Bytes>& out) {
    std::vector<DeriveInput> in;
    std::vector<const Peer*> who;   // nullptr = self
    if (!localObservation.empty()) {
        in.push_back({localLayer, &localObservation});
        who.push_back(nullptr);
    }
    for (const auto& p : peers)
        if (alive(p, now) && !p.observation.empty()) {
            in.push_back({p.hello.layer, &p.observation});
            who.push_back(&p);
        }
    if (in.size() < 2) {
        lastResponse.reset();
        return;
    }
    const auto res = deriver->deriveDetailed(in);
    const Header h{Kind::Response, id, localGroup};
    ++responseSeq;
    for (size_t k = 0; k < who.size() && k < res.size(); ++k) {
        std::vector<CutSource> sources;   // the tracks this member's cut is for, by their uuid
        for (const auto& s : res[k].sources)
            if (s.member < who.size()) sources.push_back({who[s.member] ? who[s.member]->uuid : id, s.share});
        if (!who[k]) {
            lastResponse = res[k].response;
            lastSources = sources;
            responseAt = now;
        } else {
            out.push_back(encodeResponse(h, {who[k]->uuid, responseSeq, res[k].response, sources}));
        }
    }
}

void GroupNode::tick(double now, std::vector<Bytes>& out) {
    peers.erase(std::remove_if(peers.begin(), peers.end(), [&](const Peer& p) { return now - p.lastSeen > timing.forget; }),
                peers.end());
    elect(now);
    for (const auto& c : outgoing) out.push_back(encodeCommand({Kind::Command, id, localGroup}, c));
    outgoing.clear();
    const Header h{Kind::Hello, id, localGroup};
    if (now >= nextHello) {   // instances outside any group still say hello (they are the free instances)
        out.push_back(encodeHello(h, {localLayer, !localObservation.empty(), localLearning, joinedAtMs, ++helloSeq, localName}));
        nextHello = now + timing.hello;
    }
    if (now >= nextDisplay && localDisplay) {
        auto d = *localDisplay;
        d.seq = ++displaySeq;
        out.push_back(encodeDisplay({Kind::Display, id, localGroup}, d));
        nextDisplay = now + timing.display;
    }
    if (localGroup < 0) return;
    if (localActivityValid && now >= nextActivity) {   // how much this track plays now, for the dynamic cuts
        out.push_back(encodeActivity({Kind::Activity, id, localGroup}, {++activitySeq, localActivity}));
        nextActivity = now + timing.activity;
    }
    if (now >= nextObservation && !localObservation.empty() && !isLeader()) {
        const Header ho{Kind::Observation, id, localGroup};
        for (int first = 0; first < localObservation.frames; first += kChunkFrames) {
            ObservationChunk c;
            c.id = observationId;
            c.frames = localObservation.frames;
            c.firstFrame = first;
            c.count = std::min(kChunkFrames, localObservation.frames - first);
            c.values.assign(localObservation.values.begin() + static_cast<long>(first) * kGridSize,
                            localObservation.values.begin() + static_cast<long>(first + c.count) * kGridSize);
            if (static_cast<int>(localObservation.times.size()) == localObservation.frames)
                c.times.assign(localObservation.times.begin() + first, localObservation.times.begin() + first + c.count);
            out.push_back(encodeObservationChunk(ho, c));
        }
        nextObservation = now + timing.observation;
    }
    if (isLeader() && now >= nextDerive) {
        derive(now, out);
        nextDerive = now + timing.derive;
    }
}

std::vector<MemberInfo> GroupNode::instances(double now) const {
    std::vector<MemberInfo> m;
    m.push_back({id, localName, localLayer, joinedAtMs, localGroup, !localObservation.empty(), localLearning, true, isLeader(),
                 localDisplay});
    for (const auto& p : peers) {
        if (now - p.lastSeen >= timing.peerTimeout) continue;
        const bool sameGroup = alive(p, now);
        // leader of another group: the first of its members to join, among those this instance hears
        bool leads = sameGroup ? p.uuid == leaderId : p.group >= 0;
        if (!sameGroup && leads)
            for (const auto& q : peers)
                if (&q != &p && q.group == p.group && now - q.lastSeen < timing.peerTimeout
                    && (q.hello.joinedAtMs < p.hello.joinedAtMs || (q.hello.joinedAtMs == p.hello.joinedAtMs && q.uuid < p.uuid)))
                    leads = false;
        m.push_back({p.uuid, p.hello.name, p.hello.layer, p.hello.joinedAtMs, p.group,
                     sameGroup && isLeader() ? !p.observation.empty() : p.hello.hasObservation, p.hello.learning, false, leads,
                     p.display});
    }
    return m;
}

std::vector<MemberInfo> GroupNode::members(double now) const {
    std::vector<MemberInfo> m;
    if (localGroup < 0) return m;
    for (const auto& i : instances(now))
        if (i.group == localGroup) m.push_back(i);
    return m;
}

std::optional<smart::Curve> GroupNode::response(double now) const {
    if (localGroup < 0 || !lastResponse || now - responseAt > timing.responseTimeout) return std::nullopt;
    return lastResponse;
}

std::optional<std::array<float, kActivityBands>> GroupNode::activityOf(const Uuid& member, double now) const {
    if (member == id) return localActivityValid ? std::optional(localActivity) : std::nullopt;
    for (const auto& p : peers)
        if (p.uuid == member && now - p.activityAt < timing.activityTimeout) return p.activity;
    return std::nullopt;
}

} // namespace ondas::group
