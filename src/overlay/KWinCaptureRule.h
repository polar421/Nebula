// SPDX-License-Identifier: GPL-3.0-or-later
// Uses KWin's supported scripting API to set excludeFromCapture on the layer
// shell surface. A window rule cannot match a layer surface: it has no caption,
// and matching only the application class would exclude the main window too.
#pragma once

#include <QString>

namespace nb {

class KWinCaptureRule {
public:
    static bool supported();
    static bool setEnabled(bool enabled, QString *error = nullptr);
    static QString statusText(bool enabled = true);
    static void refresh(bool enabled);
    // Unload the helper script and remove its file when the application quits.
    static void cleanup();
};

} // namespace nb
