// SPDX-License-Identifier: GPL-3.0-or-later
// Nebula - streaming validation, error classification and adaptive bitrate.
#pragma once

#include "config/Config.h"
#include "encode/HardwareCaps.h"

#include <QString>
#include <QStringList>
#include <cstdint>

namespace nb {

namespace StreamSupport {

QString serverUrlFor(const StreamSettings &s);
QString redactServerUrl(const QString &url);
bool isRtmpUrl(const QString &url, bool *secure = nullptr);
int audioKbps(const AudioProfile &a);
int providerMaxFor(const StreamSettings &s);
int autoBitrateMinFor(const StreamSettings &s);
int autoBitrateMaxFor(const StreamSettings &s);
int targetKbpsFor(const AppSettings &s);

// Validates the complete streaming video profile against the selected
// destination and hardware. It never adjusts values: callers either accept the
// unchanged settings or show the error.
bool validateStreamVideo(const VideoSettings &v, const StreamDestination *destination,
                         const HardwareCaps &caps, const StreamSettings &stream,
                         bool checkBitrate, QString *error, QStringList *warnings = nullptr);

bool validateStream(const AppSettings &s, const HardwareCaps &caps, bool requireKey,
                    QString *error, QStringList *warnings = nullptr);

// Returns one of: network, authentication, encoder, configuration, unknown.
QString classifyError(const QString &message);
bool retryableError(const QString &kind);

} // namespace StreamSupport

// Pure adaptive bitrate controller. It reacts to network backpressure, write
// latency, jitter and dropped packets, not to GPU load or random values.
class AdaptiveBitrate {
public:
    struct Sample {
        double uploadKbps = 0.0;
        double targetKbps = 0.0;
        double writeMs = 0.0;
        double stability = 100.0; // 0..100
        int networkDropsDelta = 0;
        int encoderLagDelta = 0;
        double frameIntervalMs = 16.7;
        // False when the encoder is producing well below the target (for
        // example a mostly static test pattern). Low sent bitrate alone is then
        // not evidence that the network is saturated.
        bool encoderAtTarget = true;
    };
    struct Decision {
        int targetKbps = 0;
        bool changed = false;
        QString reason;
    };

    void reset(int targetKbps, int minKbps, int maxKbps);
    Decision addSample(const Sample &sample, qint64 nowMs);
    int targetKbps() const { return m_targetKbps; }
    int minKbps() const { return m_minKbps; }
    int maxKbps() const { return m_maxKbps; }
    int consecutiveBad() const { return m_bad; }
    int consecutiveGood() const { return m_good; }

private:
    int m_targetKbps = 6000;
    int m_minKbps = 1000;
    int m_maxKbps = 8500;
    qint64 m_lastChangeMs = -1;
    int m_bad = 0;
    int m_good = 0;
    int m_warmup = 0;
};

} // namespace nb
