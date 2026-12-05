// Ondas EQ — fits a correction curve with EQ bands (bells and shelves). Derived from ZLEqualizer 2's EQ-match
// optimizer (source/chore/eq_match, Copyright (C) 2026 zsliu98, AGPL-3.0): the same seeded greedy search with bounded
// Levenberg-Marquardt refinement, restricted to second-order sections and to the band gain range of Ondas.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <functional>
#include <span>
#include <vector>

#include "dsp/Equalizer.h"
#include "dsp/filter/helpers.hpp"

namespace ondas::bandfit {
using Bands = std::vector<zldsp::filter::FilterParameters>;

struct FitResult {
    std::vector<Bands> by_band_count{Bands{}};   // index n holds the fit with n bands
    size_t suggested_num_bands = 0;
};

// fits `target_db` (dB at `freqs` Hz) with up to `max_bands` kPeak / kLowShelf / kHighShelf sections of order 2
FitResult fit(double sample_rate, std::span<const float> freqs, std::span<const float> target_db, size_t max_bands,
              const std::function<bool()>& should_stop);

// Ondas bands for a match curve (dB on the match grid): the suggested number of bands, at most `maxBands`, on
// `mode`, fitted between fmin and fmax (fmax 0 = no limit); `residualDb` (optional) gets the RMS error of the fit there
std::vector<BandParams> bandsForCurve(const std::vector<double>& curveDb, double sampleRate, int maxBands, ChannelMode mode,
                                      double fmin = 20.0, double fmax = 20000.0, double* residualDb = nullptr,
                                      const std::function<bool()>& shouldStop = [] { return false; });
} // namespace ondas::bandfit
