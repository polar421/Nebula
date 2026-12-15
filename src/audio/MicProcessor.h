// SPDX-License-Identifier: GPL-3.0-or-later
// Per-profile microphone processor. Every profile owns an instance so the
// recording and streaming mixes can use different gain, gate, compressor and
// noise suppression settings without touching the shared capture stream.
#pragma once

#include "config/Config.h"

namespace nb {

class MicProcessor {
public:
    // Processes interleaved 48 kHz stereo float samples in place.
    void process(float *stereo, int frames, const AudioProfile &profile);
    void reset();

    float gainReduction() const { return m_lastGain; }

private:
    float m_gateGain = 1.0f;
    float m_compEnv = 0.0f;
    float m_compGain = 1.0f;
    float m_noiseFloor = 0.002f;
    float m_suppressGain = 1.0f;
    float m_lastGain = 1.0f;
};

} // namespace nb
