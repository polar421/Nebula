// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlay/GlobalShortcuts.h"

#include <QAction>
#include <QCoreApplication>
#include <QKeySequence>
#include <QSet>

#ifdef NEBULA_HAVE_KGLOBALACCEL
#include <KGlobalAccel>
#endif

namespace nb {
namespace {

const QString kComponent = QStringLiteral("nebula");
const QString kToggleOverlay = QStringLiteral("toggle_overlay");
const QString kToggleRecording = QStringLiteral("toggle_recording");
const QString kToggleStreaming = QStringLiteral("toggle_streaming");
const QString kScreenshot = QStringLiteral("screenshot");
const QString kToggleReplay = QStringLiteral("toggle_replay");

bool isKdeDesktop()
{
    const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP");
    return desktop.contains(QStringLiteral("KDE"), Qt::CaseInsensitive)
           || qEnvironmentVariableIsSet("KDE_FULL_SESSION");
}

} // namespace

GlobalShortcuts::GlobalShortcuts(QObject *parent)
    : QObject(parent)
{
}

GlobalShortcuts::~GlobalShortcuts() = default;

QStringList GlobalShortcuts::ids()
{
    return {kToggleOverlay, kToggleRecording, kToggleStreaming, kScreenshot, kToggleReplay};
}

QString GlobalShortcuts::label(const QString &id)
{
    if (id == kToggleOverlay)
        return QStringLiteral("Toggle overlay");
    if (id == kToggleRecording)
        return QStringLiteral("Start or stop recording");
    if (id == kToggleStreaming)
        return QStringLiteral("Start or stop streaming");
    if (id == kScreenshot)
        return QStringLiteral("Take a screenshot");
    if (id == kToggleReplay)
        return QStringLiteral("Toggle instant replay");
    return id;
}

QString GlobalShortcuts::defaultFor(const QString &id)
{
    const OverlaySettings d;
    if (id == kToggleOverlay)
        return d.toggleOverlay;
    if (id == kToggleRecording)
        return d.toggleRecording;
    if (id == kToggleStreaming)
        return d.toggleStreaming;
    if (id == kScreenshot)
        return d.screenshot;
    if (id == kToggleReplay)
        return d.toggleReplay;
    return {};
}

bool GlobalShortcuts::init(QString *error)
{
#ifdef NEBULA_HAVE_KGLOBALACCEL
    if (!isKdeDesktop()) {
        m_backend = QStringLiteral("Unavailable (needs KDE KGlobalAccel)");
        if (error)
            *error = QStringLiteral("Global shortcuts need KDE Plasma with KGlobalAccel. "
                                    "The desktop portal GlobalShortcuts backend is not enabled.");
        return false;
    }

    for (const QString &id : ids()) {
        auto *a = new QAction(label(id), this);
        a->setObjectName(id);
        a->setProperty("componentName", kComponent);
        a->setProperty("componentDisplayName", QStringLiteral("Nebula"));
        a->setProperty("defaultShortcut", defaultFor(id));
        const QKeySequence def(defaultFor(id), QKeySequence::PortableText);
        if (!def.isEmpty())
            KGlobalAccel::self()->setDefaultShortcut(a, {def}, KGlobalAccel::NoAutoloading);
        const QList<QKeySequence> current = KGlobalAccel::self()->shortcut(a);
        if (!current.isEmpty())
            m_seqs.insert(id, current.first().toString(QKeySequence::PortableText));
        connect(a, &QAction::triggered, this, [this, id]() { emit activated(id); });
        m_actions.insert(id, a);
    }
    m_available = true;
    m_backend = QStringLiteral("KGlobalAccel (KDE)");
    return true;
#else
    Q_UNUSED(error)
    m_backend = QStringLiteral("Unavailable (built without KGlobalAccel)");
    return false;
#endif
}

QAction *GlobalShortcuts::action(const QString &id) const
{
    return m_actions.value(id, nullptr);
}

QString GlobalShortcuts::get(const QString &id) const
{
    return m_seqs.value(id);
}

bool GlobalShortcuts::validate(const QHash<QString, QString> &values, QString *error) const
{
    if (!m_available) {
        if (error)
            *error = QStringLiteral("Global shortcuts are not available on this desktop.");
        return false;
    }
    QHash<QString, QString> normalized;
    for (const QString &id : ids()) {
        const QString text = values.value(id).trimmed();
        if (text.isEmpty()) {
            if (defaultFor(id).isEmpty())
                continue;
            if (error)
                *error = QStringLiteral("A shortcut is required for %1. Use Reset to restore the default.")
                             .arg(label(id));
            return false;
        }
        const QKeySequence seq(text, QKeySequence::PortableText);
        if (seq.isEmpty()) {
            if (error)
                *error = QStringLiteral("That key combination cannot be used for %1.").arg(label(id));
            return false;
        }
        const int key = seq[0].key();
        const Qt::KeyboardModifiers mods = seq[0].keyboardModifiers();
        if (!(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
            && key != Qt::Key_Print && key != Qt::Key_SysReq) {
            if (error)
                *error = QStringLiteral("Use Ctrl, Alt or Meta in the shortcut for %1.").arg(label(id));
            return false;
        }
        normalized.insert(id, seq.toString(QKeySequence::PortableText));
    }
    const QStringList keys = normalized.keys();
    for (int i = 0; i < keys.size(); ++i) {
        for (int j = i + 1; j < keys.size(); ++j) {
            if (normalized.value(keys.at(i)) == normalized.value(keys.at(j))) {
                if (error)
                    *error = QStringLiteral("Shortcut conflict: %1 and %2 both use %3.")
                                 .arg(label(keys.at(i)), label(keys.at(j)), normalized.value(keys.at(i)));
                return false;
            }
        }
    }
#ifdef NEBULA_HAVE_KGLOBALACCEL
    for (auto it = normalized.constBegin(); it != normalized.constEnd(); ++it) {
        const QKeySequence seq(it.value(), QKeySequence::PortableText);
        for (const KGlobalShortcutInfo &info : KGlobalAccel::globalShortcutsByKey(seq)) {
            if (info.componentUniqueName() == kComponent)
                continue;
            const QString owner = info.componentFriendlyName().isEmpty()
                                      ? info.componentUniqueName()
                                      : info.componentFriendlyName();
            if (error)
                *error = QStringLiteral("Shortcut conflict: %1 is used by %2: %3.")
                             .arg(it.value(), owner, info.friendlyName());
            return false;
        }
    }
#endif
    return true;
}

QString GlobalShortcuts::conflictFor(const QString &sequence, const QString &ignoreId) const
{
    const QKeySequence seq(sequence, QKeySequence::PortableText);
    if (seq.isEmpty())
        return {};
    for (auto it = m_seqs.constBegin(); it != m_seqs.constEnd(); ++it) {
        if (it.key() == ignoreId)
            continue;
        if (QKeySequence(it.value(), QKeySequence::PortableText) == seq)
            return QStringLiteral("Nebula: %1").arg(label(it.key()));
    }
#ifdef NEBULA_HAVE_KGLOBALACCEL
    for (const KGlobalShortcutInfo &info : KGlobalAccel::globalShortcutsByKey(seq)) {
        if (info.componentUniqueName() == kComponent)
            continue;
        const QString owner = info.componentFriendlyName().isEmpty()
                                  ? info.componentUniqueName()
                                  : info.componentFriendlyName();
        return QStringLiteral("%1: %2").arg(owner, info.friendlyName());
    }
#endif
    return {};
}

bool GlobalShortcuts::set(const QString &id, const QString &sequence, QString *error)
{
    QAction *a = action(id);
    if (!a) {
        if (error)
            *error = QStringLiteral("Unknown shortcut id: %1").arg(id);
        return false;
    }
    if (!m_available) {
        if (error)
            *error = QStringLiteral("Global shortcuts are not available on this desktop.");
        return false;
    }
    const QString normalized = sequence.trimmed();
    if (normalized.isEmpty()) {
        if (!defaultFor(id).isEmpty()) {
            if (error)
                *error = QStringLiteral("A shortcut is required for %1. Use Reset to restore the default.")
                             .arg(label(id));
            return false;
        }
#ifdef NEBULA_HAVE_KGLOBALACCEL
        KGlobalAccel::self()->removeAllShortcuts(a);
#endif
        m_seqs.remove(id);
        return true;
    }
    const QKeySequence seq(normalized, QKeySequence::PortableText);
    if (seq.isEmpty()) {
        if (error)
            *error = QStringLiteral("That key combination cannot be used.");
        return false;
    }
    const int key = seq[0].key();
    const Qt::KeyboardModifiers mods = seq[0].keyboardModifiers();
    if (!(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        && key != Qt::Key_Print && key != Qt::Key_SysReq) {
        if (error)
            *error = QStringLiteral("Use Ctrl, Alt or Meta in the shortcut for %1.").arg(label(id));
        return false;
    }
    const QString conflict = conflictFor(normalized, id);
    if (!conflict.isEmpty()) {
        if (error)
            *error = QStringLiteral("Shortcut conflict with %1.").arg(conflict);
        return false;
    }
#ifdef NEBULA_HAVE_KGLOBALACCEL
    if (!KGlobalAccel::self()->setShortcut(a, {seq}, KGlobalAccel::NoAutoloading)) {
        if (error)
            *error = QStringLiteral("KDE refused the global shortcut. It may be reserved by the system.");
        return false;
    }
#endif
    m_seqs.insert(id, normalized);
    return true;
}

bool GlobalShortcuts::reset(const QString &id, QString *error)
{
    const QString def = defaultFor(id);
    if (def.isEmpty()) {
        if (error)
            *error = QStringLiteral("This action has no default shortcut.");
        return false;
    }
    return set(id, def, error);
}

bool GlobalShortcuts::apply(const OverlaySettings &settings, QString *error)
{
    const QHash<QString, QString> wanted{
        {kToggleOverlay, settings.toggleOverlay},
        {kToggleRecording, settings.toggleRecording},
        {kToggleStreaming, settings.toggleStreaming},
        {kScreenshot, settings.screenshot},
        {kToggleReplay, settings.toggleReplay},
    };
    QStringList failures;
    for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it) {
        QString reason;
        if (!set(it.key(), it.value(), &reason))
            failures << QStringLiteral("%1: %2").arg(label(it.key()), reason);
    }
    if (!failures.isEmpty()) {
        if (error)
            *error = failures.join(QStringLiteral("; "));
        return false;
    }
    return true;
}

} // namespace nb
