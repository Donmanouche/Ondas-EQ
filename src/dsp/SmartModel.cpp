// SPDX-License-Identifier: AGPL-3.0-or-later
#include "dsp/SmartModel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ondas::smart {
namespace {
constexpr int kBands = kGridSize;
using Channels = std::vector<std::array<double, kBands>>;

double percentile(std::vector<double>& v, double q) {   // numpy's default (linear interpolation)
    std::sort(v.begin(), v.end());
    const double pos = q / 100.0 * static_cast<double>(v.size() - 1);
    const auto lo = static_cast<size_t>(std::floor(pos));
    const auto hi = std::min(lo + 1, v.size() - 1);
    return v[lo] + (pos - static_cast<double>(lo)) * (v[hi] - v[lo]);
}

// 'same' convolution along the bands, zero padding (as torch.nn.Conv1d with padding k / 2)
Channels conv(const Model::Conv& c, const Channels& x) {
    Channels y(static_cast<size_t>(c.out));
    const int p = c.k / 2;
    for (int o = 0; o < c.out; ++o) {
        auto& out = y[static_cast<size_t>(o)];
        out.fill(c.b[static_cast<size_t>(o)]);
        for (int i = 0; i < c.in; ++i) {
            const auto& in = x[static_cast<size_t>(i)];
            const float* w = &c.w[(static_cast<size_t>(o) * static_cast<size_t>(c.in) + static_cast<size_t>(i)) * static_cast<size_t>(c.k)];
            for (int j = 0; j < c.k; ++j) {
                const double wj = w[j];
                const int off = j - p;
                const int b0 = std::max(0, -off), b1 = std::min(kBands, kBands - off);
                for (int b = b0; b < b1; ++b) out[static_cast<size_t>(b)] += wj * in[static_cast<size_t>(b + off)];
            }
        }
    }
    return y;
}

void gelu(Channels& x) {
    for (auto& ch : x)
        for (auto& v : ch) v = 0.5 * v * (1.0 + std::erf(v / std::sqrt(2.0)));
}

Curve smooth9(const Curve& v) {   // moving average over 9 bands, edges extended
    Curve out{};
    for (int i = 0; i < kBands; ++i) {
        double a = 0;
        for (int j = -4; j <= 4; ++j) a += v[static_cast<size_t>(std::clamp(i + j, 0, kBands - 1))];
        out[static_cast<size_t>(i)] = a / 9.0;
    }
    return out;
}

void removeMean(Curve& c) {
    double m = 0;
    for (double v : c) m += v;
    m /= kBands;
    for (auto& v : c) v -= m;
}
} // namespace

FrameStats frameStats(const std::vector<Curve>& frames) {
    FrameStats s;
    if (frames.size() < 8) return s;
    std::vector<double> col(frames.size());
    for (int b = 0; b < kBands; ++b) {
        double sum = 0, sq = 0;
        for (size_t f = 0; f < frames.size(); ++f) {
            col[f] = 10.0 * std::log10(frames[f][static_cast<size_t>(b)] + 1e-12);
            sum += col[f];
        }
        const double m = sum / static_cast<double>(frames.size());
        for (double v : col) sq += (v - m) * (v - m);
        s.mean[static_cast<size_t>(b)] = m;
        s.std[static_cast<size_t>(b)] = std::sqrt(sq / static_cast<double>(frames.size()));
        s.p10[static_cast<size_t>(b)] = percentile(col, 10.0);
        s.p90[static_cast<size_t>(b)] = percentile(col, 90.0);
    }
    s.valid = true;
    return s;
}

bool Model::valid() const {
    auto ok = [](const Conv& c, int out, int in) {
        return c.out == out && c.in == in && c.k > 0 && c.w.size() == static_cast<size_t>(out * in * c.k) && c.b.size() == static_cast<size_t>(out);
    };
    return width > 0 && ok(c1, width, 10) && ok(c2, width, 2 * width) && ok(c3, width, width) && ok(o, 1, width);
}

Curve Model::correction(const FrameStats& s, const Profile& p) const {
    Curve out{};
    if (!valid() || !s.valid) return out;
    // the inputs, as tools/ondas_train/train.py inputs()
    double lvl = 0, tm = 0;
    for (int b = 0; b < kBands; ++b) {
        lvl += s.mean[static_cast<size_t>(b)];
        tm += p.target[static_cast<size_t>(b)];
    }
    lvl /= kBands;
    tm /= kBands;
    Channels x(10);
    Curve d{};
    for (size_t b = 0; b < kBands; ++b) {
        const double m = s.mean[b] - lvl, t = p.target[b] - tm;
        d[b] = t - m;
        x[0][b] = m / 10;
        x[1][b] = s.std[b] / 5;
        x[2][b] = (s.p10[b] - lvl) / 10;
        x[3][b] = (s.p90[b] - lvl) / 10;
        x[4][b] = d[b] / 10;
        x[5][b] = t / 10;
        x[6][b] = p.maxBoost[b] / 25;
        x[7][b] = p.maxCut[b] / 25;
        x[8][b] = p.spreadUp[b] - 1;
        x[9][b] = p.spreadDown[b] - 1;
    }
    auto h = conv(c1, x);
    gelu(h);
    Channels cat(h);   // with the global context: each channel's mean over the bands
    for (const auto& ch : h) {
        double m = 0;
        for (double v : ch) m += v;
        std::array<double, kBands> g{};
        g.fill(m / kBands);
        cat.push_back(g);
    }
    auto h2 = conv(c2, cat);
    gelu(h2);
    auto h3 = conv(c3, h2);
    gelu(h3);
    for (size_t c = 0; c < h3.size(); ++c)
        for (size_t b = 0; b < kBands; ++b) h3[c][b] += h2[c][b];
    const auto y = conv(o, h3);
    Curve net{};
    for (size_t b = 0; b < kBands; ++b) net[b] = 10.0 * y[0][b];
    removeMean(net);
    if (residual) {
        Curve r = smooth9(d);
        for (auto& v : r) v *= ruleK;
        removeMean(r);
        for (size_t b = 0; b < kBands; ++b) out[b] = r[b] + net[b];
    } else {
        out = net;
    }
    return out;
}

} // namespace ondas::smart
