// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream/StreamSupport.h"

#include "config/BitratePlanner.h"

#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

namespace nb {
namespace StreamSupport {
namespace {

bool cpuPresetValid(const QString &name)
{
    static const QStringList names{
        QStringLiteral("ultrafast"), QStringLiteral("superfast"), QStringLiteral("veryfast"),
        QStringLiteral("faster"), QStringLiteral("fast"), QStringLiteral("medium"),
        QStringLiteral("slow"), QStringLiteral("slower"), QStringLiteral("veryslow"),
        QStringLiteral("placebo")};
    return names.contains(name.toLower());
}

bool nvencPresetValid(const QString &name)
{
    static const QRegularExpression re(QStringLiteral("^p[1-7]$"));
    return re.match(name.toLower()).hasMatch();
}

bool streamCodecAvailable(const HardwareCaps &caps, Codec codec, EncoderPreference pref,
                          bool *hardware)
{
    // Only encoders implemented by the encoding pipeline count. VA-API is
    // probe-only and must never satisfy a hardware-encoding requirement.
    const bool hw = caps.usableHardware(codec);
    const bool sw = caps.softwareAvailable(codec);
    if (hardware)
        *hardware = hw && pref != EncoderPreference::Software;
    if (pref == EncoderPreference::Software)
        return sw;
    if (pref == EncoderPreference::Hardware)
        return hw;
    return hw || sw;
}

} // namespace

QString serverUrlFor(const StreamSettings &s)
{
    if (const StreamDestination *d = activeStreamDestination(s)) {
        if (!d->serverUrl.trimmed().isEmpty())
            return d->serverUrl.trimmed();
        if (d->provider == StreamProvider::Custom)
            return {};
        return streamProviderUrl(d->provider);
    }
    if (!s.serverUrl.trimmed().isEmpty())
        return s.serverUrl.trimmed();
    return streamProviderUrl(s.provider);
}

bool isRtmpUrl(const QString &url, bool *secure)
{
    const QString trimmed = url.trimmed();
    const bool tls = trimmed.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive);
    const bool plain = trimmed.startsWith(QStringLiteral("rtmp://"), Qt::CaseInsensitive);
    if (secure)
        *secure = tls;
    if (!tls && !plain)
        return false;
    const QUrl parsed(trimmed, QUrl::StrictMode);
    if (!parsed.isValid() || parsed.host().isEmpty())
        return false;
    return true;
}

QString redactServerUrl(const QString &url)
{
    const QUrl parsed(url.trimmed());
    if (!parsed.isValid() || parsed.scheme().isEmpty() || parsed.host().isEmpty())
        return url.trimmed().isEmpty() ? QString() : QStringLiteral("<redacted-url>");
    QString out = parsed.scheme().toLower() + QStringLiteral("://") + parsed.host();
    if (parsed.port() > 0)
        out += QLatin1Char(':') + QString::number(parsed.port());
    return out;
}

int audioKbps(const AudioProfile &a)
{
    return std::clamp(a.audioBitrateKbps, 64, 512);
}

int providerMaxFor(const StreamSettings &s)
{
    const StreamDestination *d = activeStreamDestination(s);
    return providerMaxKbps(d ? d->provider : s.provider);
}

int autoBitrateMinFor(const StreamSettings &s)
{
    return std::clamp(s.autoBitrateMinKbps, 500, 200000);
}

int autoBitrateMaxFor(const StreamSettings &s)
{
    const int destMax = std::max(500, providerMaxFor(s));
    int maxK = destMax;
    if (s.autoBitrateMaxKbps > 0)
        maxK = std::min(maxK, s.autoBitrateMaxKbps);
    return std::max(maxK, autoBitrateMinFor(s));
}

int targetKbpsFor(const AppSettings &s)
{
    const VideoSettings &v = s.streamingVideo;
    if (v.mode == BitrateMode::Auto) {
        const int base = BitratePlanner::autoBitrateKbps(v);
        const int minK = autoBitrateMinFor(s.stream);
        int maxK = autoBitrateMaxFor(s.stream);
        if (s.stream.autoBitrateMaxKbps > 0 && s.stream.autoBitrateMaxKbps < minK)
            maxK = minK;
        return std::clamp(base, minK, std::max(minK, maxK));
    }
    return std::max(0, v.bitrateKbps);
}

bool validateStreamVideo(const VideoSettings &v, const StreamDestination *destination,
                         const HardwareCaps &caps, const StreamSettings &stream,
                         bool checkBitrate, QString *error, QStringList *warnings)
{
    auto bad = [error](const QString &m) {
        if (error)
            *error = m;
        return false;
    };
    auto warn = [warnings](const QString &m) {
        if (warnings)
            *warnings << m;
    };
    if (v.width < 320 || v.height < 240 || v.width > 7680 || v.height > 4320)
        return bad(QStringLiteral("Streaming resolution must be between 320x240 and 7680x4320."));
    if ((v.width & 1) || (v.height & 1))
        return bad(QStringLiteral("Streaming width and height must be even numbers."));
    if (v.fps < 1 || v.fps > 240)
        return bad(QStringLiteral("Streaming frame rate must be between 1 and 240 FPS."));
    if (v.keyframeSeconds < 1 || v.keyframeSeconds > 10)
        return bad(QStringLiteral("Keyframe interval must be between 1 and 10 seconds."));

    const StreamProvider provider = destination ? destination->provider : stream.provider;
    const bool isCustom = provider == StreamProvider::Custom;
    bool hw = false;
    if (!streamCodecAvailable(caps, v.codec, v.encoder, &hw)) {
        if (v.encoder == EncoderPreference::Hardware)
            return bad(v.codec == Codec::HEVC
                           ? QStringLiteral("Hardware HEVC encoding is not available on this machine. Choose automatic or software encoding.")
                           : QStringLiteral("Hardware H.264 encoding is not available on this machine. Choose automatic or software encoding."));
        if (v.encoder == EncoderPreference::Software)
            return bad(v.codec == Codec::HEVC
                           ? QStringLiteral("The x265 software encoder is not available in this FFmpeg build.")
                           : QStringLiteral("The x264 software encoder is not available in this FFmpeg build."));
        return bad(QStringLiteral("No H.264 or HEVC encoder is available on this machine."));
    }

    if (v.codec == Codec::HEVC) {
        if (!destination || !destination->supportsHevc) {
            return bad(QStringLiteral("HEVC streaming is not supported by this destination. "
                                      "YouTube and Twitch RTMP ingest expect H.264. Select H.264, "
                                      "or enable Enhanced RTMP HEVC for a custom server that supports it."));
        }
        if (!isCustom)
            return bad(QStringLiteral("HEVC is only available for custom destinations that enable Enhanced RTMP HEVC."));
    }
    if (v.tenBit) {
        if (v.codec != Codec::HEVC)
            return bad(QStringLiteral("10-bit streaming needs HEVC. Select H.264 for 8-bit streaming."));
        if (!destination || !destination->supportsHevc)
            return bad(QStringLiteral("10-bit HEVC streaming needs a destination with Enhanced RTMP HEVC support."));
        const bool tenBitOk = hw ? caps.tenBitAvailable(Codec::HEVC)
                                 : caps.softwareTenBitAvailable(Codec::HEVC);
        if (!tenBitOk)
            return bad(QStringLiteral("No 10-bit HEVC encoder is available for the selected encoder choice."));
    }

    const QString chosenFormat = v.colorFormat.trimmed().toLower();
    if (!chosenFormat.isEmpty()) {
        const bool tenFmt = chosenFormat == QStringLiteral("p010le")
                            || chosenFormat == QStringLiteral("yuv420p10le");
        if (chosenFormat != QStringLiteral("yuv420p") && !tenFmt)
            return bad(QStringLiteral("Unsupported colour format: %1. Use yuv420p, p010le or yuv420p10le.").arg(v.colorFormat));
        if (tenFmt && !v.tenBit)
            return bad(QStringLiteral("Colour format %1 is 10-bit. Enable 10-bit colour or use yuv420p.").arg(v.colorFormat));
        if (tenFmt && hw && chosenFormat != QStringLiteral("p010le"))
            return bad(QStringLiteral("NVENC needs p010le for 10-bit streaming, not %1.").arg(v.colorFormat));
        if (tenFmt && !hw && chosenFormat != QStringLiteral("yuv420p10le"))
            return bad(QStringLiteral("Software HEVC needs yuv420p10le for 10-bit streaming, not %1.").arg(v.colorFormat));
    }

    if (v.codec == Codec::H264 && (v.width > 4096 || v.height > 2304))
        return bad(QStringLiteral("H.264 streaming supports up to 4096x2304. Use 3840x2160 or lower, or HEVC on a supported destination."));
    if (v.width >= 3840 && v.height >= 2160 && v.fps > 60) {
        if (!hw || !caps.nvencHevc4k120)
            return bad(QStringLiteral("Streaming above 4K 60 FPS needs NVENC HEVC 4K120 support on this machine."));
        if (v.codec != Codec::HEVC)
            return bad(QStringLiteral("4K above 60 FPS streaming needs HEVC."));
    }
    if (v.width >= 3840 && v.height >= 2160 && v.fps > 60 && v.codec == Codec::H264)
        return bad(QStringLiteral("H.264 does not support 4K above 60 FPS here."));

    const QString preset = v.encoderPreset.trimmed();
    if (!preset.isEmpty()) {
        if (hw && !nvencPresetValid(preset))
            return bad(QStringLiteral("Encoder preset %1 is not an NVENC preset (p1-p7). Use p1-p7 or leave automatic.").arg(preset));
        if (!hw && !cpuPresetValid(preset))
            return bad(QStringLiteral("Encoder preset %1 is not a CPU (x264/x265) preset. Use ultrafast..placebo or leave automatic.").arg(preset));
    }

    if (checkBitrate) {
        const int destMax = std::max(500, providerMaxKbps(provider));
        auto checkRange = [&](int kbps, const QString &label) {
            if (kbps < 500 || kbps > destMax)
                return bad(QStringLiteral("%1 must be between 500 and %2 kbit/s for %3.")
                               .arg(label)
                               .arg(destMax)
                               .arg(destination ? destination->name : streamProviderName(provider)));
            return true;
        };
        if (v.mode == BitrateMode::Quality)
            return bad(QStringLiteral("Quality-based rate control is for recordings. Streaming supports automatic, constant or variable bitrate."));
        if (v.mode == BitrateMode::Cbr || v.mode == BitrateMode::Manual || v.mode == BitrateMode::Vbr) {
            if (v.mode == BitrateMode::Vbr)
                warn(QStringLiteral("Most RTMP services (YouTube, Twitch) expect CBR. VBR peaks can exceed your upload budget."));
            if (!checkRange(v.bitrateKbps, QStringLiteral("Streaming bitrate")))
                return false;
            if (v.mode != BitrateMode::Cbr) {
                if (v.minBitrateKbps > 0) {
                    if (v.minBitrateKbps > v.bitrateKbps)
                        return bad(QStringLiteral("Minimum bitrate (%1 kbit/s) cannot be above the target (%2 kbit/s).")
                                       .arg(v.minBitrateKbps).arg(v.bitrateKbps));
                    if (!checkRange(v.minBitrateKbps, QStringLiteral("Minimum bitrate")))
                        return false;
                }
                const int maxBr = v.maxBitrateKbps > 0 ? v.maxBitrateKbps : v.bitrateKbps * 3 / 2;
                if (maxBr > destMax) {
                    return bad(QStringLiteral("Maximum bitrate %1 kbit/s exceeds the %2 limit of %3 kbit/s.")
                                   .arg(maxBr).arg(destination ? destination->name : streamProviderName(provider))
                                   .arg(destMax));
                }
                if (v.maxBitrateKbps > 0 && v.maxBitrateKbps < v.bitrateKbps)
                    return bad(QStringLiteral("Maximum bitrate cannot be below the target bitrate."));
            }
        } else if (v.mode == BitrateMode::Auto) {
            const int minK = autoBitrateMinFor(stream);
            if (minK > destMax)
                return bad(QStringLiteral("Automatic bitrate minimum (%1 kbit/s) is above the %2 limit of %3 kbit/s.")
                               .arg(minK).arg(destination ? destination->name : streamProviderName(provider)).arg(destMax));
            if (stream.autoBitrateMaxKbps > 0 && stream.autoBitrateMaxKbps < minK)
                return bad(QStringLiteral("Automatic bitrate maximum must be at least the minimum (%1 kbit/s).").arg(minK));
            const int maxK = stream.autoBitrateMaxKbps > 0
                                 ? std::min(destMax, stream.autoBitrateMaxKbps) : destMax;
            if (maxK < minK)
                return bad(QStringLiteral("Automatic bitrate maximum must be at least the minimum (%1 kbit/s).").arg(minK));
            warn(QStringLiteral("Automatic bitrate adapts to measured network backpressure and upload health within %1-%2 kbit/s.")
                     .arg(minK).arg(maxK));
        }
    }
    return true;
}

bool validateStream(const AppSettings &s, const HardwareCaps &caps, bool requireKey,
                    QString *error, QStringList *warnings)
{
    auto bad = [error](const QString &m) {
        if (error)
            *error = m;
        return false;
    };
    const StreamDestination *dest = activeStreamDestination(s.stream);
    const QString url = serverUrlFor(s.stream);
    if (url.isEmpty())
        return bad(QStringLiteral("No streaming server is configured. Select a server or enter a custom RTMP/RTMPS URL."));
    if (!isRtmpUrl(url))
        return bad(QStringLiteral("The streaming server URL must start with rtmp:// or rtmps:// and include a host."));
    if (dest && dest->provider == StreamProvider::Custom && dest->serverUrl.trimmed().isEmpty())
        return bad(QStringLiteral("Custom destinations need a server URL."));
    if (requireKey && s.stream.streamKey.trimmed().isEmpty())
        return bad(QStringLiteral("No stream key is configured for the active destination."));
    if (s.stream.streamKey.contains(QRegularExpression(QStringLiteral("\\s"))))
        return bad(QStringLiteral("The stream key contains whitespace. Paste the key from the provider again."));

    QString audioError;
    if (!validateAudioQuality(s.streamingAudio, false, &audioError))
        return bad(QStringLiteral("Streaming audio: %1").arg(audioError));

    if (!validateStreamVideo(s.streamingVideo, dest, caps, s.stream, true, error, warnings))
        return false;
    if (!isRtmpUrl(url, nullptr))
        return bad(QStringLiteral("Invalid streaming server URL."));
    return true;
}

QString classifyError(const QString &message)
{
    const QString m = message.toLower();
    auto has = [&m](const QString &needle) { return m.contains(needle); };
    if (has(QStringLiteral("401")) || has(QStringLiteral("403")) || has(QStringLiteral("unauthorized"))
        || has(QStringLiteral("forbidden")) || has(QStringLiteral("invalid stream key"))
        || has(QStringLiteral("authentication")))
        return QStringLiteral("authentication");
    if (has(QStringLiteral("encoder")) || has(QStringLiteral("nvenc")) || has(QStringLiteral("could not be opened"))
        || has(QStringLiteral("not available in this ffmpeg")) || has(QStringLiteral("x264"))
        || has(QStringLiteral("x265")) || has(QStringLiteral("cannot allocate")))
        return QStringLiteral("encoder");
    if (has(QStringLiteral("capture source")) || has(QStringLiteral("stream key"))
        || has(QStringLiteral("not supported")) || has(QStringLiteral("needs ")) || has(QStringLiteral("must "))
        || has(QStringLiteral("choose ")) || has(QStringLiteral("exceeds")) || has(QStringLiteral("not configured"))
        || has(QStringLiteral("configured")) || has(QStringLiteral("does not support"))
        || has(QStringLiteral("select h.264")) || has(QStringLiteral("keyframe interval"))
        || has(QStringLiteral("bitrate")) || has(QStringLiteral("resolution"))
        || has(QStringLiteral("frame rate")) || has(QStringLiteral("colour format"))
        || has(QStringLiteral("invalid")))
        return QStringLiteral("configuration");
    if (has(QStringLiteral("timed out")) || has(QStringLiteral("timeout")) || has(QStringLiteral("connection refused"))
        || has(QStringLiteral("connection reset")) || has(QStringLiteral("broken pipe")) || has(QStringLiteral("unreachable"))
        || has(QStringLiteral("server error")) || has(QStringLiteral("cannot connect")) || has(QStringLiteral("input/output error"))
        || has(QStringLiteral("i/o error")) || has(QStringLiteral("network")) || has(QStringLiteral("tls"))
        || has(QStringLiteral("rtmp")) || has(QStringLiteral("socket")))
        return QStringLiteral("network");
    return QStringLiteral("unknown");
}

bool retryableError(const QString &kind)
{
    return kind == QLatin1String("network") || kind == QLatin1String("unknown");
}

} // namespace StreamSupport

void AdaptiveBitrate::reset(int targetKbps, int minKbps, int maxKbps)
{
    m_minKbps = std::max(300, minKbps);
    m_maxKbps = std::max(m_minKbps, maxKbps);
    m_targetKbps = std::clamp(targetKbps, m_minKbps, m_maxKbps);
    m_lastChangeMs = -1;
    m_bad = 0;
    m_good = 0;
    m_warmup = 0;
}

AdaptiveBitrate::Decision AdaptiveBitrate::addSample(const Sample &sample, qint64 nowMs)
{
    Decision d;
    d.targetKbps = m_targetKbps;
    ++m_warmup;
    const int target = std::max(1, m_targetKbps);
    const double latencyLimit = std::max(60.0, sample.frameIntervalMs * 2.5);
    const double bitrate = sample.targetKbps > 0 ? sample.targetKbps : target;
    const bool lowUpload = sample.encoderAtTarget && sample.uploadKbps > 0.0
                           && sample.uploadKbps < bitrate * 0.72;
    const bool highLatency = sample.writeMs > latencyLimit;
    const bool unstable = sample.stability < 55.0;
    const bool dropped = sample.networkDropsDelta > 0;
    const bool bad = dropped || highLatency || unstable || lowUpload;
    if (bad) {
        ++m_bad;
        m_good = 0;
    } else {
        ++m_good;
        m_bad = 0;
    }

    // Give a new stream several seconds to settle, and never flap faster than
    // every few seconds. Stable connections are left alone.
    if (m_warmup < 4 && m_lastChangeMs < 0)
        return d;
    const double healthyRatio = sample.uploadKbps / double(bitrate);
    const bool capacityHeadroom = sample.uploadKbps > 0.0 && healthyRatio >= 1.10;
    // Probe a little headroom back after a long stable period even when CBR
    // keeps the sent rate near the target. The cooldown prevents flapping.
    const bool longStable = m_good >= 30;
    const bool goodToRaise = !bad && (capacityHeadroom || longStable)
                             && sample.writeMs < std::min(80.0, latencyLimit * 0.6)
                             && sample.stability >= 85.0;
    if (bad && m_bad >= 3 && (m_lastChangeMs < 0 || nowMs - m_lastChangeMs >= 6000)) {
        int next = target - std::max(300, target / 10);
        next = std::clamp(next, m_minKbps, m_maxKbps);
        if (next < m_targetKbps) {
            m_targetKbps = next;
            m_lastChangeMs = nowMs;
            m_bad = 0;
            m_good = 0;
            d.targetKbps = next;
            d.changed = true;
            d.reason = dropped ? QStringLiteral("network drops")
                               : highLatency ? QStringLiteral("upload backpressure")
                                             : unstable ? QStringLiteral("unstable connection")
                                                        : QStringLiteral("measured upload below target");
            return d;
        }
    }
    if (goodToRaise && m_good >= 12 && (m_lastChangeMs < 0 || nowMs - m_lastChangeMs >= 15000)) {
        int next = target + std::max(250, target / 12);
        next = std::clamp(next, m_minKbps, m_maxKbps);
        if (next > m_targetKbps) {
            m_targetKbps = next;
            m_lastChangeMs = nowMs;
            m_good = 0;
            m_bad = 0;
            d.targetKbps = next;
            d.changed = true;
            d.reason = QStringLiteral("stable connection with upload headroom");
        }
    }
    return d;
}

} // namespace nb
