// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/LinearPhaseEngine.h"

namespace ondas {
using namespace juce;

LinearPhaseEngine::LinearPhaseEngine(BandReader reader, CurveReader curve)
    : Thread("Ondas linear phase"), readBands(std::move(reader)), readCurve(std::move(curve)) {}

LinearPhaseEngine::~LinearPhaseEngine() { stopThread(2000); }

void LinearPhaseEngine::prepare(double rate, int maxBlock, int slots) {
    stopThread(2000);
    sampleRate = rate;
    ms.setSize(2, maxBlock);
    convolution.prepare(rate, maxBlock, slots);
    designNow();   // first kernel before audio starts
    prepared = true;
    startThread(Priority::low);
}

void LinearPhaseEngine::release() {
    prepared = false;
    stopThread(2000);
}

void LinearPhaseEngine::reset() { convolution.reset(); }

void LinearPhaseEngine::designNow() {
    designed = readBands();
    designedCurve = readCurve();
    designedFactor = lengthFactor.load();
    auto k = designLinearPhase(designed, sampleRate, &designedCurve, designedFactor);
    AudioBuffer<float> ir(2, static_cast<int>(k.mid.size()));
    ir.copyFrom(0, 0, k.mid.data(), static_cast<int>(k.mid.size()));
    ir.copyFrom(1, 0, k.side.data(), static_cast<int>(k.side.size()));
    convolution.load(ir, true);
    latency = linearPhaseLatency(sampleRate, designedFactor);
}

void LinearPhaseEngine::run() {
    while (!threadShouldExit()) {
        if (readBands() != designed || readCurve() != designedCurve || lengthFactor.load() != designedFactor) designNow();
        wait(40);
    }
}

void LinearPhaseEngine::process(int slot, float* left, float* right, int n) {
    if (ms.getNumSamples() < n) return;   // host broke its maximum block size
    float* m = ms.getWritePointer(0);
    float* s = ms.getWritePointer(1);
    for (int i = 0; i < n; ++i) {
        const float l = left[i], r = right ? right[i] : left[i];
        m[i] = 0.5f * (l + r);
        s[i] = 0.5f * (l - r);
    }
    convolution.process(slot, m, s, n);
    for (int i = 0; i < n; ++i) {
        left[i] = m[i] + s[i];
        if (right) right[i] = m[i] - s[i];
    }
}

} // namespace ondas
