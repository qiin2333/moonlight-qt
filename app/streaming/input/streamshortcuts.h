#pragma once

#include <SDL_events.h>
#include <QSet>
#include <QVector>
#include <Qt>

namespace StreamShortcuts {
template <typename Action> struct Binding
{
    Action action;
    int defaultKey;
    int key;
    Qt::KeyboardModifiers mods;
    bool requiresDesktop;
};

inline int logicalKey(SDL_Keycode key)
{
    if (key >= SDLK_a && key <= SDLK_z)
        return Qt::Key_A + (key - SDLK_a);
    if (key >= SDLK_F1 && key <= SDLK_F12)
        return Qt::Key_F1 + (key - SDLK_F1);
    if (key >= SDLK_F13 && key <= SDLK_F24)
        return Qt::Key_F13 + (key - SDLK_F13);
    return 0;
}

inline int physicalKey(SDL_Scancode scan)
{
    if (scan >= SDL_SCANCODE_A && scan <= SDL_SCANCODE_Z)
        return Qt::Key_A + (scan - SDL_SCANCODE_A);
    return logicalKey(SDL_SCANCODE_TO_KEYCODE(scan));
}

template <typename Action>
Action match(const SDL_KeyboardEvent& event, const QVector<Binding<Action>>& bindings, bool desktop,
             Action none)
{
    const auto mod = event.keysym.mod;
    if (event.repeat || event.state != SDL_PRESSED || (mod & KMOD_MODE))
        return none;
#ifdef Q_OS_WIN
    // Windows synthesizes left Control for AltGr.
    if ((mod & (KMOD_CTRL | KMOD_ALT)) == (KMOD_LCTRL | KMOD_RALT))
        return none;
#endif
    Qt::KeyboardModifiers mods;
    if (mod & KMOD_CTRL)
        mods |= Qt::ControlModifier;
    if (mod & KMOD_ALT)
        mods |= Qt::AltModifier;
    if (mod & KMOD_SHIFT)
        mods |= Qt::ShiftModifier;
    if (mod & KMOD_GUI)
        mods |= Qt::MetaModifier;

    const int logical = logicalKey(event.keysym.sym);
    const int physical = physicalKey(event.keysym.scancode);
    if (!logical && !physical)
        return none;

    // Exact bindings beat the legacy extra-GUI allowance. Within either
    // priority, try every logical key before considering US key positions.
    constexpr auto defaults = Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
    Action fallback = none;
    for (bool legacy : { false, true }) {
        if (legacy && mods != (defaults | Qt::MetaModifier))
            break;
        for (const auto& binding : bindings) {
            if (!binding.key || (binding.requiresDesktop && !desktop))
                continue;
            const bool original = binding.key == binding.defaultKey && binding.mods == defaults;
            if (legacy ? !original : binding.mods != mods)
                continue;
            if (binding.key == logical)
                return binding.action;
            if (binding.key == physical && (original || !logical))
                fallback = binding.action;
        }
        if (fallback != none)
            return fallback;
    }
    return none;
}

enum class ReconnectAction
{
    Ignore,
    Cancel,
    Exit
};

template <typename Action>
ReconnectAction reconnectAction(const SDL_KeyboardEvent& event, Action action, Action disconnect,
                                Action quitAndExit)
{
    if (event.state == SDL_PRESSED && event.keysym.sym == SDLK_ESCAPE)
        return ReconnectAction::Cancel;
    if (action == quitAndExit)
        return ReconnectAction::Exit;
    return action == disconnect ? ReconnectAction::Cancel : ReconnectAction::Ignore;
}

// Keep releases paired even after modifiers change or a layout switch.
// A fresh down supersedes a stale entry if focus loss swallowed the up.
class ConsumedKeys
{
public:
    bool consume(const SDL_KeyboardEvent& event)
    {
        const auto key = identity(event);
        if (event.state == SDL_RELEASED)
            return m_Keys.remove(key);
        if (event.repeat)
            return m_Keys.contains(key);
        m_Keys.remove(key);
        return false;
    }

    void remember(const SDL_KeyboardEvent& event) { m_Keys.insert(identity(event)); }

private:
    static qint64 identity(const SDL_KeyboardEvent& event)
    {
        return event.keysym.scancode == SDL_SCANCODE_UNKNOWN ? (qint64(1) << 32) + event.keysym.sym
                                                             : qint64(event.keysym.scancode);
    }
    QSet<qint64> m_Keys;
};
}
