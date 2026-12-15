// SPDX-License-Identifier: GPL-3.0-or-later
// PipeWire screen capture consumer.
//
// Memory strategy: this build asks the compositor for shared-memory buffers
// (SPA_DATA_MemFd / MemPtr) by replying with a Buffers param in the format
// negotiation. That gives correct pixels for every compositor and format, at
// the cost of one GPU->CPU copy done by the compositor. DMA-BUF import straight
// into NVENC needs CUDA/EGL interop (cuda.h + nv-codec-headers) and is listed as
// future work in docs/ARCHITECTURE.md; it is not claimed to work here.
#pragma once

#include "capture/Frame.h"

#include <QString>

#include <functional>

namespace nb {

class PipeWireVideo {
public:
    using FrameCallback = std::function<void(const FramePtr &)>;
    using ErrorCallback = std::function<void(const QString &)>;
    using InfoCallback = std::function<void(const QString &)>;

    PipeWireVideo();
    ~PipeWireVideo();

    // nodeId from the portal, or any PipeWire video node id for "custom source".
    // serial is the portal's pipewire-serial (object.serial); 0 when unknown.
    // pipewireFd is the fd from OpenPipeWireRemote(), or -1 for the default daemon.
    bool start(uint32_t nodeId, quint64 serial, int pipewireFd, int requestedFps,
               FrameCallback onFrame, ErrorCallback onError, InfoCallback onInfo, QString *error);

    void stop();
    bool running() const;
    QSize negotiatedSize() const;
    QString negotiatedDescription() const;

private:
    struct Impl;
    Impl *d = nullptr;
};

} // namespace nb
