// SPDX-License-Identifier: GPL-3.0-or-later
// Audio routing core.
//
// Every PipeWire source (microphone, sink monitor, application stream) is
// captured once into its own ring. One mixer thread sums the sources on a single
// 48 kHz clock into four stereo buses per profile (recording / streaming), using
// that profile's own volumes and include/exclude rules. Recording can split the
// mix into up to four tracks. Both profiles therefore read independent mixes from
// one capture, and every track advances with the wall clock.
#pragma once

#include "audio/AudioTypes.h"
#include "audio/MicProcessor.h"
#include "config/Config.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QProcess>
#include <QVector>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace nb {

enum class AudioProfileKind { Recording = 0, Streaming = 1 };

// Deepest sink reachable from a node through output links, or 0 when none.
// isSink marks every node that is a sink; outputs maps a node to its linked
// input nodes. Effect chains (app -> virtual sink -> effect -> sink) are
// followed so the result is the sink where the audio is finally heard.
uint deepestSinkNode(uint start, const QHash<uint, bool> &isSink,
                     const QHash<uint, QVector<uint>> &outputs);

// One stereo float32 ring buffer. The mixer thread is the producer and one
// encoder thread is the consumer; only the mixer writes to the track buses.
class AudioBus {
public:
    explicit AudioBus(int capacityFrames = 48000 * 2);

    void push(const float *stereo, int frames, float gain);
    int available() const;
    // Copies min(frames, available) stereo frames; returns the count copied.
    int pop(float *dst, int frames);
    void clear();
    float level() const;
    void decayLevel();

private:
    mutable std::mutex m_mutex;
    std::vector<float> m_data;
    size_t m_capacity = 0;
    uint64_t m_read = 0;
    uint64_t m_write = 0;
    std::atomic<float> m_level{0.0f};
};

class AudioEngine : public QObject {
    Q_OBJECT
public:
    static constexpr int kSampleRate = 48000;
    static constexpr int kTracks = 4;

    explicit AudioEngine(QObject *parent = nullptr);
    ~AudioEngine() override;

    void setProfiles(const AudioProfile &recording, const AudioProfile &streaming);
    void start();
    void stop();
    bool running() const { return m_running; }

    void refreshNow();

    // Drop samples buffered before a session starts, so a recording never
    // begins with old pre-roll audio. Only this mix's track buses are cleared;
    // shared source buffers are kept so a running stream keeps its audio.
    void clear(AudioProfileKind kind);

    int read(AudioProfileKind kind, int track, float *dst, int frames);
    int available(AudioProfileKind kind, int track) const;
    float busLevel(AudioProfileKind kind, int track) const;
    float channelLevel(const QString &key) const;
    QVector<QString> channelKeys() const;

    QVector<AudioNodeInfo> sinks() const { return m_sinks; }
    QVector<AudioNodeInfo> sources() const { return m_sources; }
    QVector<AudioNodeInfo> apps() const { return m_apps; }
    AudioNodeInfo findSink(const QString &nodeName) const;
    AudioNodeInfo findSource(const QString &nodeName) const;
    QVector<AudioNodeInfo> allNodes() const;
    QString defaultSinkNode() const
    {
        std::lock_guard<std::mutex> lock(m_defaultMutex);
        return m_defaultSink;
    }
    QString defaultSourceNode() const
    {
        std::lock_guard<std::mutex> lock(m_defaultMutex);
        return m_defaultSource;
    }
    QString lastError() const { return m_lastError; }

    int capturedChannelCount() const;

signals:
    void nodesChanged();
    void errorOccurred(const QString &message);

private:
    struct Channel;
    void onNodes(const QVector<AudioNodeInfo> &nodes);
    void reconcile();
    void onChannelSamples(const std::shared_ptr<Channel> &channel, const float *stereo, int frames);
    void runMixer();
    void mixFrames(int frames);
    std::shared_ptr<const AudioProfile> profile(AudioProfileKind kind) const;
    void queryDefaults();
    static QString keyFor(const AudioNodeInfo &node, bool desktop);
    static AudioNodeInfo toNode(const QString &key);

    bool m_running = false;
    QString m_lastError;
    QVector<AudioNodeInfo> m_sinks;
    QVector<AudioNodeInfo> m_sources;
    QVector<AudioNodeInfo> m_apps;
    QString m_defaultSink;
    QString m_defaultSource;
    mutable std::mutex m_defaultMutex;

    std::map<QString, std::shared_ptr<Channel>> m_channels;
    mutable std::mutex m_channelsMutex;
    std::thread m_mixThread;
    std::atomic<bool> m_mixRunning{false};
    int64_t m_mixLastUs = 0;
    double m_mixCarry = 0.0;
    std::vector<float> m_mix[2][kTracks];
    std::vector<float> m_sourceMix;
    std::vector<float> m_micScratch;
    MicProcessor m_micProcessor[2];
    AudioBus m_buses[2][kTracks];
    AudioBus m_monitorBus;
    QProcess *m_monitorProcess = nullptr;
    QString m_monitorTarget;
    bool m_monitorWarned = false;

    mutable std::mutex m_profileMutex;
    std::shared_ptr<const AudioProfile> m_profiles[2];

    class Monitor;
    Monitor *m_monitor = nullptr;
};

} // namespace nb
