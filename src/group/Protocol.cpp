// SPDX-License-Identifier: AGPL-3.0-or-later
#include "group/Protocol.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

namespace ondas::group {
namespace {
constexpr uint8_t kMagic[4] = {'O', 'N', 'D', 'G'};
constexpr size_t kHeaderSize = 4 + 1 + 1 + 16 + 1;

struct Writer {
    Bytes b;
    void u8(uint8_t v) { b.push_back(v); }
    void uint(uint64_t v, int n) {
        for (int k = 0; k < n; ++k) b.push_back(static_cast<uint8_t>(v >> (8 * k)));
    }
    void f32(float v) {
        uint32_t u;
        std::memcpy(&u, &v, 4);
        uint(u, 4);
    }
    void raw(const uint8_t* p, size_t n) { b.insert(b.end(), p, p + n); }
};

struct Reader {
    const uint8_t* d;
    size_t n, i = kHeaderSize;
    bool ok = true;
    bool need(size_t k) {
        ok = ok && i + k <= n;
        return ok;
    }
    uint8_t u8() { return need(1) ? d[i++] : 0; }
    uint64_t uint(int k) {
        if (!need(static_cast<size_t>(k))) return 0;
        uint64_t v = 0;
        for (int j = 0; j < k; ++j) v |= static_cast<uint64_t>(d[i + j]) << (8 * j);
        i += static_cast<size_t>(k);
        return v;
    }
    float f32() {
        const auto u = static_cast<uint32_t>(uint(4));
        float v;
        std::memcpy(&v, &u, 4);
        return v;
    }
    void raw(uint8_t* p, size_t k) {
        if (!need(k)) return;
        std::memcpy(p, d + i, k);
        i += k;
    }
};

Writer start(const Header& h, Kind kind) {
    Writer w;
    w.raw(kMagic, 4);
    w.u8(kProtocolVersion);
    w.u8(static_cast<uint8_t>(kind));
    w.raw(h.sender.data(), 16);
    w.u8(static_cast<uint8_t>(h.group < 0 ? 0xff : h.group));
    return w;
}

bool expect(const uint8_t* d, size_t n, Kind kind) {
    Header h;
    return decodeHeader(d, n, h) && h.kind == kind;
}
} // namespace

Uuid randomUuid() {
    std::random_device rd;
    Uuid u{};
    for (auto& b : u) b = static_cast<uint8_t>(rd());
    return u;
}

Bytes encodeHello(const Header& h, const Hello& m) {
    auto w = start(h, Kind::Hello);
    w.u8(static_cast<uint8_t>(m.layer));
    w.u8(static_cast<uint8_t>((m.hasObservation ? 1 : 0) | (m.learning ? 2 : 0)));
    w.uint(m.joinedAtMs, 8);
    w.uint(m.seq, 4);
    const auto len = std::min<size_t>(m.name.size(), 63);
    w.u8(static_cast<uint8_t>(len));
    w.raw(reinterpret_cast<const uint8_t*>(m.name.data()), len);
    return std::move(w.b);
}

Bytes encodeObservationChunk(const Header& h, const ObservationChunk& m) {
    auto w = start(h, Kind::Observation);
    w.uint(m.id, 4);
    w.uint(static_cast<uint64_t>(m.frames), 2);
    w.uint(static_cast<uint64_t>(m.firstFrame), 2);
    w.uint(static_cast<uint64_t>(m.count), 2);
    for (int k = 0; k < m.count; ++k)
        w.uint(k < static_cast<int>(m.times.size()) ? static_cast<uint64_t>(std::max(0.0, m.times[static_cast<size_t>(k)])) : 0, 8);
    for (int k = 0; k < m.count * smart::kGridSize; ++k) w.f32(m.values[static_cast<size_t>(k)]);
    return std::move(w.b);
}

Bytes encodeActivity(const Header& h, const Activity& m) {
    auto w = start(h, Kind::Activity);
    w.uint(m.seq, 4);
    for (float v : m.bands) w.u8(static_cast<uint8_t>(std::lround(std::clamp(v, 0.f, 1.f) * 255.f)));
    return std::move(w.b);
}

double activityBandHz(int band) { return 62.5 * std::pow(2.0, std::clamp(band, 0, kActivityBands - 1)); }

int activityBandOf(double hz) {
    return std::clamp(static_cast<int>(std::lround(std::log2(std::max(hz, 1.0) / 62.5))), 0, kActivityBands - 1);
}

Bytes encodeResponse(const Header& h, const Response& m) {
    auto w = start(h, Kind::Response);
    w.raw(m.target.data(), 16);
    w.uint(m.seq, 4);
    for (double v : m.curveDb) w.f32(static_cast<float>(v));
    const size_t ns = std::min<size_t>(m.sources.size(), 15);
    w.u8(static_cast<uint8_t>(ns));
    for (size_t s = 0; s < ns; ++s) {
        w.raw(m.sources[s].track.data(), 16);
        for (double v : m.sources[s].share) w.u8(static_cast<uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)));
    }
    return std::move(w.b);
}

Bytes encodeCommand(const Header& h, const Command& m) {
    auto w = start(h, Kind::Command);
    w.raw(m.target.data(), 16);
    w.u8(static_cast<uint8_t>(m.action));
    w.u8(static_cast<uint8_t>(m.group < 0 ? 0xff : m.group));
    w.u8(static_cast<uint8_t>(m.layer));
    w.u8(m.value ? 1 : 0);
    if (m.action == Command::Action::SetParam) {
        const auto len = std::min<size_t>(m.param.size(), 63);
        w.u8(static_cast<uint8_t>(len));
        w.raw(reinterpret_cast<const uint8_t*>(m.param.data()), len);
        w.f32(m.paramValue);
    }
    return std::move(w.b);
}

Bytes encodeDisplay(const Header& h, const Display& m) {
    auto w = start(h, Kind::Display);
    w.uint(m.seq, 4);
    const auto len = std::min<size_t>(m.profile.size(), 63);
    w.u8(static_cast<uint8_t>(len));
    w.raw(reinterpret_cast<const uint8_t*>(m.profile.data()), len);
    w.u8(m.smartOn ? 1 : 0);
    for (const auto* c : {&m.spectrumDb, &m.curveDb, &m.groupDb})
        for (double v : *c) w.f32(static_cast<float>(v));
    const auto nb = std::min<size_t>(m.bands.size(), 32);
    w.u8(static_cast<uint8_t>(nb));
    for (size_t k = 0; k < nb; ++k) {
        const auto& b = m.bands[k];
        w.u8(static_cast<uint8_t>((b.on ? 1 : 0) | (b.dynamic ? 2 : 0)));
        w.u8(b.type);
        w.u8(b.mode);
        w.f32(b.freq);
        w.f32(b.gainDb);
        w.f32(b.q);
    }
    return std::move(w.b);
}

bool decodeDisplay(const uint8_t* d, size_t n, Display& m) {
    if (!expect(d, n, Kind::Display)) return false;
    Reader r{d, n};
    m.seq = static_cast<uint32_t>(r.uint(4));
    const size_t len = r.u8();
    if (!r.need(len)) return false;
    m.profile.resize(len);
    r.raw(reinterpret_cast<uint8_t*>(m.profile.data()), len);
    m.smartOn = (r.u8() & 1) != 0;
    for (auto* c : {&m.spectrumDb, &m.curveDb, &m.groupDb})
        for (auto& v : *c) v = r.f32();
    const size_t nb = r.u8();
    if (nb > 32) return false;
    m.bands.resize(nb);
    for (auto& b : m.bands) {
        const auto f = r.u8();
        b.on = (f & 1) != 0;
        b.dynamic = (f & 2) != 0;
        b.type = r.u8();
        b.mode = r.u8();
        b.freq = r.f32();
        b.gainDb = r.f32();
        b.q = r.f32();
    }
    return r.ok;
}

bool decodeHeader(const uint8_t* d, size_t n, Header& h) {
    if (n < kHeaderSize || std::memcmp(d, kMagic, 4) != 0 || d[4] != kProtocolVersion) return false;
    const auto k = static_cast<Kind>(d[5]);
    if (k != Kind::Hello && k != Kind::Observation && k != Kind::Response && k != Kind::Command && k != Kind::Display && k != Kind::Activity) return false;
    h.kind = k;
    std::memcpy(h.sender.data(), d + 6, 16);
    h.group = d[22] == 0xff ? -1 : d[22];
    return h.group < kGroups;
}

bool decodeHello(const uint8_t* d, size_t n, Hello& m) {
    if (!expect(d, n, Kind::Hello)) return false;
    Reader r{d, n};
    m.layer = static_cast<unmask::Layer>(std::min<int>(r.u8(), 2));
    const auto flags = r.u8();
    m.hasObservation = (flags & 1) != 0;
    m.learning = (flags & 2) != 0;
    m.joinedAtMs = r.uint(8);
    m.seq = static_cast<uint32_t>(r.uint(4));
    const size_t len = r.u8();
    m.name.resize(len);
    r.raw(reinterpret_cast<uint8_t*>(m.name.data()), len);
    return r.ok;
}

bool decodeObservationChunk(const uint8_t* d, size_t n, ObservationChunk& m) {
    if (!expect(d, n, Kind::Observation)) return false;
    Reader r{d, n};
    m.id = static_cast<uint32_t>(r.uint(4));
    m.frames = static_cast<int>(r.uint(2));
    m.firstFrame = static_cast<int>(r.uint(2));
    m.count = static_cast<int>(r.uint(2));
    if (!r.ok || m.frames > 256 || m.count > kChunkFrames || m.firstFrame + m.count > m.frames) return false;
    if (!r.need(static_cast<size_t>(m.count) * (8 + smart::kGridSize * 4))) return false;
    m.times.resize(static_cast<size_t>(m.count));
    for (auto& t : m.times) t = static_cast<double>(r.uint(8));
    m.values.resize(static_cast<size_t>(m.count * smart::kGridSize));
    for (auto& v : m.values) v = r.f32();
    return r.ok;
}

bool decodeResponse(const uint8_t* d, size_t n, Response& m) {
    if (!expect(d, n, Kind::Response)) return false;
    Reader r{d, n};
    r.raw(m.target.data(), 16);
    m.seq = static_cast<uint32_t>(r.uint(4));
    for (auto& v : m.curveDb) v = r.f32();
    m.sources.clear();
    const int ns = static_cast<int>(r.uint(1));
    if (!r.ok || ns > 15 || !r.need(static_cast<size_t>(ns) * (16 + smart::kGridSize))) return false;
    for (int s = 0; s < ns; ++s) {
        CutSource c;
        r.raw(c.track.data(), 16);
        for (auto& v : c.share) v = static_cast<double>(r.uint(1)) / 255.0;
        m.sources.push_back(c);
    }
    return r.ok;
}

bool decodeActivity(const uint8_t* d, size_t n, Activity& m) {
    if (!expect(d, n, Kind::Activity)) return false;
    Reader r{d, n};
    m.seq = static_cast<uint32_t>(r.uint(4));
    for (auto& v : m.bands) v = static_cast<float>(r.uint(1)) / 255.f;
    return r.ok;
}

bool decodeCommand(const uint8_t* d, size_t n, Command& m) {
    if (!expect(d, n, Kind::Command)) return false;
    Reader r{d, n};
    r.raw(m.target.data(), 16);
    const auto a = r.u8();
    if (a < 1 || a > 4) return false;
    m.action = static_cast<Command::Action>(a);
    const auto g = r.u8();
    m.group = g == 0xff || g >= kGroups ? -1 : g;
    m.layer = static_cast<unmask::Layer>(std::min<int>(r.u8(), 2));
    m.value = r.u8() != 0;
    if (m.action == Command::Action::SetParam) {
        const size_t len = r.u8();
        if (!r.need(len)) return false;
        m.param.resize(len);
        r.raw(reinterpret_cast<uint8_t*>(m.param.data()), len);
        m.paramValue = r.f32();
    }
    return r.ok;
}

} // namespace ondas::group
