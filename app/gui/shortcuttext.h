#pragma once

#include <QKeySequence>
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
#include "settings/streamingpreferences.h"
#endif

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

// Shortcuts that the host interprets, such as the Sunshine video cursor
// toggle. Sunshine reads the modifiers that actually reach it, so with Mac key
// mapping enabled the hint must name the physical keys that are forwarded as
// Ctrl and Alt rather than the physical Ctrl and Alt keys themselves.
inline QString streamingForwarded(Qt::Key key)
{
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    const StreamingPreferences* prefs = StreamingPreferences::get();
    if (prefs->macKeyMappingEnabled) {
        // Qt reports the physical Control key as Meta on macOS and the Command
        // key as Control, so the display modifier for each physical key in the
        // mapping string is: 0 = Command, 1 = Option, 2 = Control.
        const int physical[] = { Qt::ControlModifier, Qt::AltModifier, Qt::MetaModifier };
        const QString mapping = prefs->macWindowsKeys;
        const int ctrl = mapping.left(3).indexOf('C');
        const int alt = mapping.left(3).indexOf('A');
        if (ctrl >= 0 && alt >= 0) {
            return QKeySequence(physical[ctrl] | physical[alt] | Qt::ShiftModifier | int(key))
                .toString(QKeySequence::NativeText);
        }
    }
#endif
    return streaming(key);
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
