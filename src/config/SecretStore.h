// SPDX-License-Identifier: GPL-3.0-or-later
// Nebula - keyring backed storage for streaming credentials.
#pragma once

#include <QString>

namespace nb {

// Uses the Secret Service via the `secret-tool` command line client so Nebula
// does not need to link libsecret. When the tool or the daemon is unavailable
// callers fall back to a 0600 settings file.
class SecretStore {
public:
    static bool available();
    static QString accountFor(const QString &configPath, const QString &destinationId);
    static bool store(const QString &account, const QString &secret, QString *error = nullptr);
    static QString lookup(const QString &account, QString *error = nullptr);
    static bool clear(const QString &account, QString *error = nullptr);
};

} // namespace nb
