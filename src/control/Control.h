// SPDX-License-Identifier: GPL-3.0-or-later
// Application Control API. The MCP server and any future automation talk to
// this layer; it calls the same AppController, MediaSession and AudioEngine as
// the QML user interface. No recording, streaming or audio logic lives here.
#pragma once

#include "config/Config.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QStringList>

namespace nb {

class AppController;

class Control : public QObject {
    Q_OBJECT
public:
    enum class Permission { ReadOnly = 0, Controlled = 1, Full = 2 };

    struct Tool {
        QString name;
        QString description;
        Permission minimum = Permission::ReadOnly;
        bool destructive = false;
        QJsonObject inputSchema;
        QJsonObject outputSchema;
    };

    struct Result {
        bool ok = false;
        QJsonObject data;
        QString code;
        QString message;
    };

    struct Resource {
        QString uri;
        QString name;
        QString description;
        QString mimeType = QStringLiteral("application/json");
    };

    struct Prompt {
        QString name;
        QString title;
        QString description;
        QJsonArray arguments;
    };

    struct ApprovalResult {
        bool ok = false;
        QString code;
        QString message;
    };

    explicit Control(AppController *app, QObject *parent = nullptr);

    AppController *app() const { return m_app; }

    void setPermission(Permission p) { m_permission = p; }
    Permission permission() const { return m_permission; }
    void setTrusted(bool trusted) { m_trusted = trusted; }
    bool trusted() const { return m_trusted; }
    void setClientInfo(const QString &name, const QString &version);

    QList<Tool> tools() const;
    Result invoke(const QString &name, const QJsonObject &args);

    QList<Resource> resources() const;
    QJsonObject readResource(const QString &uri) const;

    QList<Prompt> prompts() const;
    QJsonObject promptMessages(const QString &name, const QJsonObject &args,
                               QString *error = nullptr) const;

    // Shared schema validation used for tool inputs and tests. Supports the
    // JSON Schema subset Nebula publishes: type, enum, required, properties,
    // additionalProperties, items, minimum/maximum, length and array limits.
    static bool validateSchema(const QJsonObject &schema, const QJsonValue &value,
                               QString *error, const QString &path = QString());
    static QString resourceTopic(const QString &uri);
    QStringList topicsForTool(const QString &name, const QJsonObject &args) const;

    // Notes about what this build can and cannot do. Shown once per session.
    QString instructions() const;

    // Removes stream keys and RTMP URLs from text that leaves the engine.
    QString sanitizeText(const QString &text) const;

signals:
    void changed();
    // Topics whose resources changed, so MCP subscriptions only notify
    // clients about affected resources.
    void resourcesChanged(const QStringList &topics);

private:
    friend class ControlTools;
    Result ok(const QJsonObject &data) const;
    Result fail(const QString &code, const QString &message) const;
    // Asks the trusted desktop approval bridge for explicit user consent to a
    // sensitive recording operation. Headless MCP without an available bridge
    // refuses the operation; only an explicit --trusted startup flag bypasses
    // the interactive prompt for local automation.
    ApprovalResult requireSensitiveApproval(const QString &action,
                                            const QJsonObject &details) const;

    bool allows(const Tool &tool) const;
    bool needsConfirmation(const Tool &tool, const QJsonObject &args) const;
    bool m_inToolInvoke = false;

    QJsonObject videoJson(const VideoSettings &v) const;
    QJsonObject audioJson(const AudioProfile &a, bool recording) const;
    QJsonObject sourceJson(const SourceSettings &s) const;
    QJsonObject streamJson() const;
    QJsonObject streamStatusJson() const;
    QJsonObject recordingStatusJson() const;
    QJsonObject recordingSettingsJson() const;
    QJsonObject recordingErrorsJson() const;
    QJsonObject outputStatusJson() const;
    QJsonObject outputStatisticsJson() const;
    QJsonObject outputErrorsJson() const;
    QJsonObject resourceUsageJson() const;
    QJsonObject encoderStatusJson() const;
    QJsonObject outputProfilesJson() const;
    QJsonObject outputDiagnosticsJson() const;
    QJsonObject outputRecordingResourceJson() const;
    QJsonObject outputStreamingResourceJson() const;
    bool applyCombinedProfileByName(const QString &name, QString *error);
    QJsonObject streamStatisticsJson() const;
    QJsonObject streamNetworkJson() const;
    QJsonObject streamErrorsJson() const;
    QJsonObject streamDestinationsJson() const;
    QJsonObject streamAudioJson() const;
    QJsonObject streamCapabilitiesJson() const;
    QJsonObject vrJson() const;
    QJsonObject settingsJson() const;
    QJsonObject statusJson() const;
    QJsonObject systemJson() const;
    QJsonObject diagnosticsJson() const;
    QJsonObject errorsJson(int limit) const;
    QJsonArray appsJson() const;
    QJsonObject mixJson(const AudioProfile &a) const;

    bool applyVideoPatch(VideoSettings &v, const QJsonObject &patch, QString *error) const;
    bool validateVideo(const VideoSettings &v, QString *error) const;
    bool resolveApp(const QString &app, const QString &node, QVector<int> *rows, QString *error) const;
    bool resolveMic(const QString &value, QString *node, QString *label, QString *error) const;
    bool resolveSink(const QString &value, QString *node, QString *label, QString *error) const;
    QString resolveRecordingPath(const QString &value, QString *error) const;
    QString kindName(CaptureKind k) const;
    bool kindFromName(const QString &name, CaptureKind *kind) const;

    // Profiles and scenes.
    void loadStore();
    bool saveStore(QString *error);
    QJsonArray userProfiles() const;
    QJsonObject userProfile(const QString &name) const;
    QJsonArray builtinProfiles() const;
    AppSettings builtinSettings(const QString &name, const AppSettings &base) const;
    QJsonObject profileEntry(const QString &name, bool builtin, const QString &description) const;
    bool activateProfile(const QString &name, QString *error);
    QJsonArray scenes() const;
    QJsonObject scene(const QString &name) const;
    bool putScene(const QJsonObject &scene, const QString &oldName, QString *error);
    bool removeScene(const QString &name, QString *error);
    bool activateScene(const QString &name, QString *error);
    void ensureStoreShape();

    AppController *m_app = nullptr;
    Permission m_permission = Permission::Controlled;
    bool m_trusted = false;
    QString m_clientName;
    QString m_clientVersion;
    QJsonObject m_store;
    QString m_storePath;
};

} // namespace nb
