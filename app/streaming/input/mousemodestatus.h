#pragma once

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
    return absolute ? QCoreApplication::translate("MouseModeStatus",
                                                  "Absolute mouse mode is on. Press "
                                                  "Ctrl+Alt+Shift+M to switch to relative mouse.")
                    : QCoreApplication::translate("MouseModeStatus",
                                                  "Relative mouse mode is on. Press "
                                                  "Ctrl+Alt+Shift+M to switch to absolute mouse.");
}

// Sentence for in-stream notices. The first notice in a session teaches the
// toggle shortcut; later ones only name the active mode so that repeated
// toggles stay unobtrusive.
inline QString mouseModeNotice(bool absolute, bool& shortcutHintShown)
{
    if (shortcutHintShown) {
        return mouseMode(absolute);
    }
    shortcutHintShown = true;
    return mouseModeToast(absolute);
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
    return QCoreApplication::translate("MouseModeStatus",
                                       "Press Ctrl+Alt+Shift+O to open the overlay menu.");
}
}
