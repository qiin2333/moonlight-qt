#include "streaming/input/keyboardstate.h"
#include "streaming/input/mackeymapping.h"
#include "streaming/input/streamshortcuts.h"
#include <QCoreApplication>
#include <QVector>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) {
        qFatal("%s", message);
    }
}

void testStreamShortcuts()
{
    constexpr auto standard = Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
    constexpr auto mods = KMOD_LCTRL | KMOD_RSHIFT | KMOD_LALT;
    enum Action
    {
        None,
        Quit,
        Menu,
        Paste,
        Stats,
        Capture,
        Exit
    };
    QVector<StreamShortcuts::Binding<Action>> bindings = {
        { Quit, Qt::Key_Q, Qt::Key_Q, standard, false },
        { Menu, Qt::Key_O, Qt::Key_O, standard, false },
        { Paste, Qt::Key_V, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier, false },
        { Stats, Qt::Key_S, Qt::Key_Q, standard | Qt::MetaModifier, false },
        { Capture, Qt::Key_Z, Qt::Key_F13, Qt::AltModifier, true },
    };
    SDL_KeyboardEvent event{};
    event.state = SDL_PRESSED;
    auto match = [&](SDL_Keycode key, SDL_Scancode scan, int modifiers, bool desktop = true) {
        event.keysym.sym = key;
        event.keysym.scancode = scan;
        event.keysym.mod = Uint16(modifiers);
        return StreamShortcuts::match(event, bindings, desktop, None);
    };
    require(match(SDLK_v, SDL_SCANCODE_V, mods) == None &&
                match(SDLK_v, SDL_SCANCODE_V, mods | KMOD_RGUI) == None,
            "rebound paste must free the old host chord");
    const int paste = KMOD_RCTRL | KMOD_LSHIFT;
    require(match(SDLK_p, SDL_SCANCODE_A, paste | KMOD_CAPS | KMOD_NUM) == Paste &&
                match(SDLK_p, SDL_SCANCODE_P, paste | KMOD_LGUI) == None &&
                match(SDLK_p, SDL_SCANCODE_P, paste | KMOD_MODE) == None &&
                match(SDLK_a, SDL_SCANCODE_P, paste) == None &&
                match(0x0444, SDL_SCANCODE_P, paste) == Paste,
            "custom letters require exact physical modifiers and prefer Latin symbols");
    require(match(SDLK_o, SDL_SCANCODE_Q, mods) == Menu &&
                match(SDLK_q, SDL_SCANCODE_O, mods) == Quit &&
                match(SDLK_q, SDL_SCANCODE_Q, mods | KMOD_LGUI) == Stats &&
                match(SDLK_o, SDL_SCANCODE_O, mods | KMOD_LGUI) == Menu,
            "logical and exact bindings must precede position and legacy GUI fallbacks");
    require(match(SDLK_F13, SDL_SCANCODE_F13, KMOD_RALT) == Capture &&
                match(SDLK_F13, SDL_SCANCODE_F13, KMOD_RALT, false) == None,
            "desktop requirements must survive rebinding");
    bindings[1].mods = {};
    for (int i = 0; i < 24; ++i) {
        bindings[1].key = Qt::Key_F1 + i;
        const auto scan = SDL_Scancode(i < 12 ? SDL_SCANCODE_F1 + i : SDL_SCANCODE_F13 + i - 12);
        require(match(SDL_SCANCODE_TO_KEYCODE(scan), scan, 0) == Menu &&
                    match(SDLK_UNKNOWN, scan, 0) == Menu,
                "both SDL function key ranges must support unmodified menu bindings");
    }
    bindings[1].key = 0;
    require(match(SDLK_o, SDL_SCANCODE_O, mods) == None &&
                match(SDLK_F24, SDL_SCANCODE_F24, 0) == None,
            "disabled menu must release both old and default keys");

    bindings[0] = { Quit, Qt::Key_Q, Qt::Key_F10, Qt::ControlModifier, false };
    bindings.append({ Exit, Qt::Key_E, Qt::Key_F1, Qt::ControlModifier, false });
    auto reconnect = [&](SDL_Keycode key, SDL_Scancode scan, int modifiers) {
        const auto action = match(key, scan, modifiers);
        return StreamShortcuts::reconnectAction(event, action, Quit, Exit);
    };
    using StreamShortcuts::ReconnectAction;
    require(reconnect(SDLK_q, SDL_SCANCODE_Q, mods) == ReconnectAction::Ignore &&
                reconnect(SDLK_p, SDL_SCANCODE_P, paste) == ReconnectAction::Ignore &&
                reconnect(SDLK_F10, SDL_SCANCODE_F10, KMOD_LCTRL) == ReconnectAction::Cancel &&
                reconnect(SDLK_F1, SDL_SCANCODE_F1, KMOD_RCTRL) == ReconnectAction::Exit &&
                reconnect(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, 0) == ReconnectAction::Cancel,
            "only current disconnect and exit bindings plus Escape can cancel reconnect");

    StreamShortcuts::ConsumedKeys consumed;
    for (auto scan : { SDL_SCANCODE_P, SDL_SCANCODE_UNKNOWN }) {
        require(match(SDLK_p, scan, paste) == Paste && !consumed.consume(event),
                "new press must be eligible for dispatch");
        consumed.remember(event);
        event.repeat = 1;
        require(match(SDLK_p, scan, paste) == None && consumed.consume(event),
                "held shortcut must not trigger again");
        event.repeat = 0;
        event.state = SDL_RELEASED;
        match(SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, 0);
        require(!consumed.consume(event), "forward modifier up before main key up");
        match(scan == SDL_SCANCODE_UNKNOWN ? SDLK_p : SDLK_a, scan, 0);
        require(consumed.consume(event) && !consumed.consume(event),
                "consume only the corresponding release even after layout changes");
        event.state = SDL_PRESSED;
        match(SDLK_p, scan, paste);
        consumed.remember(event);
        require(!consumed.consume(event), "fresh press after lost focus must clear stale state");
        event.state = SDL_RELEASED;
        require(!consumed.consume(event), "forward release of fresh press");
        event.state = SDL_PRESSED;
    }

    const auto gameKey = KeyboardState::pack(0x57, 0, 0);
    const auto ctrl = KeyboardState::pack(0xA2, 0, 0);
    const auto meta = KeyboardState::pack(0x5C, MODIFIER_EXTENDED, 0);
    QSet<uint32_t> held{ gameKey, ctrl, meta };
    KeyboardState::releasePasteModifiers(held, [&](uint32_t state) {
        require(state != gameKey, "paste must not release a held game key");
        return state == meta ? -1 : 0;
    });
    require(held == QSet<uint32_t>{ gameKey, meta }, "retain failed releases for retry");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testStreamShortcuts();
    for (char target : { 'C', 'W', 'A' }) {
        const auto left = MacKeyMapping::modifier(target, false);
        const auto right = MacKeyMapping::modifier(target, true);
        const short expected = target == 'C' ? 0xA2 : target == 'W' ? 0x5B : 0xA4;
        require(left.code == expected && right.code == expected + 1,
                "modifier mapping must preserve left and right sides");
        require(left.extended == (target == 'W') && right.extended,
                "mapped modifiers must use the correct extended flag");
        require(MacKeyMapping::modifierFlag(target) == (target == 'C'   ? MODIFIER_CTRL
                                                        : target == 'W' ? MODIFIER_META
                                                                        : MODIFIER_ALT),
                "modifier flag must match the target key");
    }
    require(MacKeyMapping::deleteKey('B').code == 0x08 && !MacKeyMapping::deleteKey('B').extended &&
                MacKeyMapping::deleteKey('D').code == 0x2E &&
                MacKeyMapping::deleteKey('D').extended,
            "delete mappings must preserve their protocol identities");
    require(!MacKeyMapping::ignoreCommand(false, false, true, false),
            "Command mapped to Ctrl or Alt must work without system capture");
    require(MacKeyMapping::ignoreCommand(true, false, true, false) &&
                MacKeyMapping::ignoreCommand(true, false, false, false),
            "uncaptured Command mapped to Win must be ignored unless previously forwarded");
    require(!MacKeyMapping::ignoreCommand(true, false, false, true) &&
                !MacKeyMapping::ignoreCommand(true, true, true, false),
            "capture changes must not block the release of a forwarded Command key");
    const auto enter = KeyboardState::pack(static_cast<short>(0x800D), MODIFIER_CTRL, 0);
    const auto numpadEnter =
        KeyboardState::pack(static_cast<short>(0x800D), MODIFIER_CTRL | MODIFIER_EXTENDED, 0);
    QHash<int, uint32_t> physicalKeys;
    QSet<uint32_t> mappedLocalKeys;
    MacKeyMapping::recordSend(physicalKeys, mappedLocalKeys, 1, enter, true, -1);
    require(physicalKeys.isEmpty(), "failed key-down must not be marked forwarded");
    MacKeyMapping::recordSend(physicalKeys, mappedLocalKeys, 1, enter, true, 0);
    require(physicalKeys.value(1) == enter, "successful key-down must retain its identity");
    MacKeyMapping::recordSend(physicalKeys, mappedLocalKeys, 1, enter, false, -1);
    require(physicalKeys.contains(1) && mappedLocalKeys.contains(enter),
            "failed key-up must remain available to cleanup");
    KeyboardState::raiseKeys(mappedLocalKeys, true, [](uint32_t) { return -1; });
    MacKeyMapping::reconcileReleased(physicalKeys, mappedLocalKeys);
    require(physicalKeys.contains(1), "failed cleanup must retain the physical mapping");
    KeyboardState::raiseKeys(mappedLocalKeys, true, [](uint32_t) { return 0; });
    MacKeyMapping::reconcileReleased(physicalKeys, mappedLocalKeys);
    require(physicalKeys.isEmpty(), "successful cleanup must clear the physical mapping");
    MacKeyMapping::recordSend(physicalKeys, mappedLocalKeys, 1, enter, true, 0);
    MacKeyMapping::recordSend(physicalKeys, mappedLocalKeys, 1, enter, false, 0);
    require(physicalKeys.isEmpty(), "successful key-up must clear its physical mapping");
    const auto international =
        KeyboardState::pack(static_cast<short>(0x80E2), MODIFIER_SHIFT, SS_KBE_FLAG_NON_NORMALIZED);
    QSet<uint32_t> keys{ enter, numpadEnter, international };
    require(keys.size() == 3, "main and numpad Enter must remain independent held keys");
    keys.remove(KeyboardState::pack(static_cast<short>(0x800D), 0, 0));
    require(keys.contains(numpadEnter), "releasing Ctrl before Enter must still match main Enter");
    require(!keys.contains(enter), "ordinary modifiers must not change key identity");
    keys.insert(enter);

    QVector<uint32_t> released;
    int failures = KeyboardState::raiseKeys(keys, true, [&](uint32_t state) {
        released.append(state);
        return state == numpadEnter ? -1 : 0;
    });
    require(failures == 1 && released.size() == 3, "release must attempt every held key");
    require(keys.size() == 1 && keys.contains(numpadEnter), "only failed releases remain pending");
    require(KeyboardState::code(numpadEnter) == static_cast<short>(0x800D),
            "release must retain the full protocol key code");
    require(KeyboardState::extendedModifier(numpadEnter) == MODIFIER_EXTENDED,
            "numpad release must retain its extended modifier");
    require(KeyboardState::flags(international) == SS_KBE_FLAG_NON_NORMALIZED,
            "international key release must retain its normalization flag");
    released.clear();
    failures = KeyboardState::raiseKeys(keys, false, [&](uint32_t state) {
        released.append(state);
        return 0;
    });
    require(failures == 0 && released.size() == 1 && keys.contains(numpadEnter),
            "temporary release must retain local state for physical key-up");
    require(KeyboardState::raiseKeys(keys, true, [](uint32_t) { return 0; }) == 0 && keys.isEmpty(),
            "successful retry must clear the pending release");

    QSet<uint32_t> localKeys{ enter };
    QSet<uint32_t> forwardedKeys{ numpadEnter, international };
    released.clear();
    failures =
        KeyboardState::raiseKeys(localKeys, forwardedKeys, true, false, false, [&](uint32_t state) {
            released.append(state);
            return 0;
        });
    require(failures == 0 && released.size() == 1 && localKeys.isEmpty(),
            "ordinary cleanup must release only locally held keys");
    require(forwardedKeys.size() == 2 && forwardedKeys.contains(numpadEnter) &&
                forwardedKeys.contains(international),
            "ordinary cleanup must retain the forwarded connection ledger");
    failures = KeyboardState::raiseKeys(localKeys, forwardedKeys, true, true, true,
                                        [](uint32_t) { return 0; });
    require(failures == 0 && forwardedKeys.isEmpty(),
            "connection cleanup must clear successfully released forwarded keys");

    QSet<uint32_t> overlapLocal{ enter };
    QSet<uint32_t> overlapForwarded{ enter };
    int overlapCalls = 0;
    failures =
        KeyboardState::raiseKeys(overlapLocal, overlapForwarded, true, true, true, [&](uint32_t) {
            overlapCalls++;
            return 0;
        });
    require(failures == 0 && overlapCalls == 1 && overlapLocal.isEmpty() &&
                overlapForwarded.isEmpty(),
            "a key held locally and forwarded must be released once");

    QSet<uint32_t> failedForwarded{ numpadEnter };
    failures = KeyboardState::raiseKeys(localKeys, failedForwarded, true, true, true,
                                        [](uint32_t) { return -1; });
    require(failures == 1 && failedForwarded.size() == 1 && failedForwarded.contains(numpadEnter),
            "failed connection cleanup must retain the forwarded release");

    int calls = 0;
    KeyboardState::raiseKeys(keys, true, [&](uint32_t) {
        calls++;
        return 0;
    });
    require(calls == 0, "empty state must not send spurious releases");

    // Sunshine only recognizes N after three real modifier down events. The
    // menu shortcut must not disturb unrelated held keys or leave modifiers down.
    QSet<uint32_t> chordLocal{ enter };
    QSet<uint32_t> chordForwarded;
    QVector<QPair<int, int>> chordEvents;
    auto recordChord = [&](short key, char action) {
        chordEvents.append(
            qMakePair(static_cast<int>(static_cast<uint16_t>(key)), static_cast<int>(action)));
        return 0;
    };
    auto result =
        KeyboardState::sendHostCursorShortcut(chordLocal, chordForwarded, false, recordChord);
    require(result == KeyboardState::ShortcutResult::Queued && chordEvents.size() == 8,
            "host cursor shortcut must send all four downs and ups");
    const int expectedKeys[] = { 0x80A2, 0x80A4, 0x80A0, 0x804E, 0x804E, 0x80A0, 0x80A4, 0x80A2 };
    for (int i = 0; i < chordEvents.size(); ++i) {
        require(chordEvents[i].first == expectedKeys[i] &&
                    chordEvents[i].second == (i < 4 ? KEY_ACTION_DOWN : KEY_ACTION_UP),
                "host cursor shortcut key ordering is incorrect");
    }
    require(chordLocal.size() == 1 && chordLocal.contains(enter),
            "shortcut must preserve unrelated held keys");
    require(chordForwarded.size() == 4, "shortcut downs must enter the connection ledger");

    chordEvents.clear();
    result = KeyboardState::sendHostCursorShortcut(chordLocal, chordForwarded, true, recordChord);
    require(result == KeyboardState::ShortcutResult::ModifierHeld && chordEvents.isEmpty(),
            "shortcut must not interfere with physical modifiers");
    const auto heldShift = KeyboardState::pack(static_cast<short>(0x80A1), 0, 0);
    chordLocal.insert(heldShift);
    result = KeyboardState::sendHostCursorShortcut(chordLocal, chordForwarded, false, recordChord);
    require(result == KeyboardState::ShortcutResult::ModifierHeld && chordEvents.isEmpty() &&
                chordLocal.contains(heldShift),
            "shortcut must not release a tracked modifier");
    chordLocal.remove(heldShift);

    chordEvents.clear();
    result = KeyboardState::sendHostCursorShortcut(
        chordLocal, chordForwarded, false, [&](short key, char action) {
            recordChord(key, action);
            return static_cast<uint16_t>(key) == 0x804E && action == KEY_ACTION_DOWN ? -1 : 0;
        });
    require(result == KeyboardState::ShortcutResult::Failed && chordEvents.size() == 7 &&
                chordLocal.size() == 1 && chordLocal.contains(enter),
            "failed N down must still release all queued modifiers");

    chordEvents.clear();
    result = KeyboardState::sendHostCursorShortcut(
        chordLocal, chordForwarded, false, [&](short key, char action) {
            recordChord(key, action);
            return static_cast<uint16_t>(key) == 0x80A4 && action == KEY_ACTION_UP ? -1 : 0;
        });
    require(result == KeyboardState::ShortcutResult::Failed &&
                chordLocal.contains(KeyboardState::pack(static_cast<short>(0x80A4), 0, 0)),
            "failed modifier release must remain pending for cleanup");
    return 0;
}
