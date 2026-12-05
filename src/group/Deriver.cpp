// SPDX-License-Identifier: AGPL-3.0-or-later
#include "group/Deriver.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ondas::group {

std::vector<smart::Curve> UnmaskDeriver::derive(const std::vector<DeriveInput>& members) {
    std::vector<unmask::Member> m;
    m.reserve(members.size());
    for (const auto& in : members) m.push_back({meanSpectrumDb(*in.observation), in.layer});
    unmask::Settings s;
    s.impact = 100.0;
    s.maxCutDb = maxCut;
    std::vector<smart::Curve> out;
    out.reserve(m.size());
    for (size_t k = 0; k < m.size(); ++k) {
        std::vector<unmask::Member> others;
        for (size_t j = 0; j < m.size(); ++j)
            if (j != k) others.push_back(m[j]);
        out.push_back(unmask::groupResponse(m[k], others, s));
    }
    return out;
}

namespace {
constexpr int N = smart::kGridSize;

double bark(double f) { return 13.0 * std::atan(0.00076 * f) + 3.5 * std::atan((f / 7500.0) * (f / 7500.0)); }

// spreading of a masker at band k onto band b (power ratio), Schroeder's function on the Bark distance
const std::array<std::array<double, N>, N>& spreading() {
    static const auto m = [] {
        std::array<std::array<double, N>, N> s{};
        for (int b = 0; b < N; ++b)
            for (int k = 0; k < N; ++k) {
                const double dz = bark(smart::gridHz(b)) - bark(smart::gridHz(k)) + 0.474;
                const double db = 15.81 + 7.5 * dz - 17.5 * std::sqrt(1.0 + dz * dz);
                s[static_cast<size_t>(b)][static_cast<size_t>(k)] = std::pow(10.0, db / 10.0);
            }
        return s;
    }();
    return m;
}

// band power of each frame (the observation is power^0.6)
std::vector<std::array<double, N>> powers(const Observation& o) {
    std::vector<std::array<double, N>> p(static_cast<size_t>(std::max(0, o.frames)));
    for (int f = 0; f < o.frames; ++f)
        for (int b = 0; b < N; ++b)
            p[static_cast<size_t>(f)][static_cast<size_t>(b)] =
                std::pow(std::max(0.0f, o.values[static_cast<size_t>(f * N + b)]), 1.0 / kCompression);
    return p;
}
} // namespace

std::vector<std::pair<size_t, size_t>> pairFrames(const Observation& a, const Observation& b) {
    std::vector<std::pair<size_t, size_t>> out;
    const size_t na = static_cast<size_t>(std::max(0, a.frames)), nb = static_cast<size_t>(std::max(0, b.frames));
    if (na == 0 || nb == 0) return out;
    auto timed = [](const Observation& o, size_t n) {
        if (o.times.size() != n) return false;
        for (double t : o.times)
            if (t <= 0.0) return false;
        return true;
    };
    if (timed(a, na) && timed(b, nb) && na > 1) {
        std::vector<double> d;   // the hop: the median step between consecutive frames
        for (size_t f = 1; f < na; ++f) d.push_back(std::abs(a.times[f] - a.times[f - 1]));
        std::nth_element(d.begin(), d.begin() + static_cast<long>(d.size() / 2), d.end());
        // the same moment within a quarter of a second: tracks behind a latent plug-in (an external instrument, a
        // bridge) are played that much later than the others
        const double tol = std::max(250.0, 0.6 * std::clamp(d[d.size() / 2], 10.0, 500.0));
        // b's frames by time (song positions go back when the host loops or seeks)
        std::vector<size_t> order(nb);
        for (size_t j = 0; j < nb; ++j) order[j] = j;
        std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return b.times[x] < b.times[y]; });
        for (size_t f = 0; f < na; ++f) {
            const double t = a.times[f];
            const auto it = std::lower_bound(order.begin(), order.end(), t, [&](size_t j, double v) { return b.times[j] < v; });
            size_t best = nb;
            if (it != order.end()) best = *it;
            if (it != order.begin() && (best == nb || std::abs(b.times[*(it - 1)] - t) < std::abs(b.times[best] - t))) best = *(it - 1);
            if (best < nb && std::abs(b.times[best] - t) <= tol) out.emplace_back(f, best);
        }
        // hardly any common moment (learnt at other times, or clocks that do not compare): aligned from the end
        if (out.size() * 4 >= std::min(na, nb)) return out;
        out.clear();
    }
    const size_t n = std::min(na, nb);   // no times: the most recent frames of each, aligned from the end
    for (size_t f = 0; f < n; ++f) out.emplace_back(na - n + f, nb - n + f);
    return out;
}

std::vector<smart::Curve> MaskingDeriver::derive(const std::vector<DeriveInput>& members) {
    std::vector<smart::Curve> out;
    for (auto& d : deriveDetailed(members)) out.push_back(d.response);
    return out;
}

std::vector<Derived> MaskingDeriver::deriveDetailed(const std::vector<DeriveInput>& members) {
    const size_t n = members.size();
    std::vector<Derived> out(n);
    if (n < 2) return out;
    const auto& S = spreading();
    static const auto barkOf = [] {
        std::array<double, N> z{};
        for (int b = 0; b < N; ++b) z[static_cast<size_t>(b)] = bark(smart::gridHz(b));
        return z;
    }();
    std::vector<std::vector<std::array<double, N>>> P(n), T(n);   // power and masking threshold, per frame
    for (size_t m = 0; m < n; ++m) {
        P[m] = powers(*members[m].observation);
        T[m].resize(P[m].size());
        for (size_t f = 0; f < P[m].size(); ++f) {
            const auto& p = P[m][f];
            // each masker band's index: tonal where it stands out from its neighbours (+-3 bands), else noise-like
            std::array<double, N> weighted{};
            for (int k = 0; k < N; ++k) {
                double around = 0.0;
                int cnt = 0;
                for (int j = std::max(0, k - 3); j <= std::min(N - 1, k + 3); ++j)
                    if (j != k) {
                        around += p[static_cast<size_t>(j)];
                        ++cnt;
                    }
                const double peak = 10.0 * std::log10(std::max(p[static_cast<size_t>(k)], 1e-30) / std::max(around / cnt, 1e-30));
                const double tonal = std::clamp((peak - 2.0) / 8.0, 0.0, 1.0);
                const double indexDb = tonal * (set.tonalIndexDb + barkOf[static_cast<size_t>(k)]) + (1.0 - tonal) * set.noiseIndexDb;
                weighted[static_cast<size_t>(k)] = p[static_cast<size_t>(k)] * std::pow(10.0, -indexDb / 10.0);
            }
            for (int b = 0; b < N; ++b) {
                double e = 0;
                for (int k = 0; k < N; ++k) e += S[static_cast<size_t>(b)][static_cast<size_t>(k)] * weighted[static_cast<size_t>(k)];
                T[m][f][static_cast<size_t>(b)] = e;
            }
        }
    }
    const double margin = std::pow(10.0, set.marginDb / 10.0), floor = std::pow(10.0, -set.floorDb / 10.0),
                 presence = std::pow(10.0, -set.presenceDb / 10.0);
    auto smooth5 = [](const smart::Curve& c) {   // 5-band triangular smoothing
        smart::Curve sm{};
        for (int b = 0; b < N; ++b) {
            double a = 0, w = 0;
            for (int k = -2; k <= 2; ++k) {
                const double wk = 3.0 - std::abs(k);
                a += wk * c[static_cast<size_t>(std::clamp(b + k, 0, N - 1))];
                w += wk;
            }
            sm[static_cast<size_t>(b)] = a / w;
        }
        return sm;
    };
    for (size_t j = 0; j < n; ++j) {   // j: the track that may yield
        smart::Curve cut{};
        std::vector<std::pair<size_t, smart::Curve>> per;   // the cut due to each protected track
        for (size_t i = 0; i < n; ++i) {   // i: the track to protect
            if (i == j) continue;
            const double prio = unmask::priority(members[j].layer, members[i].layer) >= 1.0 ? 1.0
                                : members[j].layer == members[i].layer                     ? set.sameLayer
                                                                                            : 0.0;
            if (prio <= 0.0) continue;
            const auto pairs = pairFrames(*members[i].observation, *members[j].observation);   // frames played together
            if (pairs.empty()) continue;
            smart::Curve sum{};
            for (const auto& [fi, fj] : pairs) {
                const auto& pi = P[i][fi];
                const auto& tj = T[j][fj];
                const auto& pj = P[j][fj];
                const double peak = *std::max_element(pi.begin(), pi.end());
                if (peak <= 0.0) continue;
                for (int b = 0; b < N; ++b) {
                    const double p = pi[static_cast<size_t>(b)];
                    if (p < peak * floor) continue;   // too quiet in this track to matter
                    if (pj[static_cast<size_t>(b)] < p * presence) continue;   // the masking comes from elsewhere: no cut here
                    // the cut that brings the protected track `margin` above the threshold
                    const double need = 10.0 * std::log10(tj[static_cast<size_t>(b)] * margin / p);
                    if (need > 0.0) sum[static_cast<size_t>(b)] += std::min(need, set.maxCutDb);
                }
            }
            smart::Curve c{};
            for (int b = 0; b < N; ++b) {
                c[static_cast<size_t>(b)] = prio * sum[static_cast<size_t>(b)] / static_cast<double>(pairs.size());
                cut[static_cast<size_t>(b)] = std::max(cut[static_cast<size_t>(b)], c[static_cast<size_t>(b)]);
            }
            per.emplace_back(i, c);
        }
        // a smooth curve; the part common to all bands is a level change, not unmasking: part of the median is
        // removed, so the track gives up room mostly where the clash stands out
        const auto sm = smooth5(cut);
        auto sorted = sm;
        std::nth_element(sorted.begin(), sorted.begin() + N / 2, sorted.end());
        const double median = sorted[N / 2];
        for (int b = 0; b < N; ++b)
            out[j].response[static_cast<size_t>(b)] = -std::min(set.maxCutDb, std::max(0.0, sm[static_cast<size_t>(b)] - set.levelShare * median));
        // shares: each protected track's smoothed cut over the strongest
        std::vector<smart::Curve> smoothed;
        smart::Curve strongest{};
        for (const auto& [i, c] : per) {
            smoothed.push_back(smooth5(c));
            for (int b = 0; b < N; ++b) strongest[static_cast<size_t>(b)] = std::max(strongest[static_cast<size_t>(b)], smoothed.back()[static_cast<size_t>(b)]);
        }
        for (size_t k = 0; k < per.size(); ++k) {
            DerivedSource src{per[k].first, {}};
            double most = 0.0;
            for (int b = 0; b < N; ++b) {
                const double s = strongest[static_cast<size_t>(b)] > 1e-9 ? smoothed[k][static_cast<size_t>(b)] / strongest[static_cast<size_t>(b)] : 0.0;
                src.share[static_cast<size_t>(b)] = s;
                most = std::max(most, s * -out[j].response[static_cast<size_t>(b)]);
            }
            if (most > 0.05) out[j].sources.push_back(src);   // only the tracks that cause some of the cut
        }
    }
    return out;
}

} // namespace ondas::group
