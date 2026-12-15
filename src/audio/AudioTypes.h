// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace nb {

struct AudioNodeInfo {
    uint id = 0;
    QString nodeName;
    QString sinkName; // final sink this stream reaches, through effect chains
    QString appName;
    QString appId;    // application.id / process binary fallback
    QString icon;     // icon name when PipeWire provides one
    int processId = 0;
    QString label;
    QString mediaClass;
    QString mediaName;
    int sampleRate = 48000;
    int channels = 2;
    bool isVirtual = false;
    bool running = true;

    bool isSink() const { return mediaClass == QStringLiteral("Audio/Sink"); }
    bool isSource() const { return mediaClass == QStringLiteral("Audio/Source"); }
    bool isAppStream() const { return mediaClass == QStringLiteral("Stream/Output/Audio"); }
    bool isMonitor() const { return nodeName.contains(QStringLiteral("monitor")); }
    bool connected() const { return running; }

    QString displayName() const
    {
        if (!label.isEmpty())
            return label;
        if (!appName.isEmpty())
            return appName;
        return nodeName;
    }
};

} // namespace nb
