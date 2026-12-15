// SPDX-License-Identifier: GPL-3.0-or-later
// Command line diagnostics: --self-test records the built-in test pattern with
// the real encoder pipeline and verifies the file. --probe prints capabilities.
#pragma once

#include <QString>

namespace nb {

int runSelfTest(const QString &outputDir, int seconds);
int runCapabilityProbe();
int runCrashWriter(const QString &outputDir, int seconds);
int runRecovery(const QString &dir);

} // namespace nb
