// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dsp/AnalysisFile.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ondas::match {
namespace {
struct Parser {
    const std::vector<uint8_t>& d;
    const Inflate& inflate;
    ImportedAnalysis& out;
    std::string& error;
    size_t i = 0;

    bool name(std::string& n) {
        const auto* p = static_cast<const uint8_t*>(std::memchr(d.data() + i, 0, d.size() - i));
        if (!p) return fail("unterminated name");
        n.assign(reinterpret_cast<const char*>(d.data() + i), static_cast<size_t>(p - (d.data() + i)));
        i = static_cast<size_t>(p - d.data()) + 1;
        return true;
    }
    bool fail(const char* why) {
        error = why;
        return false;
    }
    // node body until '/' (or the end); `path` = names of the enclosing nodes
    bool node(std::vector<std::string>& path) {
        while (i < d.size()) {
            const char t = static_cast<char>(d[i++]);
            if (t == '\0') continue;
            if (t == '/' || t == '~') return true;
            if (t == 'A') {
                std::string n;
                if (!name(n) || i >= d.size()) return fail("bad attribute");
                const char w = static_cast<char>(d[i++]);
                const size_t size = w == '1' ? 1 : w == '2' ? 2 : w == '4' ? 4 : w == '8' ? 8 : 0;
                if (size == 0 || i + size > d.size()) return fail("bad attribute width");
                uint64_t v = 0;
                for (size_t k = 0; k < size; ++k) v |= static_cast<uint64_t>(d[i + k]) << (8 * k);
                i += size;
                if (n == "Defined" && path.empty()) out.defined = v != 0;
            } else if (t == 'X') {
                std::string n;
                if (!name(n)) return false;
                path.push_back(n);
                if (!node(path)) return false;
                path.pop_back();
            } else if (t == 'V') {
                if (i + 5 > d.size()) return fail("bad value");
                const char kind = static_cast<char>(d[i]);
                uint32_t len = 0;
                std::memcpy(&len, d.data() + i + 1, 4);   // little-endian hosts
                i += 5;
                if (i + len > d.size()) return fail("truncated value");
                std::vector<uint8_t> raw(d.begin() + static_cast<long>(i), d.begin() + static_cast<long>(i + len)), plain;
                i += len;
                if (kind == 'z') {
                    if (!inflate(raw.data(), raw.size(), plain)) return fail("bad compressed value");
                } else {
                    plain = std::move(raw);
                }
                store(path, plain);
            } else {
                return fail("unknown tag");
            }
        }
        return true;
    }
    void store(const std::vector<std::string>& path, const std::vector<uint8_t>& v) {
        if (path.size() != 2 || (path[0] != "0" && path[0] != "1")) return;
        if (path[1] != "Spectrum" && path[1] != "SpectrumMax") return;
        if (v.size() != static_cast<size_t>(kPoints) * 4) return;
        auto& dst = (path[1] == "Spectrum" ? out.avg : out.max)[path[0] == "0" ? 0 : 1];
        dst.resize(kPoints);
        std::memcpy(dst.data(), v.data(), v.size());
    }
};
} // namespace

bool readAnalysisFile(const std::vector<uint8_t>& file, const Inflate& inflate, ImportedAnalysis& out, std::string& error) {
    out = {};
    std::vector<uint8_t> d;
    if (file.empty() || !inflate(file.data(), file.size(), d)) {
        error = "not a compressed analysis file";
        return false;
    }
    static const char kHeader[] = "MBXXAnalysis";
    const auto h = std::search(d.begin(), d.begin() + static_cast<long>(std::min<size_t>(d.size(), 64)), kHeader, kHeader + 12);
    if (h == d.begin() + static_cast<long>(std::min<size_t>(d.size(), 64))) {
        error = "not an analysis file";
        return false;
    }
    Parser p{d, inflate, out, error, static_cast<size_t>(h - d.begin()) + 13};
    std::vector<std::string> path;
    if (!p.node(path)) return false;
    if (out.avg[0].empty()) {
        error = "no spectrum in the file";
        return false;
    }
    return true;
}

Analysis fromImported(const ImportedAnalysis& a) {
    // the Ondas analysis has the same definition: the values are used as they are
    Analysis r;
    r.defined = a.defined && !a.avg[0].empty();
    if (!r.defined) return r;
    for (size_t c = 0; c < 2; ++c) {
        const auto& avg = a.avg[c].empty() ? a.avg[0] : a.avg[c];
        const auto& mx = a.max[c].empty() ? avg : a.max[c];
        r.avg[c].assign(avg.begin(), avg.end());
        r.max[c].assign(mx.begin(), mx.end());
    }
    return r;
}

} // namespace ondas::match
