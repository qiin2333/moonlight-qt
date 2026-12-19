#include "input.h"

#include <Limelight.h>
#include "SDL_compat.h"
#include <SDL_syswm.h>

#include <QtMath>

bool SdlInputHandler::isPenTouchDevice(SDL_TouchID touchId)
{
    if (touchId == SDL_PEN_TOUCHID) {
        return true;
    }

#if SDL_VERSION_ATLEAST(2, 0, 22)
    const int numTouchDevices = SDL_GetNumTouchDevices();
    for (int i = 0; i < numTouchDevices; i++) {
        if (touchId == SDL_GetTouchDevice(i)) {
            const char* touchName = SDL_GetTouchName(i);
            return touchName &&
                    (SDL_strcmp(touchName, "pen") == 0 ||
                     SDL_strcmp(touchName, "pen_input") == 0);
        }
    }
#endif

    return false;
}

// How long the fingers must be stationary to start a right click
#define LONG_PRESS_ACTIVATION_DELAY 650

// How far the finger can move before it cancels a right click
#define LONG_PRESS_ACTIVATION_DELTA 0.01f

// How long the double tap deadzone stays in effect between touch up and touch down
#define DOUBLE_TAP_DEAD_ZONE_DELAY 250

// How far the finger can move before it can override the double tap deadzone
#define DOUBLE_TAP_DEAD_ZONE_DELTA 0.025f

Uint32 SdlInputHandler::longPressTimerCallback(Uint32, void*)
{
    // Raise the left click and start a right click
    LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_RIGHT);

    return 0;
}

void SdlInputHandler::disableTouchFeedback()
{
    SDL_SysWMinfo info;

    SDL_VERSION(&info.version);
    SDL_GetWindowWMInfo(m_Window, &info);

#ifdef Q_OS_WIN32
    if (info.subsystem == SDL_SYSWM_WINDOWS) {
        constexpr FEEDBACK_TYPE feedbackTypes[] = {
            FEEDBACK_TOUCH_CONTACTVISUALIZATION,
            FEEDBACK_PEN_BARRELVISUALIZATION,
            FEEDBACK_PEN_TAP,
            FEEDBACK_PEN_DOUBLETAP,
            FEEDBACK_PEN_PRESSANDHOLD,
            FEEDBACK_PEN_RIGHTTAP,
            FEEDBACK_TOUCH_TAP,
            FEEDBACK_TOUCH_DOUBLETAP,
            FEEDBACK_TOUCH_PRESSANDHOLD,
            FEEDBACK_TOUCH_RIGHTTAP,
            FEEDBACK_GESTURE_PRESSANDTAP,
        };

        for (FEEDBACK_TYPE ft : feedbackTypes) {
            BOOL val = FALSE;
            SetWindowFeedbackSetting(info.info.win.window, ft, 0, sizeof(val), &val);
        }
    }
#endif
}

void SdlInputHandler::handleAbsoluteFingerEvent(SDL_TouchFingerEvent* event)
{
    uint8_t eventType;
    switch (event->type) {
    case SDL_FINGERDOWN:
        eventType = LI_TOUCH_EVENT_DOWN;
        break;
    case SDL_FINGERMOTION:
        eventType = LI_TOUCH_EVENT_MOVE;
        break;
    case SDL_FINGERUP:
        eventType = LI_TOUCH_EVENT_UP;
        break;
    default:
        return;
    }

    int windowWidth, windowHeight;
    getWindowCoordinateSize(&windowWidth, &windowHeight);
    const SDL_Rect region = getVideoRegion(windowWidth, windowHeight);
    // A contact can move outside the window during a drag.
    const SDL_Point position = {
        qBound(region.x, static_cast<int>(event->x * windowWidth), region.x + region.w) - region.x,
        qBound(region.y, static_cast<int>(event->y * windowHeight), region.y + region.h) - region.y,
    };

    if (!(LiGetHostFeatureFlags() & LI_FF_PEN_TOUCH_EVENTS)) {
        emulateAbsoluteFingerEvent(event, position, region);
        return;
    }

    const float x = static_cast<float>(position.x) / region.w;
    const float y = static_cast<float>(position.y) / region.h;
    if (isPenTouchDevice(event->touchId)) {
        LiSendPenEvent(eventType, LI_TOOL_TYPE_PEN, 0, x, y, event->pressure, 0.0f, 0.0f,
                       LI_ROT_UNKNOWN, LI_TILT_UNKNOWN);
    } else {
        uint32_t pointerId;

        // If the pointer ID is larger than we can fit, just CRC it and use that as the ID.
        if ((uint64_t)event->fingerId > UINT32_MAX) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            QByteArrayView bav((char*)&event->fingerId, sizeof(event->fingerId));
            pointerId = qChecksum(bav);
#else
            pointerId = qChecksum((char*)&event->fingerId, sizeof(event->fingerId));
#endif
        } else {
            pointerId = (uint32_t)event->fingerId;
        }
        LiSendTouchEvent(eventType, pointerId, x, y, event->pressure, 0.0f, 0.0f, LI_ROT_UNKNOWN);
    }

    if (!m_DisabledTouchFeedback) {
        // Disable touch feedback when passing touch natively
        disableTouchFeedback();
        m_DisabledTouchFeedback = true;
    }
}

void SdlInputHandler::emulateAbsoluteFingerEvent(SDL_TouchFingerEvent* event, SDL_Point position,
                                                 const SDL_Rect& region)
{
    // Ignore touch down events with more than one finger
    if (event->type == SDL_FINGERDOWN && SDL_GetNumTouchFingers(event->touchId) > 1) {
        return;
    }

    // Ignore touch move and touch up events from the non-primary finger
    if (event->type != SDL_FINGERDOWN && event->fingerId != m_LastTouchDownEvent.fingerId) {
        return;
    }

    if (qSqrt(qPow(event->x - m_LastTouchDownEvent.x, 2) +
              qPow(event->y - m_LastTouchDownEvent.y, 2)) > LONG_PRESS_ACTIVATION_DELTA) {
        // Moved too far since touch down. Cancel the long press timer.
        SDL_RemoveTimer(m_LongPressTimer);
        m_LongPressTimer = 0;
    }

    // Don't reposition for finger down events within the deadzone. This makes double-clicking easier.
    if (event->type != SDL_FINGERDOWN ||
        event->timestamp - m_LastTouchUpEvent.timestamp > DOUBLE_TAP_DEAD_ZONE_DELAY ||
        qSqrt(qPow(event->x - m_LastTouchUpEvent.x, 2) + qPow(event->y - m_LastTouchUpEvent.y, 2)) >
            DOUBLE_TAP_DEAD_ZONE_DELTA) {
        LiSendMousePositionEvent(position.x, position.y, region.w, region.h);
    }

    if (event->type == SDL_FINGERDOWN) {
        m_LastTouchDownEvent = *event;

        // Start/restart the long press timer
        SDL_RemoveTimer(m_LongPressTimer);
        m_LongPressTimer = SDL_AddTimer(LONG_PRESS_ACTIVATION_DELAY,
                                        longPressTimerCallback,
                                        nullptr);

        // Left button down on finger down
        LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT);
    }
    else if (event->type == SDL_FINGERUP) {
        m_LastTouchUpEvent = *event;

        // Cancel the long press timer
        SDL_RemoveTimer(m_LongPressTimer);
        m_LongPressTimer = 0;

        // Left button up on finger up
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);

        // Raise right button too in case we triggered a long press gesture
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
    }
}
