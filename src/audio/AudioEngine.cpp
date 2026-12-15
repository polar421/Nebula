// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/AudioEngine.h"

#include "audio/PipeWireAudioSource.h"
#include "core/Core.h"

#include <QCoreApplication>
#include <QPair>
#include <QProcess>
#include <QSet>
#include <QTimer>

#include <pipewire/pipewire.h>
#include <spa/utils/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <unistd.h>

namespace nb {
namespace {

std::once_flag g_pwInit;

int64_t nowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

float peakOf(const float *samples, int frames)
{
    float peak = 0.0f;
    const int n = frames * 2;
    for (int i = 0; i < n; ++i) {
        const float v = std::fabs(samples[i]);
        if (v > peak)
            peak = v;
    }
    return std::min(1.0f, peak);
}

QString prop(const spa_dict *props, const char *key)
{
    if (!props)
        return {};
    if (const char *v = spa_dict_lookup(props, key))
        return QString::fromUtf8(v);
    return {};
}

} // namespace

namespace {
void walkSinkNodes(uint node, QSet<uint> &seen, int depth,
                   const QHash<uint, bool> &isSink,
                   const QHash<uint, QVector<uint>> &outputs,
                   uint &bestSink, int &bestDepth)
{
    if (depth > 8 || seen.contains(node))
        return;
    seen.insert(node);
    for (uint next : outputs.value(node)) {
        auto it = isSink.constFind(next);
        if (it == isSink.end())
            continue;
        if (*it && depth + 1 > bestDepth) {
            bestSink = next;
            bestDepth = depth + 1;
        }
        walkSinkNodes(next, seen, depth + 1, isSink, outputs, bestSink, bestDepth);
    }
}
} // namespace

uint deepestSinkNode(uint start, const QHash<uint, bool> &isSink,
                     const QHash<uint, QVector<uint>> &outputs)
{
    QSet<uint> seen;
    uint best = 0;
    int bestDepth = -1;
    walkSinkNodes(start, seen, 0, isSink, outputs, best, bestDepth);
    return best;
}

// ---------------------------------------------------------------- AudioBus --
AudioBus::AudioBus(int capacityFrames)
    : m_data(size_t(capacityFrames) * 2, 0.0f)
    , m_capacity(size_t(capacityFrames))
{
}

void AudioBus::push(const float *stereo, int frames, float gain)
{
    if (!stereo || frames <= 0)
        return;
    float peak = 0.0f;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const size_t availableRoom = m_capacity;
        if (uint64_t(frames) > availableRoom) {
            stereo += size_t(frames - int(availableRoom)) * 2;
            frames = int(availableRoom);
        }
        // If the consumer is far behind, drop the oldest samples.
        if (m_write - m_read + uint64_t(frames) > m_capacity)
            m_read = m_write + uint64_t(frames) - m_capacity;

        for (int i = 0; i < frames; ++i) {
            const size_t slot = size_t((m_write + uint64_t(i)) % m_capacity) * 2;
            const float l = stereo[size_t(i) * 2] * gain;
            const float r = stereo[size_t(i) * 2 + 1] * gain;
            m_data[slot] = l;
            m_data[slot + 1] = r;
            peak = std::max({peak, std::fabs(l), std::fabs(r)});
        }
        m_write += uint64_t(frames);
    }
    m_level.store(std::max(m_level.load(), std::min(1.0f, peak)));
}

int AudioBus::available() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return int(std::min<uint64_t>(m_write - m_read, m_capacity));
}

int AudioBus::pop(float *dst, int frames)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint64_t avail = std::min<uint64_t>(m_write - m_read, m_capacity);
    const int n = int(std::min<uint64_t>(avail, uint64_t(frames)));
    if (n <= 0)
        return 0;
    const size_t start = size_t(m_read % m_capacity) * 2;
    const size_t first = std::min<size_t>(size_t(n) * 2, m_data.size() - start);
    std::memcpy(dst, m_data.data() + start, first * sizeof(float));
    if (first < size_t(n) * 2)
        std::memcpy(dst + first, m_data.data(), (size_t(n) * 2 - first) * sizeof(float));
    m_read += uint64_t(n);
    return n;
}

void AudioBus::clear()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_read = m_write;
    m_level.store(0.0f);
}

float AudioBus::level() const
{
    return m_level.load();
}

void AudioBus::decayLevel()
{
    m_level.store(m_level.load() * 0.55f);
}

// ------------------------------------------------------------ Channel impl --
struct AudioEngine::Channel {
    QString key;
    AudioProfileKind origin = AudioProfileKind::Recording;
    bool desktop = false;
    bool mic = false;
    QString appName;
    QString nodeName;
    QString label;
    AudioNodeInfo node;
    std::unique_ptr<PipeWireAudioSource> source;
    AudioBus ring; // raw samples from this one source, mixed on the engine clock
    std::atomic<float> level{0.0f};
};

// ------------------------------------------------------------ Node monitor --
class AudioEngine::Monitor {
public:
    using NodesCallback = std::function<void(QVector<AudioNodeInfo>)>;

    bool start(NodesCallback callback, QString *error)
    {
        std::call_once(g_pwInit, []() { pw_init(nullptr, nullptr); });
        m_callback = std::move(callback);

        m_loop = pw_thread_loop_new("nebula-audio-monitor", nullptr);
        if (!m_loop) {
            if (error)
                *error = QStringLiteral("Cannot create the PipeWire monitor loop.");
            return false;
        }
        m_context = pw_context_new(pw_thread_loop_get_loop(m_loop), nullptr, 0);
        if (!m_context || pw_thread_loop_start(m_loop) < 0) {
            if (error)
                *error = QStringLiteral("Cannot start the PipeWire monitor.");
            stop();
            return false;
        }
        pw_thread_loop_lock(m_loop);
        m_core = pw_context_connect(m_context, nullptr, 0);
        if (!m_core) {
            pw_thread_loop_unlock(m_loop);
            if (error)
                *error = QStringLiteral("Cannot connect the PipeWire monitor.");
            stop();
            return false;
        }
        pw_core_add_listener(m_core, &m_coreListener, &kCoreEvents, this);
        m_registry = pw_core_get_registry(m_core, PW_VERSION_REGISTRY, 0);
        pw_registry_add_listener(m_registry, &m_registryListener, &kRegistryEvents, this);
        m_pendingSync = pw_core_sync(m_core, PW_ID_CORE, m_pendingSync);
        pw_thread_loop_unlock(m_loop);
        logInfo(QStringLiteral("audio"), QStringLiteral("PipeWire monitor connected"));
        return true;
    }

    void refresh()
    {
        if (!m_loop || !m_core)
            return;
        pw_thread_loop_lock(m_loop);
        m_pendingSync = pw_core_sync(m_core, PW_ID_CORE, m_pendingSync);
        pw_thread_loop_unlock(m_loop);
    }

    bool synced() const { return m_synced; }

    void stop()
    {
        if (m_loop) {
            pw_thread_loop_lock(m_loop);
            for (NodeBinding *binding : std::as_const(m_nodeBindings)) {
                spa_hook_remove(&binding->listener);
                if (binding->proxy)
                    pw_proxy_destroy(reinterpret_cast<pw_proxy *>(binding->proxy));
                delete binding;
            }
            m_nodeBindings.clear();
            if (m_registry) {
                spa_hook_remove(&m_registryListener);
                m_registry = nullptr;
            }
            if (m_core) {
                spa_hook_remove(&m_coreListener);
                pw_core_disconnect(m_core);
                m_core = nullptr;
            }
            pw_thread_loop_unlock(m_loop);
            pw_thread_loop_stop(m_loop);
            if (m_context)
                pw_context_destroy(m_context);
            pw_thread_loop_destroy(m_loop);
            m_loop = nullptr;
            m_context = nullptr;
        }
    }

private:
    struct NodeBinding {
        Monitor *monitor = nullptr;
        uint32_t id = 0;
        pw_node *proxy = nullptr;
        spa_hook listener{};
    };

    static void applyNodeProps(AudioNodeInfo &node, const spa_dict *props)
    {
        if (!props)
            return;
        auto assign = [&](const char *key, QString &target) {
            const QString v = prop(props, key);
            if (!v.isEmpty())
                target = v;
        };
        assign(PW_KEY_MEDIA_CLASS, node.mediaClass);
        assign(PW_KEY_NODE_NAME, node.nodeName);
        // Some PipeWire node-info updates carry only a partial property list.
        // Preserve metadata that the registry or an earlier full info event gave us.
        const QString appName = prop(props, "application.name");
        if (!appName.isEmpty())
            node.appName = appName;
        QString appId = prop(props, "application.id");
        if (appId.isEmpty())
            appId = prop(props, "application.process.binary");
        if (!appId.isEmpty())
            node.appId = appId;
        else if (node.appId.isEmpty())
            node.appId = node.appName;
        QString icon = prop(props, "application.icon-name");
        if (icon.isEmpty())
            icon = prop(props, "application.icon");
        if (!icon.isEmpty())
            node.icon = icon;
        const int pid = prop(props, "application.process.id").toInt();
        if (pid > 0)
            node.processId = pid;
        const QString mediaName = prop(props, "media.name");
        if (!mediaName.isEmpty())
            node.mediaName = mediaName;
        const QString desc = prop(props, PW_KEY_NODE_DESCRIPTION);
        if (!desc.isEmpty())
            node.label = desc;
        else if (!node.mediaName.isEmpty())
            node.label = node.mediaName;
        if (node.isAppStream() && !node.appName.isEmpty())
            node.label = node.appName;
        else if (node.label.isEmpty() && !node.appName.isEmpty())
            node.label = node.appName;
        else if (node.label.isEmpty() && !node.nodeName.isEmpty())
            node.label = node.nodeName;
        const QString rate = !prop(props, "audio.rate").isEmpty()
                                 ? prop(props, "audio.rate")
                                 : prop(props, "node.rate");
        const QString rateValue = rate.contains(QLatin1Char('/'))
                                      ? rate.section(QLatin1Char('/'), 1, 1)
                                      : rate;
        if (rateValue.toInt() > 0)
            node.sampleRate = rateValue.toInt();
        const int channels = prop(props, "audio.channels").toInt();
        if (channels > 0)
            node.channels = channels;
        const QString virtualValue = prop(props, "node.virtual");
        if (!virtualValue.isEmpty())
            node.isVirtual = virtualValue.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
        const QString state = prop(props, "node.state");
        if (!state.isEmpty())
            node.running = state.compare(QStringLiteral("running"), Qt::CaseInsensitive) == 0;
    }

    static void onNodeInfo(void *data, const pw_node_info *info)
    {
        auto *binding = static_cast<NodeBinding *>(data);
        if (!binding || !binding->monitor || !info)
            return;
        Monitor *self = binding->monitor;
        auto it = self->m_nodes.find(binding->id);
        if (it == self->m_nodes.end())
            return;
        AudioNodeInfo node = it.value();
        const AudioNodeInfo old = node;
        applyNodeProps(node, info->props);
        if (node.nodeName == old.nodeName && node.appName == old.appName
            && node.appId == old.appId && node.icon == old.icon
            && node.processId == old.processId && node.label == old.label
            && node.mediaClass == old.mediaClass && node.sampleRate == old.sampleRate
            && node.channels == old.channels && node.isVirtual == old.isVirtual
            && node.running == old.running)
            return;
        self->m_nodes.insert(binding->id, node);
        self->m_isSink.insert(binding->id, node.isSink());
        self->emitNodes();
    }

    static void onGlobal(void *data, uint32_t id, uint32_t permissions, const char *type,
                         uint32_t version, const spa_dict *props)
    {
        Q_UNUSED(permissions);
        Q_UNUSED(version);
        auto *self = static_cast<Monitor *>(data);
        if (!type || !props)
            return;
        const QByteArray iface(type);
        if (iface == PW_TYPE_INTERFACE_Link) {
            const uint out = prop(props, "link.output.node").toUInt();
            const uint in = prop(props, "link.input.node").toUInt();
            if (out && in) {
                self->m_links.insert(id, qMakePair(out, in));
                self->m_outputs[out].append(in);
                self->emitNodes();
            }
            return;
        }
        if (iface != PW_TYPE_INTERFACE_Node)
            return;

        AudioNodeInfo node;
        node.id = id;
        applyNodeProps(node, props);
        const bool relevant = node.isSink() || node.isSource() || node.isAppStream();
        if (!relevant) {
            self->m_nodes.remove(id);
            return;
        }
        self->m_nodes.insert(id, node);
        self->m_isSink.insert(id, node.isSink());
        // Registry global properties do not carry all application metadata.
        // Bind the node to receive its full info properties (application.id,
        // icon-name, process id, sample rate) without polling pw-dump.
        if (!self->m_nodeBindings.contains(id)) {
            auto *binding = new NodeBinding;
            binding->monitor = self;
            binding->id = id;
            binding->proxy = reinterpret_cast<pw_node *>(pw_registry_bind(
                self->m_registry, id, PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, 0));
            if (binding->proxy) {
                static constexpr pw_node_events events{
                    .version = PW_VERSION_NODE_EVENTS,
                    .info = onNodeInfo,
                };
                pw_node_add_listener(binding->proxy, &binding->listener, &events, binding);
                self->m_nodeBindings.insert(id, binding);
            } else {
                delete binding;
            }
        }
    }

    static void onGlobalRemove(void *data, uint32_t id)
    {
        auto *self = static_cast<Monitor *>(data);
        auto link = self->m_links.find(id);
        if (link != self->m_links.end()) {
            // A stereo stream has two links with the same node pair. Remove
            // only this link's entry, or the other link's path is lost.
            auto &out = self->m_outputs[link->first];
            const int at = out.indexOf(link->second);
            if (at >= 0)
                out.remove(at);
            self->m_links.erase(link);
            self->emitNodes();
        }
        if (NodeBinding *binding = self->m_nodeBindings.take(id)) {
            spa_hook_remove(&binding->listener);
            if (binding->proxy)
                pw_proxy_destroy(reinterpret_cast<pw_proxy *>(binding->proxy));
            delete binding;
        }
        self->m_nodes.remove(id);
        self->m_isSink.remove(id);
    }

    static void onCoreDone(void *data, uint32_t id, int seq)
    {
        Q_UNUSED(id);
        auto *self = static_cast<Monitor *>(data);
        if (seq != self->m_pendingSync)
            return;
        self->m_synced = true;
        self->emitNodes();
    }

    static void onCoreError(void *data, uint32_t id, int seq, int res, const char *message)
    {
        Q_UNUSED(data);
        logWarn(QStringLiteral("audio"), QStringLiteral("monitor error %1 (seq %2, id %3): %4")
                                             .arg(res)
                                             .arg(seq)
                                             .arg(id)
                                             .arg(QString::fromUtf8(message ? message : "")));
    }

    QString sinkNameFor(uint node) const
    {
        const uint sink = deepestSinkNode(node, m_isSink, m_outputs);
        auto it = m_nodes.constFind(sink);
        return it == m_nodes.end() ? QString() : it->nodeName;
    }

    void emitNodes()
    {
        QVector<AudioNodeInfo> nodes;
        nodes.reserve(m_nodes.size());
        for (const AudioNodeInfo &n : std::as_const(m_nodes)) {
            AudioNodeInfo copy = n;
            if (copy.isAppStream())
                copy.sinkName = sinkNameFor(copy.id);
            nodes.append(copy);
        }
        if (!m_callback)
            return;
        // The callback runs on the main thread.
        QCoreApplication *app = QCoreApplication::instance();
        if (!app)
            return;
        QMetaObject::invokeMethod(app, [cb = m_callback, nodes]() { cb(nodes); },
                                  Qt::QueuedConnection);
    }

    static constexpr pw_core_events kCoreEvents = {
        .version = PW_VERSION_CORE_EVENTS,
        .done = onCoreDone,
        .error = onCoreError,
    };
    static constexpr pw_registry_events kRegistryEvents = {
        .version = PW_VERSION_REGISTRY_EVENTS,
        .global = onGlobal,
        .global_remove = onGlobalRemove,
    };

    pw_thread_loop *m_loop = nullptr;
    pw_context *m_context = nullptr;
    pw_core *m_core = nullptr;
    pw_registry *m_registry = nullptr;
    spa_hook m_registryListener{};
    spa_hook m_coreListener{};
    int m_pendingSync = 1;
    std::atomic<bool> m_synced{false};
    QHash<uint, AudioNodeInfo> m_nodes;
    QHash<uint, NodeBinding *> m_nodeBindings;
    QHash<uint, bool> m_isSink; // every node, for effect-chain walks
    QHash<uint, QPair<uint, uint>> m_links; // link id -> output node, input node
    QHash<uint, QVector<uint>> m_outputs;
    NodesCallback m_callback;
};

// --------------------------------------------------------------- AudioEngine --
AudioEngine::AudioEngine(QObject *parent)
    : QObject(parent)
    , m_monitorBus(kSampleRate / 5)
{
    m_profiles[0] = std::make_shared<AudioProfile>(AudioProfile{});
    m_profiles[1] = std::make_shared<AudioProfile>(AudioProfile{});
    m_monitor = new Monitor;
    QTimer *timer = new QTimer(this);
    timer->setInterval(100);
    connect(timer, &QTimer::timeout, this, [this]() {
        for (auto &p : m_buses)
            for (auto &bus : p)
                bus.decayLevel();
    });
    timer->start();

    // Input monitoring writes the selected processed microphone to the chosen
    // output with pw-cat. The mixer thread only pushes into a ring, so the
    // PipeWire client stays on the main thread and never blocks the mix.
    QTimer *monitorTimer = new QTimer(this);
    monitorTimer->setInterval(30);
    connect(monitorTimer, &QTimer::timeout, this, [this]() {
        const auto rec = profile(AudioProfileKind::Recording);
        const auto stream = profile(AudioProfileKind::Streaming);
        const AudioProfile *mon = nullptr;
        if (rec->micEnabled && !rec->micMuted && rec->micMonitor)
            mon = rec.get();
        else if (stream->micEnabled && !stream->micMuted && stream->micMonitor)
            mon = stream.get();
        if (!mon || mon->micNode.isEmpty()) {
            if (m_monitorProcess) {
                m_monitorProcess->closeWriteChannel();
                m_monitorProcess->terminate();
                m_monitorProcess->waitForFinished(200);
                delete m_monitorProcess;
                m_monitorProcess = nullptr;
            }
            m_monitorTarget.clear();
            return;
        }
        QString target = mon->desktopSink;
        if (target.isEmpty()) {
            std::lock_guard<std::mutex> lock(m_defaultMutex);
            target = m_defaultSink;
        }
        if (target.isEmpty())
            return;
        if (!m_monitorProcess || m_monitorTarget != target) {
            if (m_monitorProcess) {
                m_monitorProcess->closeWriteChannel();
                m_monitorProcess->terminate();
                m_monitorProcess->waitForFinished(200);
                delete m_monitorProcess;
                m_monitorProcess = nullptr;
            }
            m_monitorBus.clear();
            auto *proc = new QProcess(this);
            proc->setProcessChannelMode(QProcess::MergedChannels);
            proc->start(QStringLiteral("pw-cat"),
                        {QStringLiteral("--playback"), QStringLiteral("--target"), target,
                         QStringLiteral("--rate"), QStringLiteral("48000"),
                         QStringLiteral("--channels"), QStringLiteral("2"),
                         QStringLiteral("--format"), QStringLiteral("f32"), QStringLiteral("--raw"),
                         QStringLiteral("-")});
            if (!proc->waitForStarted(400)) {
                if (!m_monitorWarned) {
                    m_monitorWarned = true;
                    logWarn(QStringLiteral("audio"),
                            QStringLiteral("input monitoring unavailable: pw-cat could not start"));
                }
                delete proc;
                return;
            }
            m_monitorProcess = proc;
            m_monitorTarget = target;
            logInfo(QStringLiteral("audio"), QStringLiteral("input monitoring -> %1").arg(target));
        }
        std::vector<float> samples(size_t(kSampleRate / 12) * 2);
        int got = 0;
        while ((got = m_monitorBus.pop(samples.data(), int(samples.size() / 2))) > 0)
            m_monitorProcess->write(reinterpret_cast<const char *>(samples.data()),
                                    qint64(got) * 2 * qint64(sizeof(float)));
        if (m_monitorProcess->state() == QProcess::NotRunning) {
            m_monitorBus.clear();
            delete m_monitorProcess;
            m_monitorProcess = nullptr;
            m_monitorTarget.clear();
        }
    });
    monitorTimer->start();
}

AudioEngine::~AudioEngine()
{
    stop();
    delete m_monitor;
}

void AudioEngine::setProfiles(const AudioProfile &recording, const AudioProfile &streaming)
{
    {
        std::lock_guard<std::mutex> lock(m_profileMutex);
        m_profiles[0] = std::make_shared<AudioProfile>(recording);
        m_profiles[1] = std::make_shared<AudioProfile>(streaming);
    }
    reconcile();
}

std::shared_ptr<const AudioProfile> AudioEngine::profile(AudioProfileKind kind) const
{
    std::lock_guard<std::mutex> lock(m_profileMutex);
    return m_profiles[int(kind)];
}

void AudioEngine::start()
{
    if (m_running)
        return;
    QString err;
    if (!m_monitor->start([this](QVector<AudioNodeInfo> nodes) { onNodes(nodes); }, &err)) {
        m_lastError = err;
        logError(QStringLiteral("audio"), err);
        emit errorOccurred(err);
        return;
    }
    m_running = true;
    queryDefaults();
    m_monitor->refresh();
    m_mixRunning = true;
    m_mixLastUs = nowUs();
    m_mixCarry = 0.0;
    m_mixThread = std::thread([this]() { runMixer(); });
}

void AudioEngine::stop()
{
    if (!m_running)
        return;
    m_running = false;
    m_mixRunning = false;
    if (m_mixThread.joinable())
        m_mixThread.join();
    if (m_monitorProcess) {
        m_monitorProcess->closeWriteChannel();
        m_monitorProcess->terminate();
        m_monitorProcess->waitForFinished(200);
        delete m_monitorProcess;
        m_monitorProcess = nullptr;
    }
    m_monitor->stop();
    std::lock_guard<std::mutex> lock(m_channelsMutex);
    for (auto &pair : m_channels) {
        if (pair.second && pair.second->source)
            pair.second->source->stop();
    }
    m_channels.clear();
}

void AudioEngine::refreshNow()
{
    if (!m_running)
        return;
    queryDefaults();
    m_monitor->refresh();
}

void AudioEngine::queryDefaults()
{
    auto run = [](const QString &arg) {
        QProcess p;
        p.start(QStringLiteral("pactl"), {arg});
        if (!p.waitForFinished(1200))
            return QString();
        return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
    };
    const QString sink = run(QStringLiteral("get-default-sink"));
    const QString source = run(QStringLiteral("get-default-source"));
    std::lock_guard<std::mutex> lock(m_defaultMutex);
    if (!sink.isEmpty())
        m_defaultSink = sink;
    if (!source.isEmpty())
        m_defaultSource = source;
}

void AudioEngine::onNodes(const QVector<AudioNodeInfo> &nodes)
{
    m_sinks.clear();
    m_sources.clear();
    m_apps.clear();
    for (const AudioNodeInfo &n : nodes) {
        if (n.isSink() && !n.isMonitor())
            m_sinks.append(n);
        else if (n.isSource() && !n.isMonitor())
            m_sources.append(n);
        else if (n.isAppStream())
            m_apps.append(n);
    }
    auto byLabel = [](const AudioNodeInfo &a, const AudioNodeInfo &b) {
        return QString::compare(a.displayName(), b.displayName(), Qt::CaseInsensitive) < 0;
    };
    std::sort(m_sinks.begin(), m_sinks.end(), byLabel);
    std::sort(m_sources.begin(), m_sources.end(), byLabel);
    std::sort(m_apps.begin(), m_apps.end(), byLabel);

    {
        std::lock_guard<std::mutex> lock(m_defaultMutex);
        bool sinkExists = false;
        for (const AudioNodeInfo &s : std::as_const(m_sinks))
            if (s.nodeName == m_defaultSink)
                sinkExists = true;
        bool sourceExists = false;
        for (const AudioNodeInfo &s : std::as_const(m_sources))
            if (s.nodeName == m_defaultSource)
                sourceExists = true;
        if ((m_defaultSink.isEmpty() || !sinkExists) && !m_sinks.isEmpty())
            m_defaultSink = m_sinks.first().nodeName;
        if ((m_defaultSource.isEmpty() || !sourceExists) && !m_sources.isEmpty())
            m_defaultSource = m_sources.first().nodeName;
    }

    emit nodesChanged();
    reconcile();
}

AudioNodeInfo AudioEngine::findSink(const QString &nodeName) const
{
    for (const AudioNodeInfo &n : m_sinks)
        if (n.nodeName == nodeName)
            return n;
    return {};
}

AudioNodeInfo AudioEngine::findSource(const QString &nodeName) const
{
    for (const AudioNodeInfo &n : m_sources)
        if (n.nodeName == nodeName)
            return n;
    return {};
}

QString AudioEngine::keyFor(const AudioNodeInfo &node, bool desktop)
{
    if (desktop)
        return QStringLiteral("desktop:") + node.nodeName;
    if (node.isSource())
        return QStringLiteral("mic:") + node.nodeName;
    if (node.isAppStream())
        return QStringLiteral("app:") + node.nodeName + QLatin1Char('#') + QString::number(node.id);
    return QStringLiteral("node:") + node.nodeName;
}

QVector<AudioNodeInfo> AudioEngine::allNodes() const
{
    QVector<AudioNodeInfo> all = m_sinks;
    all += m_sources;
    all += m_apps;
    return all;
}

void AudioEngine::reconcile()
{
    if (!m_running)
        return;

    const auto rec = profile(AudioProfileKind::Recording);
    const auto stream = profile(AudioProfileKind::Streaming);

    struct Wanted {
        AudioNodeInfo node;
        bool desktop = false;
        bool mic = false;
        AudioProfileKind origin = AudioProfileKind::Recording;
    };
    QHash<QString, Wanted> wanted;

    auto findNode = [this](const QString &nodeName, bool sink) -> AudioNodeInfo {
        for (const AudioNodeInfo &n : std::as_const(sink ? m_sinks : m_sources)) {
            if (n.nodeName == nodeName)
                return n;
        }
        return {};
    };

    auto addProfile = [&](const AudioProfile &p, AudioProfileKind kind) {
        if (p.micEnabled) {
            if (!p.micNode.isEmpty()) {
                AudioNodeInfo n = findNode(p.micNode, false);
                if (n.id != 0)
                    wanted.insert(keyFor(n, false), Wanted{n, false, true, kind});
                // A missing microphone is not fatal: the mix simply has no mic.
            }
            for (const QString &extra : p.extraMics) {
                if (extra.isEmpty() || extra == p.micNode)
                    continue;
                AudioNodeInfo n = findNode(extra, false);
                if (n.id != 0)
                    wanted.insert(keyFor(n, false), Wanted{n, false, true, kind});
            }
        }
        if (p.desktopEnabled) {
            QString sinkName = p.desktopSink;
            if (sinkName.isEmpty()) {
                std::lock_guard<std::mutex> lock(m_defaultMutex);
                sinkName = m_defaultSink;
            }
            AudioNodeInfo n = findNode(sinkName, true);
            if (n.id != 0)
                wanted.insert(keyFor(n, true), Wanted{n, true, false, kind});
        }
        if (p.appsEnabled) {
            for (const AudioNodeInfo &app : std::as_const(m_apps)) {
                double volume = 0.0;
                bool muted = false;
                if (!appIncludedInProfile(p, app.appName, app.nodeName, &volume, &muted,
                                          app.appId))
                    continue;
                wanted.insert(keyFor(app, false), Wanted{app, false, false, kind});
            }
        }
    };

    addProfile(*rec, AudioProfileKind::Recording);
    addProfile(*stream, AudioProfileKind::Streaming);

    std::lock_guard<std::mutex> lock(m_channelsMutex);

    // Stop channels that are no longer wanted or whose node changed.
    for (auto it = m_channels.begin(); it != m_channels.end();) {
        auto &channel = it->second;
        const auto w = wanted.find(it->first);
        const bool keep = w != wanted.end() && channel->node.id == w.value().node.id
                          && channel->source && channel->source->running();
        if (!keep) {
            if (channel->source)
                channel->source->stop();
            it = m_channels.erase(it);
        } else {
            channel->node = w.value().node;
            ++it;
        }
    }

    for (auto it = wanted.begin(); it != wanted.end(); ++it) {
        const QString &key = it.key();
        const Wanted &want = it.value();
        if (m_channels.count(key))
            continue;
        auto channel = std::make_shared<Channel>();
        channel->key = key;
        channel->node = want.node;
        channel->desktop = want.desktop;
        channel->mic = want.mic;
        channel->appName = want.node.appName;
        channel->nodeName = want.node.nodeName;
        channel->label = want.node.displayName();
        channel->origin = want.origin;
        channel->source = std::make_unique<PipeWireAudioSource>();

        auto weak = std::weak_ptr<Channel>(channel);
        const bool captureSink = channel->desktop;
        QString err;
        const bool ok = channel->source->start(
            channel->node.id, channel->nodeName, captureSink,
            [this, weak](const float *stereo, int frames) {
                if (auto ch = weak.lock())
                    onChannelSamples(ch, stereo, frames);
            },
            [this](const QString &message) {
                QMetaObject::invokeMethod(this, [this, message]() {
                    m_lastError = message;
                    emit errorOccurred(message);
                }, Qt::QueuedConnection);
            },
            &err);
        if (!ok) {
            logWarn(QStringLiteral("audio"), QStringLiteral("cannot capture %1: %2")
                                                 .arg(channel->label, err));
            continue;
        }
        m_channels.emplace(key, channel);
        logInfo(QStringLiteral("audio"), QStringLiteral("channel %1 -> node %2 (%3)")
                                             .arg(channel->label)
                                             .arg(channel->node.id)
                                             .arg(channel->desktop ? QStringLiteral("sink")
                                                                   : QStringLiteral("stream")));
    }
}

void AudioEngine::onChannelSamples(const std::shared_ptr<Channel> &channel, const float *stereo,
                                   int frames)
{
    channel->level.store(std::max(channel->level.load(), peakOf(stereo, frames)));
    // Keep each source separate. The mixer sums sources on one clock; appending
    // them to the track bus would make a track with more sources run longer.
    channel->ring.push(stereo, frames, 1.0f);
}

void AudioEngine::runMixer()
{
    constexpr int maxFrames = kSampleRate / 10; // 100 ms catch-up at most
    while (m_mixRunning.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const int64_t now = nowUs();
        const int64_t delta = now - m_mixLastUs;
        m_mixLastUs = now;
        if (delta <= 0)
            continue;
        m_mixCarry += double(delta) * double(kSampleRate) / 1'000'000.0;
        int frames = int(m_mixCarry);
        if (frames <= 0)
            continue;
        if (frames > maxFrames) {
            frames = maxFrames;
            m_mixCarry = 0.0;
        } else {
            m_mixCarry -= frames;
        }
        mixFrames(frames);
    }
}

void AudioEngine::mixFrames(int frames)
{
    if (frames <= 0)
        return;
    const auto rec = profile(AudioProfileKind::Recording);
    const auto stream = profile(AudioProfileKind::Streaming);
    const AudioProfile *profiles[2] = {rec.get(), stream.get()};

    QString desktopSinks[2];
    for (int p = 0; p < 2; ++p) {
        desktopSinks[p] = profiles[p]->desktopSink;
        if (desktopSinks[p].isEmpty()) {
            std::lock_guard<std::mutex> lock(m_defaultMutex);
            desktopSinks[p] = m_defaultSink;
        }
    }

    // When per-application routing is active and PipeWire exposes application
    // streams on the desktop sink, those streams replace the combined monitor.
    // This is what lets an excluded application really disappear from a
    // recording while the desktop track stays enabled. System sounds without a
    // capturable stream still fall back to the monitor when no app stream exists.
    bool appsCoverDesktop[2] = {false, false};
    for (int p = 0; p < 2; ++p) {
        if (!profiles[p]->appsEnabled || desktopSinks[p].isEmpty())
            continue;
        for (const AudioNodeInfo &app : m_apps) {
            if (app.sinkName == desktopSinks[p]) {
                appsCoverDesktop[p] = true;
                break;
            }
        }
    }

    for (int p = 0; p < 2; ++p)
        for (int t = 0; t < kTracks; ++t)
            m_mix[p][t].assign(size_t(frames) * 2, 0.0f);

    std::lock_guard<std::mutex> lock(m_channelsMutex);
    m_sourceMix.assign(size_t(frames) * 2, 0.0f);
    m_micScratch.assign(size_t(frames) * 2, 0.0f);
    for (auto &pair : m_channels) {
        Channel &ch = *pair.second;
        const int got = ch.ring.pop(m_sourceMix.data(), frames);
        if (got <= 0)
            continue;
        if (got < frames)
            std::fill(m_sourceMix.begin() + std::ptrdiff_t(got * 2), m_sourceMix.end(), 0.0f);
        for (int p = 0; p < 2; ++p) {
            const AudioProfile &prof = *profiles[p];
            const float *source = m_sourceMix.data();
            double gain = 0.0;
            bool appAssignedDesktop = false;
            if (ch.mic) {
                if (!prof.micEnabled || prof.micMuted)
                    continue;
                const bool selectedMic = ch.nodeName == prof.micNode
                                         || prof.extraMics.contains(ch.nodeName);
                if (!selectedMic)
                    continue;
                std::copy(m_sourceMix.begin(), m_sourceMix.end(), m_micScratch.begin());
                m_micProcessor[p].process(m_micScratch.data(), frames, prof);
                source = m_micScratch.data();
                gain = prof.micVolume;
            } else if (ch.desktop) {
                if (!prof.desktopEnabled || prof.desktopMuted || appsCoverDesktop[p])
                    continue;
                gain = prof.desktopVolume;
            } else if (prof.appsEnabled) {
                double appVolume = 1.0;
                bool muted = false;
                if (!appIncludedInProfile(prof, ch.appName, ch.nodeName, &appVolume, &muted,
                                          ch.node.appId))
                    continue;
                if (muted || prof.appsMuted)
                    continue;
                gain = appVolume;
                appAssignedDesktop = !ch.node.sinkName.isEmpty()
                                     && ch.node.sinkName == desktopSinks[p];
            }
            if (gain <= 0.0001)
                continue;
            const int tracks = p == 0 ? std::clamp(prof.trackCount, 1, kTracks) : 1;
            for (int t = 0; t < tracks; ++t) {
                const TrackSelection &ts = prof.tracks[std::min(t, 3)];
                if (!ts.enabled || ts.muted)
                    continue;
                bool include = false;
                if (ch.mic)
                    include = ts.mic;
                else if (ch.desktop)
                    include = ts.desktop;
                else {
                    bool appMatch = ts.apps;
                    if (!appMatch && !ts.appNames.isEmpty()) {
                        for (const QString &assigned : ts.appNames) {
                            if (assigned.compare(ch.appName, Qt::CaseInsensitive) == 0
                                || assigned.compare(ch.nodeName, Qt::CaseInsensitive) == 0
                                || (!ch.node.appId.isEmpty()
                                    && assigned.compare(ch.node.appId, Qt::CaseInsensitive) == 0)) {
                                appMatch = true;
                                break;
                            }
                        }
                    }
                    include = appMatch || (appAssignedDesktop && ts.desktop);
                }
                if (!include)
                    continue;
                const float g = float(gain * std::clamp(ts.volume, 0.0, 2.0));
                if (g <= 0.0001f)
                    continue;
                float *dst = m_mix[p][t].data();
                for (int i = 0; i < frames * 2; ++i)
                    dst[i] += source[size_t(i)] * g;
            }

            // Input monitoring: push the processed microphone once. The main
            // thread owns the pw-cat playback stream.
            if (ch.mic) {
                const bool recWants = profiles[0]->micEnabled && !profiles[0]->micMuted
                                      && profiles[0]->micMonitor;
                const bool streamWants = profiles[1]->micEnabled && !profiles[1]->micMuted
                                         && profiles[1]->micMonitor;
                const bool matchesMic = ch.nodeName == prof.micNode
                                        || prof.extraMics.contains(ch.nodeName);
                if (matchesMic
                    && ((p == 0 && recWants) || (p == 1 && !recWants && streamWants))) {
                    const float mg = float(std::clamp(prof.micVolume * prof.micMonitorVolume, 0.0, 2.0));
                    std::vector<float> mon(size_t(frames) * 2);
                    for (int i = 0; i < frames * 2; ++i)
                        mon[size_t(i)] = source[size_t(i)] * mg;
                    m_monitorBus.push(mon.data(), frames, 1.0f);
                }
            }
        }
    }
    for (int p = 0; p < 2; ++p)
        for (int t = 0; t < kTracks; ++t)
            m_buses[p][t].push(m_mix[p][t].data(), frames, 1.0f);
}

void AudioEngine::clear(AudioProfileKind kind)
{
    const int k = int(kind);
    if (k < 0 || k > 1)
        return;
    // Only this mix's track buses hold the queued backlog from before the
    // session, so only they need to go. The source rings are shared with the
    // other mix and the mixer drains them every tick; a ring tail can still
    // reach the new session, but that is the latest capture buffer, not old
    // pre-roll. Clearing the rings would cut a stream that is already running.
    for (auto &bus : m_buses[k])
        bus.clear();
    m_micProcessor[k].reset();
}

int AudioEngine::read(AudioProfileKind kind, int track, float *dst, int frames)
{
    if (track < 0 || track >= kTracks)
        return 0;
    return m_buses[int(kind)][track].pop(dst, frames);
}

int AudioEngine::available(AudioProfileKind kind, int track) const
{
    if (track < 0 || track >= kTracks)
        return 0;
    return m_buses[int(kind)][track].available();
}

float AudioEngine::busLevel(AudioProfileKind kind, int track) const
{
    if (track < 0 || track >= kTracks)
        return 0.0f;
    return m_buses[int(kind)][track].level();
}

float AudioEngine::channelLevel(const QString &key) const
{
    std::lock_guard<std::mutex> lock(m_channelsMutex);
    auto it = m_channels.find(key);
    if (it != m_channels.end())
        return it->second->level.load();
    // Compatibility lookup by application node name: several streams can
    // share one node.name, so return the loudest open stream for that app.
    if (key.startsWith(QStringLiteral("app:"))) {
        const QString node = key.mid(4);
        float level = 0.0f;
        for (const auto &pair : m_channels) {
            const auto &ch = *pair.second;
            if (!ch.desktop && !ch.mic && ch.nodeName == node)
                level = std::max(level, ch.level.load());
        }
        return level;
    }
    return 0.0f;
}

QVector<QString> AudioEngine::channelKeys() const
{
    std::lock_guard<std::mutex> lock(m_channelsMutex);
    QVector<QString> keys;
    keys.reserve(int(m_channels.size()));
    for (const auto &pair : m_channels)
        keys.append(pair.first);
    return keys;
}

int AudioEngine::capturedChannelCount() const
{
    std::lock_guard<std::mutex> lock(m_channelsMutex);
    return int(m_channels.size());
}

} // namespace nb
