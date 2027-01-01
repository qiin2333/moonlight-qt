#pragma once

#include <QKeySequence>
#include <QString>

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
// toggle. Sunshine reads the modifiers that actually reach it, so the hint
// must name the physical keys that are forwarded as Ctrl and Alt. Mac key
// mapping (Apple Silicon) and "Swap Alt and Win keys" both change which
// physical keys those are.
inline QKeySequence forwardedSequence(Qt::Key key, bool swapWinAltKeys,
                                      bool macKeyMappingEnabled = false,
                                      const QString& macWindowsKeys = QString())
{
    // Qt reports the physical Control key as Meta on macOS and the Command
    // key as Control; Option is Alt. These are the physical Control, Win and
    // Alt keys in Qt's vocabulary.
#ifdef Q_OS_MACOS
    constexpr auto controlKey = Qt::MetaModifier;
    constexpr auto winKey = Qt::ControlModifier;
#else
    constexpr auto controlKey = Qt::ControlModifier;
    constexpr auto winKey = Qt::MetaModifier;
#endif

#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    if (macKeyMappingEnabled) {
        // Index 0 = Command, 1 = Option, 2 = Control in the mapping string.
        const int physical[] = { winKey, Qt::AltModifier, controlKey };
        const int ctrl = macWindowsKeys.left(3).indexOf('C');
        const int alt = macWindowsKeys.left(3).indexOf('A');
        if (ctrl >= 0 && alt >= 0) {
            return QKeySequence(physical[ctrl] | physical[alt] | Qt::ShiftModifier | int(key));
        }
    }
#else
    Q_UNUSED(macKeyMappingEnabled)
    Q_UNUSED(macWindowsKeys)
#endif

    if (swapWinAltKeys) {
        // With the swap on, Alt reaches the host from the physical Win key
        // instead of the Alt key (while system key capture is active).
        return QKeySequence(int(controlKey | winKey | Qt::ShiftModifier) | int(key));
    }
    return QKeySequence(int(controlKey | Qt::AltModifier | Qt::ShiftModifier) | int(key));
}

// Same, using the current streaming preferences. Defined in shortcuttext.cpp so
// that this header stays free of the preferences (and QQmlEngine) dependency.
QKeySequence forwardedSequence(Qt::Key key);
inline QString streamingForwarded(Qt::Key key)
{
    return forwardedSequence(key).toString(QKeySequence::NativeText);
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
