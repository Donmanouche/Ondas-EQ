// Ondas EQ — group messages ("ONDG" version 2), little-endian. Every message starts with
//   magic "ONDG" | version u8 = 2 | kind u8 | sender uuid[16] | group u8 (0xff = none)
// then, by kind:
//   Hello 'H'        layer u8 | flags u8 (1 = has observation, 2 = learning) | joined at u64 (ms, wall clock) |
//                    seq u32 | name (u8 len + bytes)
//   Observation 'O'  observation id u32 | frames u16 | first frame u16 | frame count u16 | count x u64 frame time (ms
//                    since the epoch, 0 = unknown) | count x 128 float32
//                    (an observation travels in chunks of up to kChunkFrames frames)
//   Response 'R'     target uuid[16] | seq u32 | 128 float32 (dB) | source count u8 | per source: uuid[16] |
//                    128 u8 (share of the cut due to that track, /255)
//   Activity 'A'     seq u32 | kActivityBands u8 (0..255: how much the track plays in each band now)
//   Command 'C'      target uuid[16] | action u8 | group u8 (0xff = none) | layer u8 | value u8
//                    [SetParam: parameter id (u8 len + bytes) | value float32]
//                    (sent from one instance's group view to another instance)
//   Display 'D'      seq u32 | profile (u8 len + bytes) | flags u8 (1 = smart on) | 3 x 128 float32 (dB on the profile
//                    grid: input spectrum, total curve, group response) | band count u8 | per band: flags u8 (1 on,
//                    2 dynamic) | type u8 | channel u8 | frequency, gain, Q float32
//                    (twice a second from every instance, for the group overview)
// JUCE-free.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "dsp/Smart.h"
#include "dsp/Unmask.h"

namespace ondas::group {

using Uuid = std::array<uint8_t, 16>;
using Bytes = std::vector<uint8_t>;

inline constexpr uint8_t kProtocolVersion = 3;
inline constexpr int kActivityBands = 8;   // octave bands from 63 Hz (see activityBandHz)
inline constexpr int kChunkFrames = 32;
inline constexpr int kGroups = 8;   // groups A..H

enum class Kind : uint8_t { Hello = 'H', Observation = 'O', Response = 'R', Command = 'C', Display = 'D', Activity = 'A' };

// centre frequency of an activity band (63 Hz .. 8 kHz, octaves) and the activity band of a frequency
double activityBandHz(int band);
int activityBandOf(double hz);

struct Header {
    Kind kind = Kind::Hello;
    Uuid sender{};
    int group = -1;
};

struct Hello {
    unmask::Layer layer = unmask::Layer::Middle;
    bool hasObservation = false;
    bool learning = false;
    uint64_t joinedAtMs = 0;
    uint32_t seq = 0;
    std::string name;   // <= 63 bytes
};

struct ObservationChunk {
    uint32_t id = 0;
    int frames = 0;       // frames of the whole observation
    int firstFrame = 0;
    int count = 0;        // frames in this chunk
    std::vector<double> times;   // count (ms since the epoch, 0 = unknown)
    std::vector<float> values;   // count x kGridSize
};

// The part of a member's cut due to one track it protects (0..1 per band): the cut follows that track's activity.
struct CutSource {
    Uuid track{};
    smart::Curve share{};
    bool operator==(const CutSource&) const = default;
};

struct Response {
    Uuid target{};
    uint32_t seq = 0;
    smart::Curve curveDb{};
    std::vector<CutSource> sources;   // <= 15
};

struct Activity {
    uint32_t seq = 0;
    std::array<float, kActivityBands> bands{};   // 0..1
};

struct Command {
    enum class Action : uint8_t { Assign = 1, Leave = 2, Learn = 3, SetParam = 4 };
    Uuid target{};
    Action action = Action::Assign;
    int group = -1;                                // Assign
    unmask::Layer layer = unmask::Layer::Middle;   // Assign
    bool value = false;                            // Learn: start (true) or stop
    std::string param;                             // SetParam: parameter id (<= 63 bytes)
    float paramValue = 0.f;                        // SetParam: plain value
    bool operator==(const Command&) const = default;
};

// What the group overview shows of one instance.
struct DisplayBand {
    bool on = false, dynamic = false;
    uint8_t type = 0, mode = 0;   // BandType, ChannelMode
    float freq = 1000.f, gainDb = 0.f, q = 0.7f;
    bool operator==(const DisplayBand&) const = default;
};
struct Display {
    uint32_t seq = 0;
    std::string profile;   // <= 63 bytes
    bool smartOn = false;
    smart::Curve spectrumDb{}, curveDb{}, groupDb{};
    std::vector<DisplayBand> bands;   // <= 32
};

Bytes encodeHello(const Header& h, const Hello& m);
Bytes encodeDisplay(const Header& h, const Display& m);
bool decodeDisplay(const uint8_t* data, size_t size, Display& out);
Bytes encodeObservationChunk(const Header& h, const ObservationChunk& m);
Bytes encodeResponse(const Header& h, const Response& m);
Bytes encodeCommand(const Header& h, const Command& m);
Bytes encodeActivity(const Header& h, const Activity& m);

// header of any message; false when it is not a valid Ondas group message
bool decodeHeader(const uint8_t* data, size_t size, Header& out);
bool decodeHello(const uint8_t* data, size_t size, Hello& out);
bool decodeObservationChunk(const uint8_t* data, size_t size, ObservationChunk& out);
bool decodeResponse(const uint8_t* data, size_t size, Response& out);
bool decodeCommand(const uint8_t* data, size_t size, Command& out);
bool decodeActivity(const uint8_t* data, size_t size, Activity& out);

Uuid randomUuid();

} // namespace ondas::group
