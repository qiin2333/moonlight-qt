#include "streaming/session.h"

#include <Limelight.h>
#include "SDL_compat.h"
#include "gui/shortcuttext.h"
#include "settings/shortcutbindings.h"
#include "keyboardstate.h"
#include "mackeymapping.h"
#include "mousemodestatus.h"

#define VK_0 0x30
#define VK_A 0x41

// These are real Windows VK_* codes
#ifndef VK_F1
#define VK_F1 0x70
#define VK_F13 0x7C
#define VK_NUMPAD0 0x60
#endif

namespace {
struct StreamingShortcut
{
    SdlInputHandler::KeyCombo action;
    Qt::Key letter;
    const char* title;
    const char* description = nullptr;
    bool requiresDesktop = false;
};

using Input = SdlInputHandler;
constexpr StreamingShortcut k_StreamingShortcuts[] = {
    { Input::KeyComboQuit, Qt::Key_Q, QT_TRANSLATE_NOOP("ShortcutReference", "Disconnect stream") },
    { Input::KeyComboUngrabInput, Qt::Key_Z,
      QT_TRANSLATE_NOOP("ShortcutReference", "Toggle mouse capture"), nullptr, true },
    { Input::KeyComboToggleFullScreen, Qt::Key_X,
      QT_TRANSLATE_NOOP("ShortcutReference", "Toggle fullscreen"), nullptr, true },
    { Input::KeyComboToggleStatsOverlay, Qt::Key_S,
      QT_TRANSLATE_NOOP("ShortcutReference", "Toggle performance stats") },
    { Input::KeyComboToggleMouseMode, Qt::Key_M,
      QT_TRANSLATE_NOOP("ShortcutReference", "Switch relative and absolute mouse modes") },
    { Input::KeyComboToggleCursorHide, Qt::Key_C,
      QT_TRANSLATE_NOOP("ShortcutReference", "Toggle local rendering of the host cursor"),
      QT_TRANSLATE_NOOP("ShortcutReference", "Requires absolute mouse mode.") },
    { Input::KeyComboToggleMinimize, Qt::Key_D,
      QT_TRANSLATE_NOOP("ShortcutReference", "Minimize stream window"), nullptr, true },
    { Input::KeyComboPasteText, Qt::Key_V,
      QT_TRANSLATE_NOOP("ShortcutReference", "Type clipboard text on the host") },
    { Input::KeyComboTogglePointerRegionLock, Qt::Key_L,
      QT_TRANSLATE_NOOP("ShortcutReference", "Toggle pointer region lock"),
      QT_TRANSLATE_NOOP("ShortcutReference", "Requires absolute mouse mode.") },
    { Input::KeyComboQuitAndExit, Qt::Key_E,
      QT_TRANSLATE_NOOP("ShortcutReference", "Disconnect and quit Moonlight") },
    { Input::KeyComboToggleKeyboardGrab, Qt::Key_K,
      QT_TRANSLATE_NOOP("ShortcutReference", "Toggle system shortcut capture"), nullptr, true },
    { Input::KeyComboOverlayMenu, Qt::Key_O, nullptr },
};
static_assert(sizeof(k_StreamingShortcuts) / sizeof(k_StreamingShortcuts[0]) == Input::KeyComboMax);
}

SdlInputHandler::ShortcutSnapshot SdlInputHandler::shortcutSnapshot()
{
    ShortcutSnapshot result;
    for (const auto& shortcut : k_StreamingShortcuts) {
        const auto chord = ShortcutBindings::stream(shortcut.letter);
        result.bindings.append(
            { shortcut.action, shortcut.letter, chord.key, chord.mods, shortcut.requiresDesktop });
        result.text.insert(shortcut.letter,
                           ShortcutBindings::sequence(chord).toString(QKeySequence::NativeText));
    }
    return result;
}

QVariantList SdlInputHandler::streamingKeyboardShortcuts(bool hasDesktopEnvironment)
{
    QVariantList rows;
    for (const auto& shortcut : k_StreamingShortcuts) {
        // The overlay menu has its own settings row.
        if (shortcut.action == KeyComboOverlayMenu ||
            (shortcut.requiresDesktop && !hasDesktopEnvironment)) {
            continue;
        }
        rows.append(QVariantMap{
            { QStringLiteral("action"), QString(QChar(ushort(shortcut.letter))) },
            { QStringLiteral("title"), QString::fromLatin1(shortcut.title) },
            { QStringLiteral("description"), QString::fromLatin1(shortcut.description) },
            { QStringLiteral("keys"), ShortcutBindings::streamText(shortcut.letter) },
        });
    }
    return rows;
}

void SdlInputHandler::performSpecialKeyCombo(KeyCombo combo)
{
    switch (combo) {
    case KeyComboQuit:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected quit key combo");

        // Push a quit event to the main loop
        SDL_Event event;
        event.type = SDL_QUIT;
        event.quit.timestamp = SDL_GetTicks();
        SDL_PushEvent(&event);
        break;

    case KeyComboUngrabInput:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected mouse capture toggle combo");

        // Stop handling future input
        setCaptureActive(!isCaptureActive());

        // Force raise all keys to ensure they aren't stuck,
        // since we won't get their key up events.
        raiseAllKeys();
        if (!Session::get()->m_ConnectionInterrupted && !Session::get()->isReconnecting()) {
            const bool captured = isCaptureActive();
            QString message =
                captured
                    ? QCoreApplication::translate("MouseModeStatus", "Mouse captured.")
                    : QCoreApplication::translate(
                          "MouseModeStatus", "Mouse released. Click the stream to resume control.");
            Session::get()->showStreamingToast(message);
        }
        break;

    case KeyComboToggleFullScreen:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected full-screen toggle combo");
        Session::s_ActiveSession->toggleFullscreen();

        // Force raise all keys just be safe across this full-screen/windowed
        // transition just in case key events get lost.
        raiseAllKeys();
        break;

    case KeyComboToggleStatsOverlay:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected stats toggle combo");

        // 主题化统计条接管热键切换（旧文本覆盖层仅作为兜底路径保留）。
        Session::get()->togglePerfStatsOverlay();
        break;

    case KeyComboToggleMouseMode: {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected mouse mode toggle combo");

        // Uncapture input
        setCaptureActive(false);

        // Toggle mouse mode
        m_MouseMode =
            StreamingPreferences::toggleMouseInputMode(m_MouseMode, m_LastAbsoluteMouseMode);
        const int cursorResult = synchronizeLocalCursorMode();

        // Recapture input
        setCaptureActive(true);
        showMouseModeNotification(true, cursorResult);
        break;
    }

    case KeyComboToggleCursorHide:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected show mouse combo");

        if (isAbsoluteMouseMode()) {
            m_MouseMode = StreamingPreferences::toggleMouseCursorMode(m_MouseMode);
            m_LastAbsoluteMouseMode = m_MouseMode;
            const int cursorResult = synchronizeLocalCursorMode();
            if (isCaptureActive()) {
                applyCapturedCursorState();
            }
            showMouseModeNotification(false, cursorResult);
        } else {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Cursor can only be shown in remote desktop mouse mode");
            if (!Session::get()->m_ConnectionInterrupted && !Session::get()->isReconnecting()) {
                Session::get()->showStreamingToast(
                    QCoreApplication::translate(
                        "MouseModeStatus", "Switch to absolute mouse mode to use a local cursor."),
                    3500);
            }
        }
        break;

    case KeyComboToggleMinimize:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected minimize combo");
        Session::s_ActiveSession->minimizeStreamingWindow();
        break;

    case KeyComboPasteText:
    {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected type clipboard text combo");

        char* text;
        if (SDL_HasClipboardText() && (text = SDL_GetClipboardText()) != nullptr) {
            // Sending both CR and LF will lead to two newlines in the destination for
            // each newline in the source, so we fix up any CRLFs into just a single LF.
            for (char* c = text; *c != 0; c++) {
                if (*c == '\r' && *(c + 1) == '\n') {
                    // We're using strlen() rather than strlen() - 1 since we need to add 1
                    // to copy the null terminator which is not included in strlen()'s count.
                    memmove(c, c + 1, strlen(c));
                }
            }

            KeyboardState::releasePasteModifiers(m_KeysDown, [](uint32_t state) {
                return LiSendKeyboardEvent2(KeyboardState::code(state), KEY_ACTION_UP,
                                            KeyboardState::extendedModifier(state),
                                            KeyboardState::flags(state));
            });
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
            MacKeyMapping::reconcileReleased(m_MacPhysicalKeysDown, m_KeysDown);
#endif
            // Send this text to the PC
            LiSendUtf8TextEvent(text, (unsigned int)strlen(text));

            // SDL_GetClipboardText() allocates, so we must free
            SDL_free((void*)text);
        }
        else {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "No text in clipboard to paste!");
        }
        break;
    }

    case KeyComboTogglePointerRegionLock:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected pointer region lock toggle combo");
        m_PointerRegionLockActive = !m_PointerRegionLockActive;

        // Remember that the user changed this manually, so we don't mess with it anymore
        // during windowed <-> full-screen transitions.
        m_PointerRegionLockToggledByUser = true;

        // Apply the new region lock
        updatePointerRegionLock();
        break;

    case KeyComboQuitAndExit:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected quitAndExit key combo");

        // Indicate that we want to exit afterwards
        Session::get()->setShouldExit(true);

        // Push a quit event to the main loop
        SDL_Event quitExitEvent;
        quitExitEvent.type = SDL_QUIT;
        quitExitEvent.quit.timestamp = SDL_GetTicks();
        SDL_PushEvent(&quitExitEvent);
        break;

    case KeyComboToggleKeyboardGrab:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected keyboard grab toggle combo");

        // Toggle the system key capture mode
        if (isSystemKeyCaptureActive()) {
            m_CaptureSystemKeysMode = StreamingPreferences::CSK_OFF;
        }
        else {
            m_CaptureSystemKeysMode = StreamingPreferences::CSK_ALWAYS;
        }

        updateKeyboardGrabState();
        break;

    default:
        Q_UNREACHABLE();
    }
}

void SdlInputHandler::showMouseModeNotification(bool includeMouseMode, int cursorResult)
{
    Session* session = Session::get();
    if (session == nullptr || session->m_ConnectionInterrupted || session->isReconnecting()) {
        return;
    }

    const bool absolute = isAbsoluteMouseMode();
    const bool local = m_MouseMode == StreamingPreferences::MM_ABSOLUTE_LOCAL;
    QString message = MouseModeStatus::cursorMode(local);
    if (includeMouseMode) {
        // The condensed notice is a single line naming the mode; the cursor
        // line only accompanies the full notice and cursor toggles.
        const auto shortcut = session->m_Shortcuts.text.value(Qt::Key_M);
        const bool condensed = m_MouseModeShortcutHintShown || shortcut.isEmpty();
        if (!condensed) {
            session->markMouseModeShortcutHintShown();
        }
        message =
            MouseModeStatus::mouseModeNotice(absolute, m_MouseModeShortcutHintShown, shortcut) +
            (condensed ? QString() : QStringLiteral("\n") + message);
    }
    int duration = 1500;
    if (cursorResult != LI_CURSOR_MODE_OK && cursorResult != LI_CURSOR_MODE_ERR_UNSUPPORTED) {
        message +=
            QStringLiteral("\n") +
            QCoreApplication::translate("MouseModeStatus", "Failed to send cursor mode request.");
        duration = 4000;
    } else if (local && cursorResult == LI_CURSOR_MODE_ERR_UNSUPPORTED &&
               !m_CursorFallbackHintShown) {
        m_CursorFallbackHintShown = true;
        message +=
            QStringLiteral("\n") +
            QCoreApplication::translate("MouseModeStatus",
                                        "This host does not support cursor shape synchronization.");
        duration = 4000;
    } else if (!local && session->supportsSunshineCursorShortcut() && !m_HostCursorHintShown) {
        m_HostCursorHintShown = true;
        message +=
            QStringLiteral("\n") +
            QCoreApplication::translate(
                "MouseModeStatus",
                "If the desktop cursor is missing, press %1 to toggle the Sunshine video cursor.")
                .arg(ShortcutText::streamingForwarded(Qt::Key_N));
        duration = 5000;
    }
    session->showStreamingToast(message, duration);
}

void SdlInputHandler::requestHostCursorToggle()
{
    Session* session = Session::get();
    if (session == nullptr || session->m_ConnectionInterrupted || session->isReconnecting() ||
        !session->supportsSunshineCursorShortcut()) {
        return;
    }
    const bool modifiersHeld = (SDL_GetModState() & (KMOD_CTRL | KMOD_ALT | KMOD_SHIFT)) != 0;
    const auto result = KeyboardState::sendHostCursorShortcut(
        m_KeysDown, m_ForwardedKeys, modifiersHeld,
        [](short key, char action) { return LiSendKeyboardEvent2(key, action, 0, 0); });
    const QString message =
        result == KeyboardState::ShortcutResult::Queued
            ? QCoreApplication::translate("MouseModeStatus",
                                          "Requested Sunshine video cursor toggle.")
        : result == KeyboardState::ShortcutResult::ModifierHeld
            ? QCoreApplication::translate("MouseModeStatus",
                                          "Release modifier keys before using this action.")
            : QCoreApplication::translate("MouseModeStatus",
                                          "Failed to send cursor toggle request.");
    session->showStreamingToast(message,
                                result == KeyboardState::ShortcutResult::Queued ? 2000 : 4000);
}

SdlInputHandler::KeyCombo
SdlInputHandler::matchSpecialKeyCombo(const SDL_KeyboardEvent& event,
                                      const ShortcutSnapshot& shortcuts) const
{
    return StreamShortcuts::match(event, shortcuts.bindings, m_HasDesktopEnvironment, KeyComboMax);
}

void SdlInputHandler::handleKeyEvent(SDL_KeyboardEvent* event)
{
    short keyCode;
    char modifiers;
    char flags;
    bool shouldNotConvertToScanCodeOnServer = false;
    if (event->repeat) {
        return;
    }

#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    short mappedKey = 0;
    if (m_MacKeyMappingEnabled) {
        // Local Moonlight hotkeys above always see the physical Mac keyboard.
        const SDL_Scancode physical = event->keysym.scancode;
        const SDL_Scancode left[] = { SDL_SCANCODE_LGUI, SDL_SCANCODE_LALT, SDL_SCANCODE_LCTRL };
        const SDL_Scancode right[] = { SDL_SCANCODE_RGUI, SDL_SCANCODE_RALT, SDL_SCANCODE_RCTRL };
        const SDL_Keymod masks[] = { KMOD_GUI, KMOD_ALT, KMOD_CTRL };
        modifiers = (event->keysym.mod & KMOD_SHIFT) ? MODIFIER_SHIFT : 0;
        for (int i = 0; i < 3; ++i) {
            const bool isKey = physical == left[i] || physical == right[i];
            const char target = m_MacWindowsKeys.at(i).toLatin1();
            if (i == 0 && isKey &&
                MacKeyMapping::ignoreCommand(target == 'W', isSystemKeyCaptureActive(),
                                             event->state == SDL_PRESSED,
                                             m_MacPhysicalKeysDown.contains(physical))) {
                return;
            }
            const bool forwardedCommand =
                m_MacPhysicalKeysDown.contains(left[0]) || m_MacPhysicalKeysDown.contains(right[0]);
            if ((event->keysym.mod & masks[i]) &&
                (i != 0 || target != 'W' || isSystemKeyCaptureActive() || forwardedCommand)) {
                modifiers |= MacKeyMapping::modifierFlag(target);
            }
            if (isKey) {
                const auto key = MacKeyMapping::modifier(target, physical == right[i]);
                mappedKey = key.code;
                if (key.extended) {
                    modifiers |= MODIFIER_EXTENDED;
                }
            }
        }
        if (physical == SDL_SCANCODE_BACKSPACE || physical == SDL_SCANCODE_DELETE) {
            const auto key = MacKeyMapping::deleteKey(
                m_MacWindowsKeys.at(physical == SDL_SCANCODE_DELETE ? 4 : 3).toLatin1());
            mappedKey = key.code;
            if (key.extended) {
                modifiers |= MODIFIER_EXTENDED;
            }
        }
    } else
#endif
    {
        // Set modifier flags
        modifiers = 0;
        if (event->keysym.mod & KMOD_CTRL) {
            modifiers |= MODIFIER_CTRL;
        }
        if (event->keysym.mod & KMOD_ALT) {
            modifiers |= m_SwapWinAltKeys ? MODIFIER_META : MODIFIER_ALT;
        }
        if (event->keysym.mod & KMOD_SHIFT) {
            modifiers |= MODIFIER_SHIFT;
        }
        if (event->keysym.mod & KMOD_GUI) {
            if (isSystemKeyCaptureActive()) {
                modifiers |= m_SwapWinAltKeys ? MODIFIER_ALT : MODIFIER_META;
            }
        }
    }

    // Set keycode. We explicitly use scancode here because GFE will try to correct
    // for AZERTY layouts on the host but it depends on receiving VK_ values matching
    // a QWERTY layout to work.
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    if (mappedKey != 0) {
        keyCode = mappedKey;
    } else
#endif
        if (event->keysym.scancode >= SDL_SCANCODE_1 && event->keysym.scancode <= SDL_SCANCODE_9) {
        // SDL defines SDL_SCANCODE_0 > SDL_SCANCODE_9, so we need to handle that manually
        keyCode = (event->keysym.scancode - SDL_SCANCODE_1) + VK_0 + 1;
    } else if (event->keysym.scancode >= SDL_SCANCODE_A &&
               event->keysym.scancode <= SDL_SCANCODE_Z) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_A) + VK_A;
    } else if (event->keysym.scancode >= SDL_SCANCODE_F1 &&
               event->keysym.scancode <= SDL_SCANCODE_F12) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_F1) + VK_F1;
    } else if (event->keysym.scancode >= SDL_SCANCODE_F13 &&
               event->keysym.scancode <= SDL_SCANCODE_F24) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_F13) + VK_F13;
    } else if (event->keysym.scancode >= SDL_SCANCODE_KP_1 &&
               event->keysym.scancode <= SDL_SCANCODE_KP_9) {
        // SDL defines SDL_SCANCODE_KP_0 > SDL_SCANCODE_KP_9, so we need to handle that manually
        keyCode = (event->keysym.scancode - SDL_SCANCODE_KP_1) + VK_NUMPAD0 + 1;
    } else {
        switch (event->keysym.scancode) {
            case SDL_SCANCODE_BACKSPACE:
                keyCode = 0x08;
                break;
            case SDL_SCANCODE_TAB:
                keyCode = 0x09;
                break;
            case SDL_SCANCODE_CLEAR:
                keyCode = 0x0C;
                break;
            case SDL_SCANCODE_KP_ENTER:
                modifiers |= MODIFIER_EXTENDED;
                Q_FALLTHROUGH();
            case SDL_SCANCODE_RETURN:
                keyCode = 0x0D;
                break;
            case SDL_SCANCODE_PAUSE:
                keyCode = 0x13;
                break;
            case SDL_SCANCODE_CAPSLOCK:
                keyCode = 0x14;
                break;
            case SDL_SCANCODE_ESCAPE:
                keyCode = 0x1B;
                break;
            case SDL_SCANCODE_SPACE:
                keyCode = 0x20;
                break;
            case SDL_SCANCODE_PAGEUP:
                keyCode = 0x21;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_PAGEDOWN:
                keyCode = 0x22;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_END:
                keyCode = 0x23;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_HOME:
                keyCode = 0x24;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_LEFT:
                keyCode = 0x25;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_UP:
                keyCode = 0x26;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_RIGHT:
                keyCode = 0x27;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_DOWN:
                keyCode = 0x28;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_SELECT:
                keyCode = 0x29;
                break;
            case SDL_SCANCODE_EXECUTE:
                keyCode = 0x2B;
                break;
            case SDL_SCANCODE_PRINTSCREEN:
                keyCode = 0x2C;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_INSERT:
                keyCode = 0x2D;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_DELETE:
                keyCode = 0x2E;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_HELP:
                keyCode = 0x2F;
                break;
            case SDL_SCANCODE_KP_0:
                // See comment above about why we only handle SDL_SCANCODE_KP_0 here
                keyCode = VK_NUMPAD0;
                break;
            case SDL_SCANCODE_0:
                // See comment above about why we only handle SDL_SCANCODE_0 here
                keyCode = VK_0;
                break;
            case SDL_SCANCODE_KP_MULTIPLY:
                keyCode = 0x6A;
                break;
            case SDL_SCANCODE_KP_PLUS:
                keyCode = 0x6B;
                break;
            case SDL_SCANCODE_KP_COMMA:
                keyCode = 0x6C;
                break;
            case SDL_SCANCODE_KP_MINUS:
                keyCode = 0x6D;
                break;
            case SDL_SCANCODE_KP_PERIOD:
                keyCode = 0x6E;
                break;
            case SDL_SCANCODE_KP_DIVIDE:
                keyCode = 0x6F;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_NUMLOCKCLEAR:
                keyCode = 0x90;
                break;
            case SDL_SCANCODE_SCROLLLOCK:
                keyCode = 0x91;
                break;
            case SDL_SCANCODE_LSHIFT:
                keyCode = 0xA0;
                break;
            case SDL_SCANCODE_RSHIFT:
                keyCode = 0xA1;
                break;
            case SDL_SCANCODE_LCTRL:
                keyCode = 0xA2;
                break;
            case SDL_SCANCODE_RCTRL:
                keyCode = 0xA3;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_LALT:
                keyCode = m_SwapWinAltKeys ? 0x5B : 0xA4;
                if (m_SwapWinAltKeys) {
                    modifiers |= MODIFIER_EXTENDED;
                }
                break;
            case SDL_SCANCODE_RALT:
                keyCode = m_SwapWinAltKeys ? 0x5C : 0xA5;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_LGUI:
                if (!isSystemKeyCaptureActive()) {
                    return;
                }
                keyCode = m_SwapWinAltKeys ? 0xA4 : 0x5B;
                if (!m_SwapWinAltKeys) {
                    modifiers |= MODIFIER_EXTENDED;
                }
                break;
            case SDL_SCANCODE_RGUI:
                if (!isSystemKeyCaptureActive()) {
                    return;
                }
                keyCode = m_SwapWinAltKeys ? 0xA5 : 0x5C;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_APPLICATION:
                keyCode = 0x5D;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_BACK:
                keyCode = 0xA6;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_FORWARD:
                keyCode = 0xA7;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_REFRESH:
                keyCode = 0xA8;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_STOP:
                keyCode = 0xA9;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_SEARCH:
                keyCode = 0xAA;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_BOOKMARKS:
                keyCode = 0xAB;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_HOME:
                keyCode = 0xAC;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_SEMICOLON:
                keyCode = 0xBA;
                break;
            case SDL_SCANCODE_EQUALS:
                keyCode = 0xBB;
                break;
            case SDL_SCANCODE_COMMA:
                keyCode = 0xBC;
                break;
            case SDL_SCANCODE_MINUS:
                keyCode = 0xBD;
                break;
            case SDL_SCANCODE_PERIOD:
                keyCode = 0xBE;
                break;
            case SDL_SCANCODE_SLASH:
                keyCode = 0xBF;
                break;
            case SDL_SCANCODE_GRAVE:
                keyCode = 0xC0;
                break;
            case SDL_SCANCODE_LEFTBRACKET:
                keyCode = 0xDB;
                break;
            case SDL_SCANCODE_INTERNATIONAL3:
                shouldNotConvertToScanCodeOnServer = true;
                Q_FALLTHROUGH();
            case SDL_SCANCODE_BACKSLASH:
                keyCode = 0xDC;
                break;
            case SDL_SCANCODE_RIGHTBRACKET:
                keyCode = 0xDD;
                break;
            case SDL_SCANCODE_APOSTROPHE:
                keyCode = 0xDE;
                break;
            case SDL_SCANCODE_INTERNATIONAL1:
                shouldNotConvertToScanCodeOnServer = true;
                Q_FALLTHROUGH();
            case SDL_SCANCODE_NONUSBACKSLASH:
                keyCode = 0xE2;
                break;
            case SDL_SCANCODE_LANG1:
                keyCode = 0x1C;
                break;
            case SDL_SCANCODE_LANG2:
                keyCode = 0x1D;
                break;
            // Media and volume keys, as the Windows virtual-key codes that hosts already handle.
            // They go to the host only while system keys are captured; otherwise the client
            // OS keeps them, as before.
            case SDL_SCANCODE_MUTE:
            case SDL_SCANCODE_AUDIOMUTE:
            case SDL_SCANCODE_VOLUMEDOWN:
            case SDL_SCANCODE_VOLUMEUP:
            case SDL_SCANCODE_AUDIONEXT:
            case SDL_SCANCODE_AUDIOPREV:
            case SDL_SCANCODE_AUDIOSTOP:
            case SDL_SCANCODE_AUDIOPLAY:
                if (!isSystemKeyCaptureActive()) {
                    return;
                }
                switch (event->keysym.scancode) {
                case SDL_SCANCODE_VOLUMEDOWN: keyCode = 0xAE; break;  // VK_VOLUME_DOWN
                case SDL_SCANCODE_VOLUMEUP:   keyCode = 0xAF; break;  // VK_VOLUME_UP
                case SDL_SCANCODE_AUDIONEXT:  keyCode = 0xB0; break;  // VK_MEDIA_NEXT_TRACK
                case SDL_SCANCODE_AUDIOPREV:  keyCode = 0xB1; break;  // VK_MEDIA_PREV_TRACK
                case SDL_SCANCODE_AUDIOSTOP:  keyCode = 0xB2; break;  // VK_MEDIA_STOP
                case SDL_SCANCODE_AUDIOPLAY:  keyCode = 0xB3; break;  // VK_MEDIA_PLAY_PAUSE
                default:                      keyCode = 0xAD; break;  // VK_VOLUME_MUTE
                }
                break;
            default:
                // Play/Pause (E0 22 on Windows) has no SDL2 scancode when SDL2 runs on SDL3 (sdl2-compat):
                // only the key symbol comes through, as SDL2's SDLK_AUDIOPLAY or SDL3's SDLK_MEDIA_PLAY_PAUSE.
                if (event->keysym.scancode == SDL_SCANCODE_UNKNOWN &&
                    (event->keysym.sym == SDLK_AUDIOPLAY || event->keysym.sym == 0x4000010F)) {
                    if (!isSystemKeyCaptureActive()) {
                        return;
                    }
                    keyCode = 0xB3;  // VK_MEDIA_PLAY_PAUSE
                    break;
                }
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Unhandled button event: %d (key %d)",
                             event->keysym.scancode, event->keysym.sym);
                return;
        }
    }

    keyCode |= 0x8000;
    flags = shouldNotConvertToScanCodeOnServer ? SS_KBE_FLAG_NON_NORMALIZED : 0;

#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    if (m_MacKeyMappingEnabled && event->state == SDL_RELEASED &&
        m_MacPhysicalKeysDown.contains(event->keysym.scancode)) {
        const uint32_t pressedState = m_MacPhysicalKeysDown.value(event->keysym.scancode);
        keyCode = KeyboardState::code(pressedState);
        modifiers =
            (modifiers & ~MODIFIER_EXTENDED) | KeyboardState::extendedModifier(pressedState);
        flags = KeyboardState::flags(pressedState);
    }
#endif
    const uint32_t keyState = KeyboardState::pack(keyCode, modifiers, flags);

    // Track the local physical state separately from keys forwarded during this
    // connection. A forwarded key remains in the latter set until a connection
    // boundary confirms that cleanup has been attempted.
    if (event->state == SDL_PRESSED) {
        m_KeysDown.insert(keyState);
    }
    else {
        m_KeysDown.remove(keyState);
    }

    const char keyAction = event->state == SDL_PRESSED ? KEY_ACTION_DOWN : KEY_ACTION_UP;

    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "Keyboard %s: scancode=%d sym=%d vk=0x%04x modifiers=0x%02x flags=0x%02x keysDown=%d",
                 event->state == SDL_PRESSED ? "down" : "up",
                 (int)event->keysym.scancode,
                 (int)event->keysym.sym,
                 (int)(0x8000 | keyCode),
                 (int)(unsigned char)modifiers,
                 (int)(unsigned char)flags,
                 (int)m_KeysDown.count());

    int rc = LiSendKeyboardEvent2(0x8000 | keyCode,
                                  keyAction,
                                  modifiers,
                                  flags);
    if (rc != 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "LiSendKeyboardEvent2 failed: rc=%d action=%s scancode=%d vk=0x%04x keysDown=%d",
                    rc,
                    keyAction == KEY_ACTION_DOWN ? "down" : "up",
                    (int)event->keysym.scancode,
                    (int)(0x8000 | keyCode),
                    (int)m_KeysDown.count());
    } else if (event->state == SDL_PRESSED) {
        // LiSendKeyboardEvent2() only confirms that the event was accepted by
        // the client. Keep the key in the connection ledger until cleanup so a
        // later disconnect can release it even if the queued KEY_UP was lost.
        m_ForwardedKeys.insert(keyState);
    }
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    if (m_MacKeyMappingEnabled && mappedKey != 0) {
        MacKeyMapping::recordSend(m_MacPhysicalKeysDown, m_KeysDown, event->keysym.scancode,
                                  keyState, event->state == SDL_PRESSED, rc);
    }
#endif
    // Sunshine recognises the shortcut from the modifiers that actually reach
    // the host, so check the forwarded modifiers rather than the physical
    // ones: with Mac key mapping or "Swap Alt and Win keys" enabled, the
    // physical chord that produces Ctrl+Alt+Shift+N is a different one.
    if (event->state == SDL_PRESSED && event->keysym.scancode == SDL_SCANCODE_N &&
        (modifiers & MODIFIER_CTRL) && (modifiers & MODIFIER_ALT) && (modifiers & MODIFIER_SHIFT) &&
        Session::get() != nullptr && Session::get()->supportsSunshineCursorShortcut() &&
        !Session::get()->m_ConnectionInterrupted && !Session::get()->isReconnecting()) {
        const QString message =
            rc == 0 ? QCoreApplication::translate("MouseModeStatus",
                                                  "Requested Sunshine video cursor toggle.")
                    : QCoreApplication::translate("MouseModeStatus",
                                                  "Failed to send cursor toggle request.");
        Session::get()->showStreamingToast(message, rc == 0 ? 2000 : 4000);
    }
}

void SdlInputHandler::raiseAllKeys(bool clearLocalKeys, bool includeForwardedKeys,
                                   bool clearForwardedKeys)
{
    QSet<uint32_t> pendingKeys = m_KeysDown;
    if (includeForwardedKeys) {
        pendingKeys.unite(m_ForwardedKeys);
    }
    if (pendingKeys.isEmpty()) {
        return;
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Raising %d keys%s", (int)pendingKeys.count(),
                clearLocalKeys && (!includeForwardedKeys || clearForwardedKeys)
                    ? ""
                    : " (keeping state for retry)");

    const int failedCount = KeyboardState::raiseKeys(
        m_KeysDown, m_ForwardedKeys, clearLocalKeys, includeForwardedKeys, clearForwardedKeys,
        [](uint32_t keyDown) {
            const short code = KeyboardState::code(keyDown);
            int rc =
                LiSendKeyboardEvent2(code, KEY_ACTION_UP, KeyboardState::extendedModifier(keyDown),
                                     KeyboardState::flags(keyDown));
            if (rc != 0) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "LiSendKeyboardEvent2 failed while raising key: rc=%d vk=0x%04x", rc,
                            (int)(uint16_t)code);
            }
            return rc;
        });

#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    if (clearLocalKeys) {
        MacKeyMapping::reconcileReleased(m_MacPhysicalKeysDown, m_KeysDown);
    }
#endif
    if (failedCount != 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Keeping %d keys marked down for a later retry",
                    failedCount);
    }
}
