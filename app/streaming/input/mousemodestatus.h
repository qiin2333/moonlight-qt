#pragma once

#include "gui/shortcuttext.h"

#include <QCoreApplication>
#include <QString>

// Shared by the streaming menu and notifications so both describe the same
// client selection. These labels do not imply that the host cursor is visible.
namespace MouseModeStatus {
inline QString mouseMode(bool absolute)
{
    return absolute ? QCoreApplication::translate("MouseModeStatus", "Mouse mode: Absolute")
                    : QCoreApplication::translate("MouseModeStatus", "Mouse mode: Relative");
}

// Toast/warning sentence that names the active mode and gives the toggle
// shortcut, so the next action is always obvious.
inline QString mouseModeToast(bool absolute)
{
    return absolute ? QCoreApplication::translate(
                          "MouseModeStatus",
                          "Absolute mouse mode is on. Press %1 to switch to relative mouse.")
                          .arg(ShortcutText::streaming(Qt::Key_M))
                    : QCoreApplication::translate(
                          "MouseModeStatus",
                          "Relative mouse mode is on. Press %1 to switch to absolute mouse.")
                          .arg(ShortcutText::streaming(Qt::Key_M));
}

inline QString cursorMode(bool local)
{
    return local ? QCoreApplication::translate("MouseModeStatus", "Cursor: Local")
                 : QCoreApplication::translate("MouseModeStatus", "Cursor: Host video");
}

inline bool takeOverlayShortcutHint(bool relative, bool overlayEnabled, bool& alreadyShown)
{
    if (!relative || !overlayEnabled || alreadyShown) {
        return false;
    }
    alreadyShown = true;
    return true;
}

inline QString overlayShortcutHint()
{
    return QCoreApplication::translate("MouseModeStatus", "Press %1 to open the overlay menu.")
        .arg(ShortcutText::streaming(Qt::Key_O));
}
}
