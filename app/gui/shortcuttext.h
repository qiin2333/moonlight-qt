#pragma once

#include <QKeySequence>

namespace ShortcutText {
inline QString streaming(Qt::Key key)
{
    // SDL's Ctrl is the physical Control key, which Qt calls Meta on macOS.
#ifdef Q_OS_MACOS
    constexpr auto control = Qt::MetaModifier;
#else
    constexpr auto control = Qt::ControlModifier;
#endif
    return QKeySequence(int(control | Qt::AltModifier | Qt::ShiftModifier) | int(key))
        .toString(QKeySequence::NativeText);
}

inline QString switchApplications()
{
#ifdef Q_OS_MACOS
    constexpr auto modifier = Qt::ControlModifier;
#else
    constexpr auto modifier = Qt::AltModifier;
#endif
    return QKeySequence(int(modifier) | int(Qt::Key_Tab)).toString(QKeySequence::NativeText);
}
}
