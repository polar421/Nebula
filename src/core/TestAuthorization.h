// SPDX-License-Identifier: GPL-3.0-or-later
// Scoped authorization for Automated Testing Mode.
//
// The user (or a trusted host tool acting for the user) writes a short-lived
// JSON authorization file and passes its path in NEBULA_TEST_AUTHORIZATION.
// The file must be owned by the current user and have no group/other access.
// The authorization cannot be created or extended by the MCP server itself.
// Production recordings, production credentials and public broadcasts are
// never authorized by this mode.
#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>

namespace nb {

struct TestAuthorization {
    bool valid = false;
    QString error;
    QString sessionId;
    QString projectDir;
    QDateTime expiresAt;
    QStringList operations;
    QStringList tempDirs;
    QStringList destinations;
    bool allowBuild = false;
    bool allowRestart = false;
    bool allowAutoFix = false;
    bool allowGit = false;
    bool allowCodeEdits = false;

    static TestAuthorization fromEnvironment();
    bool active() const;
    bool allowsOperation(const QString &operation) const;
    bool allowsPath(const QString &path) const;
    QString summary() const;
};

bool isLoopbackRtmpUrl(const QString &url);
bool isInsideTempPath(const QString &path);

} // namespace nb
