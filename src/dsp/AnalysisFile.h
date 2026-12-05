// Ondas EQ — reader for imported analysis files (.manalysis): a zlib stream holding a tagged tree
//   A<name>\0<width '1'|'2'|'4'|'8'><little-endian value>   attribute
//   X<name>\0 ... /                                          node
//   V<kind><u32 length><bytes>                               value (kind 'z' = zlib-compressed)
//   ~                                                        end
// after a "\0MBXXAnalysis\0" header. Content: Defined, then channel nodes "0" and "1" (Mid / Side, or Left /
// Right), each with "Spectrum" (average) and "SpectrumMax", 4096 float32 band powers on the match grid.
// JUCE-free: zlib inflation is passed in by the caller.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "dsp/Match.h"

namespace ondas::match {

// inflates a complete zlib stream; false on error
using Inflate = std::function<bool(const uint8_t* data, size_t size, std::vector<uint8_t>& out)>;

struct ImportedAnalysis {
    bool defined = false;
    std::array<std::vector<float>, 2> avg, max;   // raw values from the file
};

// false (with a reason) when the file is not a readable analysis
bool readAnalysisFile(const std::vector<uint8_t>& file, const Inflate& inflate, ImportedAnalysis& out, std::string& error);

// Imported spectra as an Ondas match analysis (same definition, see dsp/Match.h). A file holding one channel
// gives it to both; a file without maximum spectra uses the averages.
// Note: with a fixed FFT size, the level of broadband material depends on the sample rate of the analysis
// (+0.18 dB for 48 kHz over 44.1 kHz); a file analysed at another rate than the session's carries that offset.
Analysis fromImported(const ImportedAnalysis& a);

} // namespace ondas::match
