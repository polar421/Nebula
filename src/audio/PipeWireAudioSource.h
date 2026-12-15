// SPDX-License-Identifier: GPL-3.0-or-later
// Captures one audio node (microphone, sink monitor or application stream) as
// 48 kHz stereo float samples.
#pragma once

#include <QString>

#include <cstdint>
#include <functional>

namespace nb {

class PipeWireAudioSource {
public:
    // interleaved stereo, 48 kHz
    using SamplesCallback = std::function<void(const float *stereo, int frames)>;
    using ErrorCallback = std::function<void(const QString &)>;

    PipeWireAudioSource();
    ~PipeWireAudioSource();

    // captureSink: true to capture what an Audio/Sink plays (desktop audio),
    // false to capture a source (microphone) or an application stream node.
    bool start(uint32_t targetNode, const QString &targetName, bool captureSink,
               SamplesCallback onSamples, ErrorCallback onError, QString *error);
    void stop();
    bool running() const;
    QString name() const;

private:
    struct Impl;
    Impl *d = nullptr;
};

} // namespace nb
