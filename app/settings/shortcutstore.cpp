#include "shortcutstore.h"
#include "shortcutbindings.h"

#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLockFile>
#include <QSettings>
#include <QDir>

namespace {
#ifdef Q_OS_MACOS
const QString storageKey = QStringLiteral("shortcuts/v1/mac");
#elif defined(Q_OS_WIN)
const QString storageKey = QStringLiteral("shortcuts/v1/windows");
#else
const QString storageKey = QStringLiteral("shortcuts/v1/unix");
#endif

bool isStream(const QString& id)
{
    return id.size() == 1;
}

QString portable(const QKeySequence& key)
{
    return key.toString(QKeySequence::PortableText);
}

bool overlaps(const QString& a, const QString& b)
{
    if (isStream(a) != isStream(b))
        return false;
    // The host list and settings page are mutually exclusive.
    const auto listOnly = [](const QString& id) {
        return id == "new" || id == "settings";
    };
    const auto settingsOnly = [](const QString& id) {
        return id == "search" || id == "find";
    };
    return !(listOnly(a) && settingsOnly(b)) && !(listOnly(b) && settingsOnly(a));
}

bool isHostKey(const QKeySequence& sequence, ShortcutStore::HostSequence hostSequence)
{
    if (sequence.isEmpty())
        return false;
    const auto key = Qt::Key(ShortcutBindings::fromSequence(sequence).key);
    return (key == Qt::Key_N || key == Qt::Key_V || (key >= Qt::Key_F1 && key <= Qt::Key_F13)) &&
           sequence == hostSequence(key);
}
}

ShortcutStore::ShortcutStore(const QVariantList& streamRows, HostSequence hostSequence,
                             QObject* parent)
    : QObject(parent), m_HostSequence(hostSequence)
{
    for (const auto& entry : streamRows) {
        const auto row = entry.toMap();
        const QString id = row.value("action").toString();
        if (isStream(id))
            m_Titles.insert(id, row.value("title").toString());
    }
    m_Titles.insert("O", "Toggle overlay menu");
    for (const auto& id : m_Titles.keys())
        m_Defaults[id] = { ShortcutBindings::sequence(
            ShortcutBindings::standard(id.at(0).unicode())) };
    m_Defaults["new"] = QKeySequence::keyBindings(QKeySequence::New);
    m_Defaults["help"] = QKeySequence::keyBindings(QKeySequence::HelpContents);
    m_Defaults["settings"] = QKeySequence::keyBindings(QKeySequence::Preferences);
    m_Defaults["search"] = { QKeySequence(Qt::CTRL | Qt::Key_K) };
    m_Defaults["find"] = { QKeySequence(Qt::CTRL | Qt::Key_F) };

    m_Raw = QSettings().value(storageKey).toByteArray();
    const auto object = QJsonDocument::fromJson(m_Raw).object();
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (m_Defaults.contains(it.key()) && it.value().isString())
            m_Values.insert(it.key(), it.value().toString());
    }
    if (!valid(m_Values))
        m_Values.clear();
    publish();
}

QString ShortcutStore::title(const QString& id) const
{
    if (id == "new")
        return QCoreApplication::translate("main", "Add PC manually");
    if (id == "help")
        return QCoreApplication::translate("main", "Help");
    if (id == "settings")
        return QCoreApplication::translate("main", "Settings");
    if (id == "search")
        return QCoreApplication::translate("SettingsView", "Search settings...");
    if (id == "find")
        return QCoreApplication::translate("ShortcutFilterBar", "Search shortcuts");
    return QCoreApplication::translate("ShortcutReference",
                                       m_Titles.value(id).toUtf8().constData());
}

ShortcutStore::Keys ShortcutStore::keys(const QString& id, const Overrides& values) const
{
    if (!values.contains(id))
        return m_Defaults.value(id);
    if (values.value(id) == "disabled")
        return {};
    return { QKeySequence::fromString(values.value(id), QKeySequence::PortableText) };
}

QString ShortcutStore::text(const QString& id) const
{
    return keys(id, m_Values).value(0).toString(QKeySequence::NativeText);
}

QString ShortcutStore::defaultText(const QString& id) const
{
    return m_Defaults.value(id).value(0).toString(QKeySequence::NativeText);
}

QVariantMap ShortcutStore::labels() const
{
    QVariantMap result;
    for (const auto& id : m_Defaults.keys())
        result.insert(id, text(id));
    return result;
}

QVariantMap ShortcutStore::sequences() const
{
    QVariantMap result;
    for (const auto& id : m_Defaults.keys()) {
        if (isStream(id))
            continue;
        QVariantList list;
        for (const auto& key : keys(id, m_Values))
            list.append(portable(key));
        result.insert(id, list);
    }
    return result;
}

QVariantMap ShortcutStore::modified() const
{
    QVariantMap result;
    for (const auto& id : m_Values.keys())
        result.insert(id, true);
    return result;
}

bool ShortcutStore::canClear(const QString& id) const
{
    return m_Defaults.contains(id) && id != "Q" && id != "Z";
}

QString ShortcutStore::hostConflict(int key) const
{
    const auto host = m_HostSequence(Qt::Key(key));
    for (const auto& id : m_Titles.keys()) {
        if (keys(id, m_Values).contains(host))
            return id;
    }
    return {};
}

QString ShortcutStore::validate(const QString& id, const QString& value) const
{
    if (!m_Defaults.contains(id))
        return tr("Unknown action.");
    if (value == "default" || (value == "disabled" && canClear(id)))
        return {};
    const auto seq = QKeySequence::fromString(value, QKeySequence::PortableText);
    if (!seq.isEmpty() && m_Defaults.value(id).value(0) == seq && portable(seq) == value)
        return {};
    const auto key = ShortcutBindings::fromSequence(seq);
    const auto mods = key.mods;
    const bool letter = key.key >= Qt::Key_A && key.key <= Qt::Key_Z;
    const bool function = key.key >= Qt::Key_F1 && key.key <= Qt::Key_F24;
    const auto allowed =
        Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier;
    if (seq.count() != 1 || portable(seq) != value || (mods & ~allowed) || (!letter && !function))
        return tr("Use a letter with a modifier, or F1–F24.");
    if ((letter || !canClear(id) || id == "E") && !(mods & ~Qt::ShiftModifier))
        return tr("Add Ctrl, Alt or Meta to this shortcut.");
    if ((key.key == Qt::Key_F4 && mods == Qt::AltModifier)
#ifdef Q_OS_MACOS
        || (key.key == Qt::Key_Q && mods == Qt::MetaModifier)
#elif defined(Q_OS_WIN)
        || (key.key == Qt::Key_L && mods == Qt::MetaModifier)
#endif
        || (!isStream(id) && mods == ShortcutBindings::swapMacModifiers(Qt::ControlModifier) &&
            QStringLiteral("ACVXYZ").contains(QChar(key.key))))
        return tr("This shortcut is reserved. Choose another one.");
    return {};
}

bool ShortcutStore::valid(const Overrides& values) const
{
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (!validate(it.key(), it.value()).isEmpty() || it.value() == "default")
            return false;
        for (const auto& other : m_Defaults.keys()) {
            if (other == it.key() || !overlaps(it.key(), other))
                continue;
            for (const auto& key : keys(it.key(), values)) {
                if (keys(other, values).contains(key))
                    return false;
            }
        }
    }
    return true;
}

ShortcutStore::Plan ShortcutStore::plan(const QString& id, const QString& value) const
{
    Plan result;
    result.next = m_Values;
    result.error = validate(id, value);
    if (!result.error.isEmpty())
        return result;

    if (value == "default" ||
        (value != "disabled" && value == portable(m_Defaults.value(id).value(0))))
        result.next.remove(id);
    else
        result.next[id] = value;
    for (const auto& other : m_Defaults.keys()) {
        if (other == id || !overlaps(id, other))
            continue;
        for (const auto& key : keys(id, result.next)) {
            if (!keys(other, result.next).contains(key))
                continue;
            if (!result.conflict.isEmpty() && result.conflict != other) {
                result.error = tr("Several actions use these keys. Change them separately.");
                return result;
            }
            result.conflict = other;
        }
    }
    if (!result.conflict.isEmpty()) {
        const QString& other = result.conflict;
        auto test = result.next;
        test[other] = "disabled";
        result.replace = valid(test);
        const auto old = keys(id, m_Values);
        if (old.size() == 1 && keys(other, m_Values).size() == 1) {
            if (old == m_Defaults.value(other))
                test.remove(other);
            else
                test[other] = portable(old.first());
            result.swap = valid(test);
            if (result.swap)
                result.next = test;
        }
    }
    return result;
}

QVariantMap ShortcutStore::preview(const QString& id, const QString& value) const
{
    const auto p = plan(id, value);
    QString warning;
    if (isStream(id) && isHostKey(keys(id, p.next).value(0), m_HostSequence))
        warning = tr("Moonlight will intercept this Sunshine shortcut.");
    return { { "error", p.error },
             { "conflict", p.conflict.isEmpty() ? QString() : title(p.conflict) },
             { "canSwap", p.swap },
             { "canReplace", p.replace },
             { "warning", warning },
             { "changed", p.next != m_Values } };
}

QString ShortcutStore::apply(const QString& id, const QString& value, const QString& mode)
{
    auto p = plan(id, value);
    if (!p.error.isEmpty())
        return p.error;
    if (mode == "replace" && p.replace)
        p.next[p.conflict] = "disabled";
    else if (!(mode == "swap" && p.swap) && !(mode == "save" && p.conflict.isEmpty()))
        return tr("Resolve the conflict before saving.");
    return commit(p.next);
}

QString ShortcutStore::resetAll()
{
    return commit({});
}

QString ShortcutStore::undo()
{
    return m_CanUndo ? commit(m_Previous, false) : QString();
}

void ShortcutStore::publish()
{
    QHash<int, ShortcutBindings::Chord> table;
    for (const auto& id : m_Values.keys()) {
        if (isStream(id))
            table.insert(id.at(0).unicode(),
                         ShortcutBindings::fromSequence(keys(id, m_Values).value(0)));
    }
    {
        QWriteLocker locker(&ShortcutBindings::bindingLock);
        ShortcutBindings::overrides.swap(table);
    }
    Q_EMIT bindingsChanged();
}

QString ShortcutStore::commit(const Overrides& values, bool allowUndo)
{
    if (!valid(values))
        return tr("Resolve the conflict before saving.");
    const auto failure = tr("Could not save shortcuts. Please try again.");
    QSettings settings;
    QLockFile lock(QDir::temp().filePath(
        QStringLiteral("moonlight-shortcuts-%1.lock").arg(qHash(settings.fileName(), 0))));
    if (!lock.tryLock(250))
        return failure;
    settings.sync();
    if (settings.value(storageKey).toByteArray() != m_Raw)
        return tr("Shortcuts changed in another window. Restart Moonlight before editing.");
    auto object = QJsonDocument::fromJson(m_Raw).object();
    for (const auto& id : m_Defaults.keys())
        object.remove(id);
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        object.insert(it.key(), it.value());
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    settings.setValue(storageKey, bytes);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        settings.setValue(storageKey, m_Raw);
        return failure;
    }
    m_Raw = bytes;
    if (allowUndo)
        m_Previous = m_Values;
    m_CanUndo = allowUndo;
    m_Values = values;
    publish();
    return {};
}

QVariantMap ShortcutStore::compose(const QString& key, int physicalModifiers) const
{
    const auto base = QKeySequence::fromString(key, QKeySequence::PortableText);
    if (base.isEmpty())
        return {};
    const auto seq = ShortcutBindings::sequence(
        { ShortcutBindings::fromSequence(base).key, Qt::KeyboardModifiers(physicalModifiers) });
    return { { "value", portable(seq) }, { "label", seq.toString(QKeySequence::NativeText) } };
}

void ShortcutStore::beginCapture()
{
    endCapture();
    m_Window = QGuiApplication::focusWindow();
    if (!m_Window) {
        Q_EMIT captured({}, {}, tr("Click to record again."));
        return;
    }
    m_Window->installEventFilter(this);
}

void ShortcutStore::endCapture()
{
    if (m_Window)
        m_Window->removeEventFilter(this);
    m_Window.clear();
    m_HeldKey = 0;
    m_Pending = {};
}

bool ShortcutStore::eventFilter(QObject* target, QEvent* event)
{
    if (target != m_Window)
        return false;
    if (event->type() == QEvent::FocusOut || event->type() == QEvent::WindowDeactivate) {
        endCapture();
        Q_EMIT captured({}, {}, tr("Click to record again."));
        return false;
    }
    if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress &&
        event->type() != QEvent::KeyRelease)
        return false;

    auto* input = static_cast<QKeyEvent*>(event);
    const int key = input->key();
    if (key == Qt::Key_Escape || key == Qt::Key_Tab || key == Qt::Key_Backtab ||
        key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space ||
        key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Left || key == Qt::Key_Right)
        return false;
    input->accept();
    if (event->type() == QEvent::ShortcutOverride || input->isAutoRepeat())
        return true;
    if (event->type() == QEvent::KeyPress &&
        (key == Qt::Key_AltGr || input->modifiers().testFlag(Qt::GroupSwitchModifier)
#ifdef Q_OS_WIN
         || (key == Qt::Key_Alt && input->nativeScanCode() == 0x138 &&
             input->modifiers().testFlag(Qt::ControlModifier))
#endif
             )) {
        endCapture();
        Q_EMIT captured({}, {}, tr("This shortcut is reserved. Choose another one."));
        return true;
    }
    if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt ||
        key == Qt::Key_Meta) {
        if (!m_HeldKey) {
            // Format with a placeholder so Qt supplies native modifier ordering and symbols.
            auto label = QKeySequence(int(input->modifiers()) | Qt::Key_A)
                             .toString(QKeySequence::NativeText);
            label.chop(1);
            Q_EMIT recordingText(label);
        }
        return true;
    }
    if (event->type() == QEvent::KeyPress && !m_HeldKey) {
        m_HeldKey = key;
        m_Pending = QKeySequence(int(input->modifiers()) | key);
        Q_EMIT recordingText(m_Pending.toString(QKeySequence::NativeText));
    } else if (event->type() == QEvent::KeyRelease && m_HeldKey && key == m_HeldKey) {
        const auto seq = m_Pending;
        endCapture();
        Q_EMIT captured(portable(seq), seq.toString(QKeySequence::NativeText), {});
    }
    return true;
}
