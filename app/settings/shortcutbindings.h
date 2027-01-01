#pragma once

#include <QHash>
#include <QKeySequence>
#include <QReadWriteLock>

namespace ShortcutBindings {
// Physical modifiers. Qt swaps Control and Meta on macOS, SDL does not.
struct Chord
{
    int key;
    Qt::KeyboardModifiers mods;
};

inline Qt::KeyboardModifiers swapMacModifiers(Qt::KeyboardModifiers mods)
{
#ifdef Q_OS_MACOS
    if (mods.testFlag(Qt::ControlModifier) != mods.testFlag(Qt::MetaModifier))
        mods ^= Qt::ControlModifier | Qt::MetaModifier;
#endif
    return mods;
}

inline QKeySequence sequence(Chord chord)
{
    return chord.key ? QKeySequence(int(swapMacModifiers(chord.mods)) | chord.key) : QKeySequence();
}

inline Chord fromSequence(const QKeySequence& sequence)
{
    if (sequence.isEmpty())
        return { 0, {} };
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const auto combination = sequence[0];
    return { int(combination.key()), swapMacModifiers(combination.keyboardModifiers()) };
#else
    const int combined = sequence[0];
    constexpr int mask = int(Qt::KeyboardModifierMask);
    return { combined & ~mask, swapMacModifiers(Qt::KeyboardModifiers(combined & mask)) };
#endif
}

inline Chord standard(int key)
{
    return { key, Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier };
}

// Keep this small read-only interface usable by the standalone overlay tests.
inline QReadWriteLock bindingLock;
inline QHash<int, Chord> overrides;

inline Chord stream(int key)
{
    QReadLocker locker(&bindingLock);
    return overrides.value(key, standard(key));
}

inline QString streamText(int key)
{
    return sequence(stream(key)).toString(QKeySequence::NativeText);
}
}
