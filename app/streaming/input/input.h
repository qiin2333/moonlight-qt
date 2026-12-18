#pragma once

#include "settings/streamingpreferences.h"
#include "streaming/input/gamepadglyphs.h"
#include "streaming/input/gamepadsensorrate.h"
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
#include "streaming/waylandwindowmetrics.h"
#endif
#include "backend/computermanager.h"
#include "cursorshapeclassifier.h"
#include "macosdragbuttonstate.h"
#include "remotecursorupdate.h"

#include "SDL_compat.h"

#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QVariantList>

#include <atomic>
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
#include <optional>
#endif

#ifdef HAVE_WINDOWS_RAW_TOUCHPAD
#include <memory>

class WindowsTouchpadInput;
#endif

struct GamepadState {
    SDL_GameController* controller;
    SDL_JoystickID jsId;
    short index;

#if SDL_VERSION_ATLEAST(2, 0, 14)
    uint32_t supportedButtonFlags;
    uint32_t capabilities;
    uint8_t type;
#endif

#if !SDL_VERSION_ATLEAST(2, 0, 9)
    SDL_Haptic* haptic;
    int hapticMethod;
    int hapticEffectId;
#endif

    SDL_TimerID mouseEmulationTimer;
    // Copied here when emulation activates: the SDL timer callback is
    // static and can't reach the handler's m_GamepadDeadzone
    int mouseEmulationDeadzonePercent;
    // Mask of emulated mouse buttons this session is holding down
    int mouseEmulationButtonsHeld;
    // Combo edge latch: a combo fires once per press and re-arms only after
    // one of its own buttons is released (extra held buttons don't re-arm)
    bool quitComboLatched;
    bool statsComboLatched;
    uint32_t lastStartDownTime;

    bool clickpadButtonEmulationEnabled;
    bool emulatedClickpadButtonDown;

#if SDL_VERSION_ATLEAST(2, 0, 14)
    GamepadSensorRate::PeriodMs gyroReportPeriodMs;
    float lastGyroEventData[SDL_arraysize(SDL_ControllerSensorEvent::data)];
    uint32_t lastGyroEventTime;

    GamepadSensorRate::PeriodMs accelReportPeriodMs;
    float lastAccelEventData[SDL_arraysize(SDL_ControllerSensorEvent::data)];
    uint32_t lastAccelEventTime;
#endif

    int buttons;
    short lsX, lsY;
    short rsX, rsY;
    unsigned char lt, rt;
};


struct DualSenseOutputReport{
    uint8_t validFlag0;
    uint8_t validFlag1;

    /* For DualShock 4 compatibility mode. */
    uint8_t motorRight;
    uint8_t motorLeft;

    /* Audio controls */
    uint8_t reserved[4];
    uint8_t muteButtonLed;

    uint8_t powerSaveControl;
    uint8_t rightTriggerEffectType;
    uint8_t rightTriggerEffect[DS_EFFECT_PAYLOAD_SIZE];
    uint8_t leftTriggerEffectType;
    uint8_t leftTriggerEffect[DS_EFFECT_PAYLOAD_SIZE];
    uint8_t reserved2[6];

    /* LEDs and lightbar */
    uint8_t validFlag2;
    uint8_t reserved3[2];
    uint8_t lightbarSetup;
    uint8_t ledBrightness;
    uint8_t playerLeds;
    uint8_t lightbarRed;
    uint8_t lightbarGreen;
    uint8_t lightbarBlue;
};

// activeGamepadMask is a short, so we're bounded by the number of mask bits
#define MAX_GAMEPADS 16

#define MAX_FINGERS 2

#define MAX_TOUCHPAD_FRAME_CONTACTS 5

#define TOUCHPAD_SCROLL_SUPPRESSION_TIMEOUT_MS 500

// 主机（至少 Sunshine + DXGI 桌面复制）会把"光标可见"这一位翻来翻去：实测每秒五到
// 十次成对的 hidden → shown，形状和 shapeId 都没变。照做就是肉眼可见的闪烁。所以隐藏
// 要等它稳定这么久才生效，显示立即生效 —— 真正的隐藏（游戏自己藏光标）会一直保持，
// 只是晚这么点生效，看不出来；而成对的抖动会被整段吞掉。
#define REMOTE_CURSOR_HIDE_DEBOUNCE_MS 150

#ifdef HAVE_MACOS_NATIVE_TOUCHPAD
// macOS reports trackpad contacts and promoted mouse clicks through separate
// SDL event paths. Keep the click correlation window deliberately short to
// avoid consuming an unrelated click from a physical mouse.
#define MACOS_TOUCHPAD_TAP_MAX_DURATION_MS 500
#define MACOS_TOUCHPAD_CLICK_CORRELATION_TIMEOUT_MS 250
#define MACOS_TOUCHPAD_TAP_MAX_MOVEMENT 0.01f
#define MACOS_SYSTEM_DRAG_RELEASE_RETRY_MS 250
#endif

#define GAMEPAD_HAPTIC_METHOD_NONE 0
#define GAMEPAD_HAPTIC_METHOD_LEFTRIGHT 1
#define GAMEPAD_HAPTIC_METHOD_SIMPLERUMBLE 2

#define GAMEPAD_HAPTIC_SIMPLE_HIFREQ_MOTOR_WEIGHT 0.33
#define GAMEPAD_HAPTIC_SIMPLE_LOWFREQ_MOTOR_WEIGHT 0.8

class SdlInputHandler
{
public:
    explicit SdlInputHandler(StreamingPreferences& prefs, int streamWidth, int streamHeight,
                             bool enablePhysicalDualSenseHaptics);

    ~SdlInputHandler();

    void setWindow(SDL_Window* window, bool videoStretched);

#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
    void setWaylandWindowCoordinateMetrics(WaylandWindowMetrics::CoordinateMetrics metrics);
#endif

    void handleKeyEvent(SDL_KeyboardEvent* event);

    void handleMouseButtonEvent(SDL_MouseButtonEvent* event);

    void handleMouseMotionEvent(SDL_MouseMotionEvent* event);

    void handleMouseWheelEvent(SDL_MouseWheelEvent* event);

    void handleControllerAxisEvent(SDL_ControllerAxisEvent* event);

    void handleControllerButtonEvent(SDL_ControllerButtonEvent* event);

    void handleControllerDeviceEvent(SDL_ControllerDeviceEvent* event, bool notifyHost = true);

    void notifyHostOfConnectedGamepads();

#if SDL_VERSION_ATLEAST(2, 0, 14)
    void handleControllerSensorEvent(SDL_ControllerSensorEvent* event);

    void handleControllerTouchpadEvent(SDL_ControllerTouchpadEvent* event);
#endif

#if SDL_VERSION_ATLEAST(2, 24, 0)
    void handleJoystickBatteryEvent(SDL_JoyBatteryEvent* event);
#endif

    void handleJoystickArrivalEvent(SDL_JoyDeviceEvent* event);

    void sendText(QString& string);

    void rumble(uint16_t controllerNumber, uint16_t lowFreqMotor, uint16_t highFreqMotor);

    void rumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger);

    void stopAllRumble();

    void setMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz);

    void setControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b);

    void setAdaptiveTriggers(uint16_t controllerNumber, DualSenseOutputReport *report);

    int getDualSenseHapticsControllerNumber(SDL_JoystickID* instanceId = nullptr) const;

    // 提示文案用的手柄 UI 风格：取第一只已连接手柄，未连接回落 Xbox 布局
    GamepadUiStyle getGamepadUiStyle() const;

    StreamingPreferences::GamepadQuitCombo getGamepadQuitCombo() const
    {
        return m_GamepadQuitCombo;
    }

    void handleTouchFingerEvent(SDL_TouchFingerEvent* event);

#ifdef HAVE_WINDOWS_PEN_INPUT
    bool handleWindowsPenPointerMessage(unsigned int message, Uint64 wParam);
#endif

    void flushPendingTouchpadFrameEvent();

#if defined(HAVE_MACOS_NATIVE_TOUCHPAD) && defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    bool hasPendingMacSystemDragRelease() const
    {
        return m_MacSystemDragButton.hasPendingRelease();
    }
    void retryPendingMacSystemDragRelease();
#endif

    // 去抖窗口到期，把主机要求的隐藏落实下去
    void flushPendingRemoteCursorHide();

    int getAttachedGamepadMask();

    // Release locally held keys. Connection-boundary cleanup can also include the
    // forwarded-key ledger and decide whether to clear it after the attempt.
    void raiseAllKeys(bool clearLocalKeys = true, bool includeForwardedKeys = false,
                      bool clearForwardedKeys = false);
    bool hasKeysDown() const { return !m_KeysDown.isEmpty(); }

    void notifyMouseLeave();

    void notifyFocusLost();

    void notifyFocusGained();

    bool isCaptureActive();

    bool isSystemKeyCaptureActive();

    void setCaptureActive(bool active);

    void updateKeyboardGrabState();

    void updatePointerRegionLock();

    void updateRemoteCursor(const RemoteCursorUpdate& update);

    // 显示器变化后按新的 backing 比例重建远端光标（只有 macOS 需要）
    void refreshRemoteCursorScale();

    int synchronizeLocalCursorMode();

    int getLocalCursorMode() const;

    StreamingPreferences::MouseMode getMouseMode() const { return m_MouseMode; }

    static
    QString getUnmappedGamepads();

    // KeyCombo 枚举（公开以便 OverlayMenu 等外部组件调用）
    enum KeyCombo {
        KeyComboQuit,
        KeyComboUngrabInput,
        KeyComboToggleFullScreen,
        KeyComboToggleStatsOverlay,
        KeyComboToggleMouseMode,
        KeyComboToggleCursorHide,
        KeyComboToggleMinimize,
        KeyComboPasteText,
        KeyComboTogglePointerRegionLock,
        KeyComboQuitAndExit,
        KeyComboToggleKeyboardGrab,
        KeyComboMax
    };

    // 公开 performSpecialKeyCombo 以便从悬浮菜单调用
    void performSpecialKeyCombo(KeyCombo combo);
    KeyCombo matchSpecialKeyCombo(const SDL_KeyboardEvent& event) const;
    static QVariantList streamingKeyboardShortcuts(bool hasDesktopEnvironment);
    static QString gamepadQuitComboText(GamepadUiStyle style,
                                        StreamingPreferences::GamepadQuitCombo combo,
                                        bool swapFaceButtons);

    // The Sunshine shortcut needs actual modifier key events, not only the
    // modifier bitmask. Only the overlay invokes this synthetic chord.
    void requestHostCursorToggle();

    void showMouseModeNotification(bool includeMouseMode, int cursorResult);

    // Session calls this when the launch warning already taught the toggle
    // shortcut, so in-stream notices start condensed.
    void setMouseModeShortcutHintShown(bool shown) { m_MouseModeShortcutHintShown = shown; }

    // Toggle gamepad mouse emulation for the first connected gamepad
    bool toggleGamepadMouseEmulation();

    // Check if any gamepad has mouse emulation currently active
    bool isMouseEmulationActive();

    // Release emulation mouse buttons still held by the host. Emulation can
    // end (hot-unplug, long-press/menu deactivation) with buttons down, and
    // the per-button release path only runs while the timer is live.
    void releaseMouseEmulationButtons(GamepadState* state);

    // Whether any OTHER gamepad's active emulation session still holds flag;
    // shared host buttons must not be released on behalf of another session
    bool anotherSessionOwnsEmulatedButton(const GamepadState* state, int flag) const;

    // Actual slot occupancy, unlike getAttachedGamepadMask() which reports
    // 0x1 in single-controller mode even with no physical gamepad
    bool hasConnectedGamepads() const;

    bool getGamepadQuitEnabled() const { return m_GamepadQuitEnabled; }

    // Update the gamepad mouse setting at runtime
    void setGamepadMouse(bool enabled) { m_GamepadMouse = enabled; }
    SDL_Rect getVideoRegion(int windowWidth, int windowHeight) const;

private:
    bool isAbsoluteMouseMode() const
    {
        return StreamingPreferences::isAbsoluteMouseMode(m_MouseMode);
    }
    void getWindowCoordinateSize(int* width, int* height) const;
    SDL_Rect getVideoRegion() const;
    static bool isMouseInVideoRegion(int mouseX, int mouseY, const SDL_Rect& region);

    qreal getRemoteCursorScale() const;

    GamepadState*
    findStateForGamepad(SDL_JoystickID id);

    void sendGamepadState(GamepadState* state);

    void sendGamepadBatteryState(GamepadState* state, SDL_JoystickPowerLevel level);

    void sendGamepadArrival(GamepadState* state, SDL_JoystickPowerLevel powerLevel);

    void handleAbsoluteFingerEvent(SDL_TouchFingerEvent* event);

    void emulateAbsoluteFingerEvent(SDL_TouchFingerEvent* event, SDL_Point position,
                                    const SDL_Rect& region);

    void disableTouchFeedback();
    static bool isPenTouchDevice(SDL_TouchID touchId);

#ifdef HAVE_WINDOWS_PEN_INPUT
    bool initializeWindowsPenInput();
    bool trySendWindowsPenCancel();
    void cancelWindowsPenInput(bool suppressPointer = false);
    void routeWindowsPenPointerToSdl(Uint32 pointerId);
    void recordWindowsPenHistoryStats(Uint32 availableSamples, Uint32 replayedSamples);
    void shutdownWindowsPenInput(bool suppressPointer = false);
#endif

    void handleRelativeFingerEvent(SDL_TouchFingerEvent* event);

    void cancelRelativeTouchpadState();

    void handleNativeTouchpadEvent(SDL_TouchFingerEvent* event);

    void sendPendingTouchpadFrame();

    void cancelSdlTouchpadContacts();

    void cancelNativeTouchpadContacts();

    void selectNativeTouchpadTransport();

    void transitionNativeTouchpadToSoftwarePointer();

    int getCapturedCursorVisibilityState() const;

    void applyCapturedCursorState();

    void resetRemoteCursor();

    // 换上新的远端光标并接手它的所有权，顺带放掉旧的那只
    void installRemoteCursor(SDL_Cursor* cursor);

    // 认位图里的标准形状，认出来就换成本机的系统光标。返回 false 表示没认出来，
    // 调用方该回退去画主机位图。
    bool tryUseNativeRemoteCursor(const RemoteCursorUpdate& update);

    // 应用主机推来的显隐状态：显示立即生效，隐藏要等去抖窗口坐实。
    void updateRemoteCursorVisibility(bool visible);

    void cancelPendingRemoteCursorHide();

    struct NativeTouchpadContact {
        uint8_t eventType;
        uint32_t pointerId;
        float x;
        float y;
        float pressure;
    };

    void sendNativeTouchpadContacts(const NativeTouchpadContact* contacts, int contactCount,
                                    bool transitionToSoftwarePointer = true,
                                    uint8_t buttonState = 0,
                                    uint16_t deviceWidthMm = 0,
                                    uint16_t deviceHeightMm = 0);

#ifdef HAVE_MACOS_NATIVE_TOUCHPAD
    void updateMacTouchpadGesture(const SDL_TouchFingerEvent* event);

    bool sendMacTouchpadButtonState(bool down);

    bool shouldSuppressMacTouchpadMouseButtonEvent(const SDL_MouseButtonEvent* event);

    void resetMacTouchpadState();
#endif

#ifdef HAVE_WINDOWS_RAW_TOUCHPAD
    void handleWindowsTouchpadFrame(uint64_t deviceId,
                                    const uint32_t* pointerIds,
                                    const float* x, const float* y, const float* pressure,
                                    const uint8_t* touching,
                                    int contactCount, bool hasContactFrame,
                                    bool buttonDown, uint16_t deviceWidthMm,
                                    uint16_t deviceHeightMm);

    void cancelWindowsTouchpadContacts(uint64_t deviceId = 0);

    void sendWindowsTouchpadMouseButton(bool down);

    bool shouldSuppressWindowsTouchpadMouseEvent(Uint32 mouseId);
    bool shouldSuppressWindowsTouchpadMouseButtonEvent(const SDL_MouseButtonEvent* event);

    friend class WindowsTouchpadInput;
#endif

    static
    Uint32 longPressTimerCallback(Uint32 interval, void* param);

    static
    Uint32 mouseEmulationTimerCallback(Uint32 interval, void* param);

    static
    Uint32 releaseLeftButtonTimerCallback(Uint32 interval, void* param);

    static
    Uint32 releaseRightButtonTimerCallback(Uint32 interval, void* param);

    static
    Uint32 dragTimerCallback(Uint32 interval, void* param);

    static
    Uint32 remoteCursorHideTimerCallback(Uint32 interval, void* param);

    SDL_Window* m_Window;
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
    std::optional<WaylandWindowMetrics::CoordinateMetrics> m_WaylandCoordinateMetrics;
#endif
    bool m_MultiController;
    bool m_GamepadMouse;
    bool m_EnableDualSenseHaptics;
    bool m_SwapMouseButtons;
    bool m_SwapWinAltKeys;
    bool m_ReverseScrollDirection;
    bool m_SwapFaceButtons;
    StreamingPreferences::GamepadQuitCombo m_GamepadQuitCombo;
    // Cached at construction: the opt-out env var doesn't change mid-session
    bool m_GamepadQuitEnabled;
    int m_GamepadDeadzone;

    bool m_NeedsManualCaptureOnLeave;
    bool m_MouseWasInVideoRegion;
    bool m_PendingMouseButtonsAllUpOnVideoRegionLeave;
    bool m_PointerRegionLockActive;
    bool m_PointerRegionLockToggledByUser;
    StreamingPreferences::PointerRegionLockMode m_PointerRegionLockMode;

    int m_GamepadMask;
    GamepadState m_GamepadState[MAX_GAMEPADS];
    QSet<uint32_t> m_KeysDown;
    QSet<uint32_t> m_ForwardedKeys;
    bool m_FakeMouseCaptureActive;
    bool m_KeyboardCaptureActive;
    QString m_OldIgnoreDevices;
    QString m_OldIgnoreDevicesExcept;
    QStringList m_IgnoreDeviceGuids;
    StreamingPreferences::CaptureSysKeysMode m_CaptureSystemKeysMode;
    StreamingPreferences::MouseMode m_MouseMode;
    StreamingPreferences::MouseMode m_LastAbsoluteMouseMode;
    bool m_VideoStretched = false;
    bool m_HostCursorHintShown = false;
    bool m_CursorFallbackHintShown = false;
    bool m_MouseModeShortcutHintShown = false;
    std::atomic<int> m_LocalCursorMode;
    bool m_RemoteCursorVisible;
    SDL_Cursor* m_RemoteCursor;
    // 上一次的识别结果。用来挡掉"主机重复推同一形状"时的无谓重建，也用来只在结果
    // 变化时打一次未识别的度量日志。
    NativeCursorShape m_LastCursorClass;
    // 最后一份成功建出光标的位图形状，以及当时用的 backing 比例。换成系统光标时会
    // 清掉 m_HasLastCursorShape —— 系统光标不受 backing 比例影响，不需要重建。
    RemoteCursorUpdate m_LastCursorShape;
    bool m_HasLastCursorShape;
    qreal m_RemoteCursorScale;
    // 隐藏的去抖定时器。见 updateRemoteCursorVisibility()。
    SDL_TimerID m_RemoteCursorHideTimer;

    const bool m_HasDesktopEnvironment;

    SDL_TouchFingerEvent m_LastTouchDownEvent;
    SDL_TouchFingerEvent m_LastTouchUpEvent;
    SDL_TimerID m_LongPressTimer;
    int m_StreamWidth;
    int m_StreamHeight;
    bool m_AbsoluteTouchMode;
    bool m_DisabledTouchFeedback;

#ifdef HAVE_WINDOWS_PEN_INPUT
    struct WindowsPenHistoryStats {
        Uint32 lastReportTicks;
        Uint32 updateCount;
        Uint32 availableSamples;
        Uint32 replayedSamples;
        Uint32 droppedSamples;
        Uint32 maxDepth;
    };

    void* m_WindowsPenWindow;
    void* m_WindowsPenSubclassContext;
    Uint32 m_WindowsPenPointerId;
    Uint32 m_WindowsPenFallbackPointerId;
    Uint32 m_WindowsPenSuppressedPointerId;
    bool m_WindowsPenSubclassInstalled;
    bool m_WindowsPenPointerTracked;
    bool m_WindowsPenCancelPending;
    Uint32 m_WindowsPenLastSentStateKey;
    bool m_WindowsPenLastSentStateValid;
    WindowsPenHistoryStats m_WindowsPenHistoryStats;
#endif

    enum NativeTouchpadTransport {
        NTT_UNKNOWN,
        NTT_FRAME,
        NTT_INDIVIDUAL,
        NTT_SOFTWARE_POINTER,
    };

    bool m_NativeTouchpadEnabled;
    bool m_TouchpadFlushEventQueued;
    NativeTouchpadTransport m_NativeTouchpadTransport;
    SDL_TouchID m_PendingTouchpadId;
    Uint32 m_PendingTouchpadTimestamp;
    int m_PendingTouchpadContactCount;
    NativeTouchpadContact m_PendingTouchpadContacts[MAX_TOUCHPAD_FRAME_CONTACTS];
    SDL_TouchID m_ActiveTouchpadId;
    QHash<SDL_FingerID, NativeTouchpadContact> m_ActiveTouchpadContacts;
    QSet<SDL_FingerID> m_IgnoredTouchpadContacts;
    Uint32 m_LastTouchpadScrollTimestamp;

#ifdef HAVE_MACOS_NATIVE_TOUCHPAD
    Uint32 m_MacTouchpadSuppressedMouseButtons;
    Uint32 m_MacTouchpadPendingTapButtons;
    Uint32 m_MacTouchpadLastTapTimestamp;
    Uint32 m_MacTouchpadGestureStartTimestamp;
    SDL_FingerID m_MacTouchpadGesturePrimaryFinger;
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    bool useMacSystemDrag(const SDL_TouchFingerEvent* event);
    QSet<SDL_FingerID> m_MacSystemDragContacts;
    SDL_TouchID m_MacSystemDragDevice = 0;
    SDL_TouchID m_MacTouchpadGestureDevice = 0;
    MacSystemDragButtonState m_MacSystemDragButton;
    Uint32 m_MacSystemDragLastRetry = 0;
    bool m_MacSystemDragRetryScheduled = false;
#endif
    QSet<SDL_FingerID> m_MacTouchpadGestureContacts;
    float m_MacTouchpadGestureStartX;
    float m_MacTouchpadGestureStartY;
    int m_MacTouchpadGestureMaxContacts;
    bool m_MacTouchpadGestureMoved;
    bool m_MacTouchpadGestureHadPhysicalButton;
    bool m_MacTouchpadButtonDown;
#endif

#ifdef HAVE_WINDOWS_RAW_TOUCHPAD
    QHash<uint32_t, NativeTouchpadContact> m_ActiveWindowsTouchpadContacts;
    uint64_t m_ActiveWindowsTouchpadDevice;
    Uint32 m_LastWindowsTouchpadFrameTicks;
    Uint32 m_SuppressedWindowsTouchpadMouseButtons;
    bool m_WindowsTouchpadButtonDown;
    bool m_WindowsTouchpadButtonUsesMouseFallback;
    uint16_t m_WindowsTouchpadWidthMm;
    uint16_t m_WindowsTouchpadHeightMm;
    std::unique_ptr<WindowsTouchpadInput> m_WindowsTouchpadInput;
#endif

    SDL_TouchFingerEvent m_TouchDownEvent[MAX_FINGERS];
    SDL_TimerID m_LeftButtonReleaseTimer;
    SDL_TimerID m_RightButtonReleaseTimer;
    SDL_TimerID m_DragTimer;
    char m_DragButton;
    int m_NumFingersDown;

    static const int k_ButtonMap[];
};
