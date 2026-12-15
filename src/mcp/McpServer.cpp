// SPDX-License-Identifier: GPL-3.0-or-later
#include "mcp/McpServer.h"

#include "app/AppController.h"
#include "core/Core.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QSocketNotifier>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <unistd.h>

namespace nb {
namespace {

constexpr const char *kLatestProtocol = "2025-11-25";
const char *kSupportedProtocols[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};

bool supportedProtocol(const QString &version)
{
    for (const char *v : kSupportedProtocols) {
        if (version == QLatin1String(v))
            return true;
    }
    return false;
}

void writeAll(const QByteArray &data)
{
    const char *p = data.constData();
    qsizetype left = data.size();
    while (left > 0) {
        const ssize_t n = ::write(STDOUT_FILENO, p, size_t(left));
        if (n <= 0)
            return;
        p += n;
        left -= n;
    }
}

int levelRank(const QString &level)
{
    static const QStringList levels{"debug", "info", "notice", "warning", "error", "critical",
                                    "alert", "emergency"};
    const int i = levels.indexOf(level.toLower());
    return i < 0 ? 1 : i;
}

} // namespace

McpServer::McpServer(AppController *app, Control *control, QObject *parent)
    : QObject(parent)
    , m_app(app)
    , m_control(control)
{
    m_notifyTimer = new QTimer(this);
    m_notifyTimer->setSingleShot(true);
    m_notifyTimer->setInterval(150);
    connect(m_notifyTimer, &QTimer::timeout, this, [this]() {
        const QSet<QString> topics = m_pendingTopics;
        m_pendingTopics.clear();
        for (const QString &uri : std::as_const(m_subscriptions)) {
            if (!topics.isEmpty() && !topics.contains(Control::resourceTopic(uri)))
                continue;
            send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                             {QStringLiteral("method"), QStringLiteral("notifications/resources/updated")},
                             {QStringLiteral("params"), QJsonObject{{QStringLiteral("uri"), uri}}}});
        }
    });
    connect(m_control, &Control::resourcesChanged, this, [this](const QStringList &topics) {
        if (m_subscriptions.isEmpty())
            return;
        bool relevant = false;
        for (const QString &uri : std::as_const(m_subscriptions)) {
            if (topics.contains(Control::resourceTopic(uri))) {
                relevant = true;
                break;
            }
        }
        if (!relevant)
            return;
        for (const QString &topic : topics)
            m_pendingTopics.insert(topic);
        if (!m_notifyTimer->isActive())
            m_notifyTimer->start();
    });
    connect(m_app, &AppController::messageChanged, this, [this]() {
        if (!m_app->message().isEmpty())
            notifyMessage(m_app->messageKind(), m_control->sanitizeText(m_app->message()));
    });
}

McpServer::~McpServer()
{
    stop();
}

bool McpServer::start(QString *error)
{
    if (m_running)
        return true;
    m_stdin = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
    connect(m_stdin, &QSocketNotifier::activated, this, &McpServer::readStdin);
    m_running = true;
    m_control->setClientInfo(QStringLiteral("unknown"), QString());
    std::fprintf(stderr, "nebula mcp: stdio ready (protocol %s)\n", kLatestProtocol);
    std::fflush(stderr);
    Q_UNUSED(error);
    return true;
}

bool McpServer::startSocket(QLocalSocket *socket, QString *error)
{
    if (!socket) {
        if (error)
            *error = QStringLiteral("No engine socket supplied.");
        return false;
    }
    if (m_running)
        return true;
    m_socket = socket;
    m_running = true;
    m_control->setClientInfo(QStringLiteral("unknown"), QString());
    connect(m_socket, &QLocalSocket::readyRead, this, &McpServer::readSocket);
    connect(m_socket, &QLocalSocket::disconnected, this, [this]() {
        stop();
        emit clientClosed();
    });
    if (m_socket->bytesAvailable() > 0)
        readSocket();
    return true;
}

void McpServer::stop()
{
    if (!m_running)
        return;
    m_running = false;
    if (m_stdin) {
        m_stdin->setEnabled(false);
        m_stdin->deleteLater();
        m_stdin = nullptr;
    }
    if (m_socket) {
        disconnect(m_socket, nullptr, this, nullptr);
        m_socket = nullptr;
    }
    m_notifyTimer->stop();
    m_pendingTopics.clear();
}

void McpServer::readStdin()
{
    char buf[65536];
    const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
    if (n <= 0) {
        stop();
        emit clientClosed();
        return;
    }
    m_buffer.append(buf, int(n));
    processBuffer();
}

void McpServer::readSocket()
{
    if (!m_socket)
        return;
    m_buffer.append(m_socket->readAll());
    if (m_buffer.size() > 8 * 1024 * 1024) {
        stop();
        emit clientClosed();
        return;
    }
    processBuffer();
}

void McpServer::processBuffer()
{
    int start = 0;
    for (int i = 0; i < m_buffer.size(); ++i) {
        if (m_buffer.at(i) != '\n')
            continue;
        const QByteArray line = m_buffer.mid(start, i - start).trimmed();
        start = i + 1;
        if (!line.isEmpty())
            processLine(line);
    }
    m_buffer.remove(0, start);
}

void McpServer::send(const QJsonObject &message)
{
    if (!m_running)
        return;
    const QByteArray data = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
    if (m_socket) {
        if (m_socket->state() != QLocalSocket::ConnectedState)
            return;
        m_socket->write(data);
        m_socket->flush();
    } else {
        writeAll(data);
    }
}

void McpServer::sendResult(const QJsonValue &id, const QJsonObject &result)
{
    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), id},
                     {QStringLiteral("result"), result}});
}

void McpServer::sendError(const QJsonValue &id, int code, const QString &message,
                          const QJsonObject &data)
{
    QJsonObject error{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
    if (!data.isEmpty())
        error.insert(QStringLiteral("data"), data);
    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), id},
                     {QStringLiteral("error"), error}});
}

void McpServer::processLine(const QByteArray &line)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        sendError(QJsonValue(), -32700, QStringLiteral("Parse error: %1").arg(parseError.errorString()));
        return;
    }
    if (!doc.isObject()) {
        sendError(QJsonValue(), -32600, QStringLiteral("A JSON-RPC request must be one object. Batches are not part of MCP."));
        return;
    }
    handle(doc.object());
}

void McpServer::handle(const QJsonObject &request)
{
    const QJsonValue id = request.value(QStringLiteral("id"));
    const bool isNotification = !request.contains(QStringLiteral("id"));
    const QString method = request.value(QStringLiteral("method")).toString();
    if (request.value(QStringLiteral("jsonrpc")).toString() != QLatin1String("2.0")
        || method.isEmpty()) {
        if (!isNotification)
            sendError(id, -32600, QStringLiteral("Invalid JSON-RPC 2.0 request."));
        return;
    }
    if (isNotification) {
        if (method == QLatin1String("notifications/initialized")) {
            notifyMessage(QStringLiteral("info"),
                          QStringLiteral("Nebula MCP connected to %1.").arg(m_clientName));
        } else if (method == QLatin1String("notifications/cancelled")) {
            // Requests complete synchronously, so there is nothing to cancel.
        }
        return;
    }
    if (method == QLatin1String("initialize")) {
        handleInitialize(id, request.value(QStringLiteral("params")).toObject());
        return;
    }
    if (method == QLatin1String("ping")) {
        sendResult(id, QJsonObject());
        return;
    }
    if (!m_initialized) {
        sendError(id, -32002, QStringLiteral("Send initialize before any other request."));
        return;
    }
    const QJsonObject params = request.value(QStringLiteral("params")).toObject();
    if (method == QLatin1String("tools/list")) {
        QJsonArray tools;
        for (const Control::Tool &t : m_control->tools()) {
            QJsonObject o;
            o.insert(QStringLiteral("name"), t.name);
            o.insert(QStringLiteral("description"), t.description);
            o.insert(QStringLiteral("inputSchema"), t.inputSchema);
            if (!t.outputSchema.isEmpty())
                o.insert(QStringLiteral("outputSchema"), t.outputSchema);
            o.insert(QStringLiteral("annotations"), annotationsFor(t));
            o.insert(QStringLiteral("_meta"),
                     QJsonObject{{QStringLiteral("nebula/permission"),
                                  t.minimum == Control::Permission::ReadOnly ? QStringLiteral("read-only")
                                  : t.minimum == Control::Permission::Controlled ? QStringLiteral("controlled")
                                                                                 : QStringLiteral("full")}});
            tools.append(o);
        }
        sendResult(id, QJsonObject{{QStringLiteral("tools"), tools}});
        return;
    }
    if (method == QLatin1String("tools/call")) {
        handleToolsCall(id, params);
        return;
    }
    if (method == QLatin1String("resources/list")) {
        sendResult(id, resourceList());
        return;
    }
    if (method == QLatin1String("resources/templates/list")) {
        sendResult(id, QJsonObject{{QStringLiteral("resourceTemplates"), QJsonArray()}});
        return;
    }
    if (method == QLatin1String("resources/read")) {
        handleResourceRead(id, params);
        return;
    }
    if (method == QLatin1String("resources/subscribe")
        || method == QLatin1String("resources/unsubscribe")) {
        const QJsonValue uriValue = params.value(QStringLiteral("uri"));
        if (!uriValue.isString() || uriValue.toString().trimmed().isEmpty()) {
            sendError(id, -32602, QStringLiteral("uri must be a non-empty string."));
            return;
        }
        const QString uri = uriValue.toString();
        if (!knownResource(uri)) {
            sendError(id, -32002, QStringLiteral("Unknown resource URI: %1").arg(uri),
                      QJsonObject{{QStringLiteral("uri"), uri}});
            return;
        }
        if (method == QLatin1String("resources/subscribe")) {
            if (m_subscriptions.size() >= 64 && !m_subscriptions.contains(uri)) {
                sendError(id, -32602, QStringLiteral("Subscription limit reached (64 resources)."));
                return;
            }
            m_subscriptions.insert(uri);
            sendResult(id, QJsonObject{{QStringLiteral("subscribed"), true},
                                       {QStringLiteral("uri"), uri}});
        } else {
            if (!m_subscriptions.contains(uri)) {
                sendError(id, -32602, QStringLiteral("Resource is not subscribed: %1").arg(uri),
                          QJsonObject{{QStringLiteral("uri"), uri}});
                return;
            }
            m_subscriptions.remove(uri);
            sendResult(id, QJsonObject{{QStringLiteral("unsubscribed"), true},
                                       {QStringLiteral("uri"), uri}});
        }
        return;
    }
    if (method == QLatin1String("prompts/list")) {
        sendResult(id, promptList());
        return;
    }
    if (method == QLatin1String("prompts/get")) {
        handlePromptGet(id, params);
        return;
    }
    if (method == QLatin1String("logging/setLevel")) {
        const QString level = params.value(QStringLiteral("level")).toString().toLower();
        static const QStringList valid{"debug", "info", "notice", "warning", "error",
                                        "critical", "alert", "emergency"};
        if (!valid.contains(level)) {
            sendError(id, -32602, QStringLiteral("Unknown log level."));
            return;
        }
        m_logLevel = level;
        sendResult(id, QJsonObject());
        return;
    }
    if (method == QLatin1String("completion/complete")) {
        QJsonArray values;
        const QJsonObject ref = params.value(QStringLiteral("ref")).toObject();
        if (ref.value(QStringLiteral("type")).toString() == QLatin1String("ref/prompt")) {
            const QString arg = params.value(QStringLiteral("argument")).toObject()
                                    .value(QStringLiteral("name")).toString();
            if (arg == QLatin1String("fps"))
                values = QJsonArray{60, 90, 120};
            else if (arg == QLatin1String("profile"))
                values = QJsonArray{QStringLiteral("recording"), QStringLiteral("streaming"), QStringLiteral("vr")};
        }
        sendResult(id, QJsonObject{{QStringLiteral("completion"),
                                    QJsonObject{{QStringLiteral("values"), values},
                                                {QStringLiteral("hasMore"), false}}}});
        return;
    }
    sendError(id, -32601, QStringLiteral("Method not found: %1").arg(method));
}

void McpServer::handleInitialize(const QJsonValue &id, const QJsonObject &params)
{
    const QString requested = params.value(QStringLiteral("protocolVersion")).toString();
    m_protocolVersion = supportedProtocol(requested) ? requested : QString::fromLatin1(kLatestProtocol);
    m_clientName = params.value(QStringLiteral("clientInfo")).toObject()
                       .value(QStringLiteral("name")).toString(QStringLiteral("unknown"));
    m_clientVersion = params.value(QStringLiteral("clientInfo")).toObject()
                          .value(QStringLiteral("version")).toString();
    m_control->setClientInfo(m_clientName, m_clientVersion);
    m_initialized = true;
    QJsonObject client{{QStringLiteral("name"), m_clientName},
                       {QStringLiteral("version"), m_clientVersion},
                       {QStringLiteral("connected_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                       {QStringLiteral("protocol"), m_protocolVersion}};
    m_clients.append(client);
    while (m_clients.size() > 20)
        m_clients.removeFirst();
    QJsonObject result;
    result.insert(QStringLiteral("protocolVersion"), m_protocolVersion);
    result.insert(QStringLiteral("capabilities"), capabilities());
    result.insert(QStringLiteral("serverInfo"),
                  QJsonObject{{QStringLiteral("name"), QStringLiteral("nebula")},
                              {QStringLiteral("title"), QStringLiteral("Nebula Recorder")},
                              {QStringLiteral("version"), m_app->version()}});
    QString text = m_control->instructions();
    if (m_protocolVersion != QString::fromLatin1(kLatestProtocol))
        text += QStringLiteral(" This server speaks protocol %1 with this client.").arg(m_protocolVersion);
    result.insert(QStringLiteral("instructions"), text);
    sendResult(id, result);
    std::fprintf(stderr, "nebula mcp: client %s %s connected (%s)\n",
                 qPrintable(m_clientName), qPrintable(m_clientVersion),
                 qPrintable(m_protocolVersion));
    std::fflush(stderr);
}

QJsonObject McpServer::capabilities() const
{
    return QJsonObject{
        {QStringLiteral("tools"), QJsonObject{{QStringLiteral("listChanged"), false}}},
        {QStringLiteral("resources"),
         QJsonObject{{QStringLiteral("subscribe"), true}, {QStringLiteral("listChanged"), false}}},
        {QStringLiteral("prompts"), QJsonObject{{QStringLiteral("listChanged"), false}}},
        {QStringLiteral("logging"), QJsonObject()},
        {QStringLiteral("completions"), QJsonObject()},
    };
}

QJsonObject McpServer::annotationsFor(const Control::Tool &tool) const
{
    return QJsonObject{{QStringLiteral("readOnlyHint"), tool.minimum == Control::Permission::ReadOnly},
                       {QStringLiteral("destructiveHint"), tool.destructive},
                       {QStringLiteral("idempotentHint"), tool.minimum == Control::Permission::ReadOnly},
                       {QStringLiteral("openWorldHint"), false}};
}

QJsonObject McpServer::resourceList() const
{
    QJsonArray list;
    for (const Control::Resource &r : m_control->resources()) {
        list.append(QJsonObject{{QStringLiteral("uri"), r.uri},
                                {QStringLiteral("name"), r.name},
                                {QStringLiteral("description"), r.description},
                                {QStringLiteral("mimeType"), r.mimeType},
                                {QStringLiteral("annotations"),
                                 QJsonObject{{QStringLiteral("audience"), QJsonArray{QStringLiteral("assistant")}},
                                             {QStringLiteral("priority"), 0.5}}}});
    }
    list.append(QJsonObject{{QStringLiteral("uri"), QStringLiteral("mcp://clients")},
                            {QStringLiteral("name"), QStringLiteral("MCP clients")},
                            {QStringLiteral("description"), QStringLiteral("Clients that connected to this server.")},
                            {QStringLiteral("mimeType"), QStringLiteral("application/json")}});
    list.append(QJsonObject{{QStringLiteral("uri"), QStringLiteral("mcp://actions")},
                            {QStringLiteral("name"), QStringLiteral("MCP action log")},
                            {QStringLiteral("description"), QStringLiteral("Recent tool calls, with secrets redacted.")},
                            {QStringLiteral("mimeType"), QStringLiteral("application/json")}});
    return QJsonObject{{QStringLiteral("resources"), list}};
}

QJsonObject McpServer::promptList() const
{
    QJsonArray list;
    for (const Control::Prompt &p : m_control->prompts()) {
        list.append(QJsonObject{{QStringLiteral("name"), p.name},
                                {QStringLiteral("title"), p.title},
                                {QStringLiteral("description"), p.description},
                                {QStringLiteral("arguments"), p.arguments}});
    }
    return QJsonObject{{QStringLiteral("prompts"), list}};
}

void McpServer::handleToolsCall(const QJsonValue &id, const QJsonObject &params)
{
    const QString name = params.value(QStringLiteral("name")).toString();
    if (name.isEmpty()) {
        sendError(id, -32602, QStringLiteral("name is required."));
        return;
    }
    const QJsonValue argsValue = params.value(QStringLiteral("arguments"));
    if (!argsValue.isUndefined() && !argsValue.isNull() && !argsValue.isObject()) {
        sendError(id, -32602, QStringLiteral("arguments must be an object."));
        return;
    }
    const QJsonObject args = argsValue.toObject();
    const Control::Result r = m_control->invoke(name, args);
    logAction(name, r.ok, r.code, args);
    QJsonObject content;
    content.insert(QStringLiteral("type"), QStringLiteral("text"));
    QJsonObject result;
    if (r.ok) {
        content.insert(QStringLiteral("text"), QString::fromUtf8(
            QJsonDocument(r.data).toJson(QJsonDocument::Indented)));
        result.insert(QStringLiteral("content"), QJsonArray{content});
        result.insert(QStringLiteral("structuredContent"), r.data);
        result.insert(QStringLiteral("isError"), false);
    } else {
        content.insert(QStringLiteral("text"),
                       QStringLiteral("%1: %2").arg(r.code, r.message));
        result.insert(QStringLiteral("content"), QJsonArray{content});
        result.insert(QStringLiteral("structuredContent"),
                      QJsonObject{{QStringLiteral("error"),
                                   QJsonObject{{QStringLiteral("code"), r.code},
                                               {QStringLiteral("message"), r.message}}}});
        result.insert(QStringLiteral("isError"), true);
    }
    sendResult(id, result);
    emit actionLogged(m_clientName, name, r.ok);
}

void McpServer::handleResourceRead(const QJsonValue &id, const QJsonObject &params)
{
    const QString uri = params.value(QStringLiteral("uri")).toString();
    if (uri.isEmpty()) {
        sendError(id, -32602, QStringLiteral("uri is required."));
        return;
    }
    QJsonObject data;
    if (uri == QLatin1String("mcp://clients")) {
        data = QJsonObject{{QStringLiteral("clients"), clientList()}};
    } else if (uri == QLatin1String("mcp://actions")) {
        data = QJsonObject{{QStringLiteral("actions"), actionList()},
                           {QStringLiteral("file"), QDir(stateDir()).filePath(QStringLiteral("mcp-actions.jsonl"))}};
    } else {
        data = m_control->readResource(uri);
    }
    if (data.isEmpty()) {
        sendError(id, -32002, QStringLiteral("Resource not found: %1").arg(uri),
                  QJsonObject{{QStringLiteral("uri"), uri}});
        return;
    }
    QJsonObject contents;
    contents.insert(QStringLiteral("uri"), uri);
    contents.insert(QStringLiteral("mimeType"), QStringLiteral("application/json"));
    contents.insert(QStringLiteral("text"),
                    QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
    sendResult(id, QJsonObject{{QStringLiteral("contents"), QJsonArray{contents}}});
}

void McpServer::handlePromptGet(const QJsonValue &id, const QJsonObject &params)
{
    const QString name = params.value(QStringLiteral("name")).toString();
    const QJsonValue argsValue = params.value(QStringLiteral("arguments"));
    if (!argsValue.isUndefined() && !argsValue.isNull() && !argsValue.isObject()) {
        sendError(id, -32602, QStringLiteral("Prompt arguments must be an object."));
        return;
    }
    const QJsonObject args = argsValue.toObject();
    QString error;
    const QJsonObject result = m_control->promptMessages(name, args, &error);
    if (result.isEmpty()) {
        sendError(id, -32602, error.isEmpty() ? QStringLiteral("Prompt not found: %1").arg(name) : error);
        return;
    }
    sendResult(id, result);
}

bool McpServer::knownResource(const QString &uri) const
{
    if (uri == QLatin1String("mcp://clients") || uri == QLatin1String("mcp://actions"))
        return true;
    for (const Control::Resource &r : m_control->resources()) {
        if (r.uri == uri)
            return true;
    }
    return false;
}

QJsonArray McpServer::actionList() const
{
    return m_actions;
}

QJsonArray McpServer::clientList() const
{
    QJsonArray out;
    for (const QJsonValue &v : m_clients) {
        QJsonObject o = v.toObject();
        o.insert(QStringLiteral("current"),
                 o.value(QStringLiteral("name")).toString() == m_clientName);
        out.append(o);
    }
    return out;
}

QJsonObject McpServer::redactArgs(QJsonObject args)
{
    static const QStringList secretKeys{QStringLiteral("stream_key"), QStringLiteral("streamKey"),
                                        QStringLiteral("server_url"), QStringLiteral("token"),
                                        QStringLiteral("password"), QStringLiteral("secret"),
                                        QStringLiteral("authorization")};
    for (auto it = args.begin(); it != args.end(); ++it) {
        if (secretKeys.contains(it.key(), Qt::CaseInsensitive)) {
            it.value() = QStringLiteral("<redacted>");
        } else if (it.value().isObject()) {
            it.value() = redactArgs(it.value().toObject());
        } else if (it.value().isArray()) {
            QJsonArray a = it.value().toArray();
            for (int i = 0; i < a.size(); ++i) {
                if (a.at(i).isObject())
                    a.replace(i, redactArgs(a.at(i).toObject()));
            }
            it.value() = a;
        }
    }
    return args;
}

void McpServer::logAction(const QString &tool, bool ok, const QString &code,
                          const QJsonObject &arguments)
{
    QJsonObject entry;
    entry.insert(QStringLiteral("time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    entry.insert(QStringLiteral("client"), m_clientName);
    entry.insert(QStringLiteral("client_version"), m_clientVersion);
    entry.insert(QStringLiteral("tool"), tool);
    entry.insert(QStringLiteral("ok"), ok);
    if (!code.isEmpty())
        entry.insert(QStringLiteral("code"), code);
    entry.insert(QStringLiteral("permissions"),
                 m_control->permission() == Control::Permission::ReadOnly ? QStringLiteral("read-only")
                 : m_control->permission() == Control::Permission::Controlled ? QStringLiteral("controlled")
                                                                              : QStringLiteral("full"));
    entry.insert(QStringLiteral("arguments"), redactArgs(arguments));
    m_actions.append(entry);
    while (m_actions.size() > 100)
        m_actions.removeFirst();
    QDir().mkpath(stateDir());
    QFile f(QDir(stateDir()).filePath(QStringLiteral("mcp-actions.jsonl")));
    if (f.open(QIODevice::Append | QIODevice::WriteOnly)) {
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        f.write(QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n');
    }
    if (!ok)
        std::fprintf(stderr, "nebula mcp: %s failed: %s\n", qPrintable(tool), qPrintable(code));
}

void McpServer::notifyMessage(const QString &level, const QString &text)
{
    if (!m_running || !m_initialized)
        return;
    QString mapped = level.toLower();
    if (mapped == QLatin1String("success"))
        mapped = QStringLiteral("info");
    if (mapped.isEmpty())
        mapped = QStringLiteral("info");
    if (levelRank(mapped) < levelRank(m_logLevel))
        return;
    send(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("method"), QStringLiteral("notifications/message")},
                     {QStringLiteral("params"),
                      QJsonObject{{QStringLiteral("level"), mapped},
                                  {QStringLiteral("logger"), QStringLiteral("nebula")},
                                  {QStringLiteral("data"), text}}}});
}

} // namespace nb
