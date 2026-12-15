// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/MicProcessor.h"

#include <algorithm>
#include <cmath>

namespace nb {
namespace {

float dbToLinear(float db)
{
    return std::pow(10.0f, db / 20.0f);
}

float linearToDb(float v)
{
    return 20.0f * std::log10(std::max(v, 1e-9f));
}

// One-pole smoothing coefficient for a time constant at 48 kHz.
float coeff(float ms)
{
    if (ms <= 0.0f)
        return 1.0f;
    return 1.0f - std::exp(-1.0f / (0.048f * ms));
}

} // namespace

void MicProcessor::reset()
{
    m_gateGain = 1.0f;
    m_compEnv = 0.0f;
    m_compGain = 1.0f;
    m_noiseFloor = 0.002f;
    m_suppressGain = 1.0f;
    m_lastGain = 1.0f;
}

void MicProcessor::process(float *stereo, int frames, const AudioProfile &profile)
{
    if (!stereo || frames <= 0)
        return;

    // -------------------------------------------------------- channel select
    if (profile.micChannel == QStringLiteral("left")) {
        for (int i = 0; i < frames; ++i)
            stereo[size_t(i) * 2 + 1] = stereo[size_t(i) * 2];
    } else if (profile.micChannel == QStringLiteral("right")) {
        for (int i = 0; i < frames; ++i)
            stereo[size_t(i) * 2] = stereo[size_t(i) * 2 + 1];
    } else if (profile.micChannel == QStringLiteral("mono")) {
        for (int i = 0; i < frames; ++i) {
            const float m = 0.5f * (stereo[size_t(i) * 2] + stereo[size_t(i) * 2 + 1]);
            stereo[size_t(i) * 2] = m;
            stereo[size_t(i) * 2 + 1] = m;
        }
    }

    // Frame level drives the gate and compressor envelope. Processing a whole
    // mixer block keeps the cost low and stays deterministic in tests.
    float peak = 0.0f;
    double sumSq = 0.0;
    for (int i = 0; i < frames * 2; ++i) {
        const float a = std::fabs(stereo[i]);
        peak = std::max(peak, a);
        sumSq += double(stereo[i]) * double(stereo[i]);
    }
    const float rms = float(std::sqrt(sumSq / double(std::max(1, frames * 2))));

    float firstGain = 1.0f;

    // Built-in adaptive noise reduction: track the quiet floor and gently
    // attenuate blocks that stay close to it. This is a downward expander, so
    // it needs no external plugin.
    if (profile.micNoiseSuppression) {
        if (rms < m_noiseFloor)
            m_noiseFloor = std::max(0.0002f, m_noiseFloor * 0.92f + rms * 0.08f);
        else
            m_noiseFloor = std::min(0.08f, m_noiseFloor * 0.999f + rms * 0.001f);
        const float threshold = std::max(0.002f, m_noiseFloor * 1.8f);
        const float target = rms < threshold ? std::max(0.12f, rms / threshold * 0.5f) : 1.0f;
        const float c = coeff(rms < threshold ? 35.0f : 90.0f);
        m_suppressGain += (target - m_suppressGain) * c;
        firstGain *= m_suppressGain;
    } else {
        m_suppressGain += (1.0f - m_suppressGain) * coeff(40.0f);
    }

    // Manual noise gate.
    if (profile.micNoiseGateEnabled) {
        const float threshold = dbToLinear(float(profile.micNoiseGateThresholdDb));
        const bool open = peak >= threshold;
        const float target = open ? 1.0f : 0.0f;
        const float c = coeff(open ? 4.0f : 90.0f);
        m_gateGain += (target - m_gateGain) * c;
        firstGain *= m_gateGain;
    } else {
        m_gateGain += (1.0f - m_gateGain) * coeff(8.0f);
    }

    // Compressor. Envelope above threshold is reduced by the selected ratio.
    if (profile.micCompressorEnabled) {
        const float thresholdDb = float(profile.micCompressorThresholdDb);
        const float ratio = std::max(1.0f, float(profile.micCompressorRatio));
        const float envDb = linearToDb(peak);
        float targetGain = 1.0f;
        if (envDb > thresholdDb)
            targetGain = dbToLinear((thresholdDb + (envDb - thresholdDb) / ratio) - envDb);
        const float c = coeff(targetGain < m_compGain ? 5.0f : 120.0f);
        m_compGain += (targetGain - m_compGain) * c;
        firstGain *= m_compGain;
    } else {
        m_compGain += (1.0f - m_compGain) * coeff(30.0f);
    }
    m_compEnv = peak;

    const float gain = firstGain * dbToLinear(float(profile.micGainDb));
    m_lastGain = gain;
    if (std::abs(gain - 1.0f) > 1e-5f) {
        for (int i = 0; i < frames * 2; ++i)
            stereo[i] = std::clamp(stereo[i] * gain, -4.0f, 4.0f);
    }
}

} // namespace nb
