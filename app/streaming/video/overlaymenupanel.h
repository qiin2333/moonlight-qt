#pragma once

#include "overlayrasterwindow.h"
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPoint>
#include <QFont>
#include <QIcon>
#include <QHash>
#include <QVector>
#include <QSurfaceFormat>
#include <QElapsedTimer>
#include <QTimer>
#include <QPropertyAnimation>
#include <QVariantAnimation>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "streaming/input/gamepadglyphs.h"
#include "overlaywindowpolicy.h"

/**
 * OverlayMenuPanel - Multi-level Qt overlay menu for streaming sessions.
 *
 * Rendered by OS compositor (DWM), completely independent of the
 * D3D11/SDL/EGL video rendering pipeline.
 *
 * Menu structure:
 *   Level 0 (Top):      Quick Actions >, Menu Position >, Frame Rate >, Bitrate >, Fullscreen,
 *                        Playback volume >, Microphone [toggle], Disconnect
 *   Level 1 (Actions):  Quit, Performance Stats, Minimize, ...
 *   Level 2 (Bitrate):  piecewise-linear scrubber row + 1/2/5/10/20/30/50/100 Mbps presets
 *   Level 3 (Position): Top, Right, Left, Floating button, Disabled
 *   Level 4 (Mouse):    Mouse mode, cursor source, host cursor, capture
 *   Level 5 (Volume):   Local playback volume, 0–100%
 *   Level 6 (Framerate): common tiers up to the highest attached display
 *                        rate; session-only, never persisted
 *   Level 7 (USB):      Remote USB devices when supported
 *   Developer builds may append a function-test panel entry.
 *
 * Sub-level navigation uses a title bar with back button (◂ Title).
 * Square industrial theme matching Theme.qml, with hard shadows and brand accents.
 */
class OverlayMenuPanel : public OverlayRasterWindow
{
    Q_OBJECT
public:
    enum class MenuAction
    {
        // Quick actions (keyboard shortcuts)
        Quit,
        QuitAndExit,
        ToggleFullScreen,
        ToggleStatsOverlay,
        ToggleMouseMode,
        ToggleCursorHide,
        ToggleHostCursor,
        ToggleMinimize,
        UngrabInput,
        PasteText,
        TogglePointerRegionLock,
        ShowHostFiles,
        SelectRemoteUsbDevice,
        ReleaseRemoteUsbDevice,
        // Microphone
        ToggleMicrophone,
        // Gamepad mouse emulation
        ToggleGamepadMouse,
        // Set bitrate to the kbps value carried in MenuItem::payload.
        // Handled inside the panel (slider row + presets); never dispatched.
        SetBitrate,
        // Set the stream frame rate to the FPS value carried in
        // MenuItem::payload. Handled inside the panel (preset rows); never
        // dispatched. Session-only: the change is never written back to the
        // saved preferences.
        SetFramerate,
        SetMenuPlacementTop,
        SetMenuPlacementRight,
        SetMenuPlacementLeft,
        SetMenuPlacementButton,
        SetMenuPlacementDisabled,
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
        OpenStylusReplayPanel,
#endif
        MenuActionMax
    };

    enum class FileMappingState {
        Unknown,
        Checking,
        Unavailable,
        Available,
        Mounting,
        Open,
        Error
    };

    enum class RemoteUsbState {
        Unavailable,
        Discovering,
        Available,
        Opening,
        Open,
        Stopping,
        Error
    };

    struct RemoteUsbDevice {
        QString id;
        QString label;
        QString detail;
        bool supported = true;
    };

    enum class MenuItemType {
        Action,     // dispatch action + close menu
        SubMenu,    // navigate to sub-level
        Toggle,     // dispatch action, toggle visual state, keep menu open
        Back,       // navigate back to top level
        Slider,     // in-row value scrubber (drag/wheel/gamepad); keeps menu open
    };

    using ActionCallback = std::function<void(MenuAction)>;
    using CloseCallback  = std::function<void()>;
    using RemoteUsbDeviceCallback = std::function<void(const QString&)>;
    using RemoteUsbReleaseCallback = std::function<void()>;
    // Fired when a bitrate adjustment settles (debounced while scrubbing,
    // immediate for preset taps). The value is in kbps.
    using BitrateChangeCallback = std::function<void(int)>;
    // Fired when a frame rate preset is tapped. The value is in FPS and
    // applies to the current session only. The Session decides whether and
    // how the value reaches the host, then reconciles the panel state via
    // updateFramerateState().
    using FramerateChangeCallback = std::function<void(int)>;

    explicit OverlayMenuPanel(QWindow* parent = nullptr,
                              OverlayWindowMode windowMode = OverlayWindowMode::Detached,
                              bool fullscreenShortcutEnabled = true);
    ~OverlayMenuPanel() override;

    void setActionCallback(ActionCallback cb) { m_ActionCallback = cb; }
    void setCloseCallback(CloseCallback cb)   { m_CloseCallback = cb; }
    void setRemoteUsbDeviceCallback(RemoteUsbDeviceCallback cb) {
        m_RemoteUsbDeviceCallback = std::move(cb);
    }
    void setRemoteUsbReleaseCallback(RemoteUsbReleaseCallback cb) {
        m_RemoteUsbReleaseCallback = std::move(cb);
    }
    void setBitrateChangeCallback(BitrateChangeCallback cb) {
        m_BitrateChangeCallback = std::move(cb);
    }
    void setFramerateChangeCallback(FramerateChangeCallback cb)
    {
        m_FramerateChangeCallback = std::move(cb);
    }

    // Human-readable bitrate label shared with toast/log formatting.
    static QString formatBitrateKbps(int kbps);

    // Position the panel at the right edge of the given Qt logical parent rect.
    void showAtRightEdge(int parentX, int parentY, int parentW, int parentH,
                         std::optional<QPoint> pointerGlobalPosition = std::nullopt,
                         bool closeWhenPointerOutside = true);

    // Position the panel at the left edge of the given Qt logical parent rect.
    void showAtLeftEdge(int parentX, int parentY, int parentW, int parentH,
                        std::optional<QPoint> pointerGlobalPosition = std::nullopt,
                        bool closeWhenPointerOutside = true);

    // Position the panel at the top edge of the given Qt logical parent rect.
    void showAtTopEdge(int parentX, int parentY, int parentW, int parentH,
                       std::optional<QPoint> pointerGlobalPosition = std::nullopt,
                       bool closeWhenPointerOutside = true);

    // Position the panel at a specific point in the parent rect's coordinate space.
    void showAtCursor(int parentX, int parentY, int parentW, int parentH,
                      const QPoint& cursorPosition, bool pointerTriggered = true);

    void closeMenu();
    void dismissOnOutsideClick(const QPoint& parentPosition);
    void dismissOnOutsidePointerMove(const QPoint& parentPosition);
    bool isMenuVisible() const { return m_Visible; }
    bool isClosing() const { return m_Closing; }
    // A mixer completion can submit a final queued write after the menu closes.
    bool needsEventProcessing() const { return m_Visible || m_Closing || m_SystemVolumeBusy; }

    // Update dynamic state before showing the menu
    void updateMicrophoneState(bool enabled);
    void updateBitrateState(int bitrateKbps);
    // Push the authoritative frame-rate state: the current session FPS and
    // the refresh rates offered as presets. Rebuilds the preset rows when
    // either changes and re-marks the active preset. Session-only.
    void updateFramerateState(int currentFps, const QVector<int>& availableRefreshRates);
    void setPlaybackVolume(int percent);
    void setSystemVolume(int percent);
    bool systemVolumeBusy() const { return m_SystemVolumeBusy; }
    void setSystemVolumeBusy(bool busy) { m_SystemVolumeBusy = busy; }
    bool volumePageVisible() const;
    void updateMenuPositionState(MenuAction activePlacementAction);
    void updateGamepadMouseState(bool enabled);
    void updateMouseState(bool absolute, bool localCursor, bool sunshineHost, bool captured);
    void updateFileMappingState(FileMappingState state, const QString& detail);
    void updateRemoteUsbState(bool available,
                              RemoteUsbState state,
                              std::vector<RemoteUsbDevice> devices,
                              const QString& activeDeviceId,
                              const QString& detail);
    // 手柄在位状态、UI 风格、swapFaceButtons 与退出组合键 glyph 文案：菜单
    // 打开前由 Session 推送，任一变化即重建菜单级（手柄专属条目与按键提示
    // 跟着变）
    void setGamepadHints(bool has, GamepadUiStyle style, bool swapFaceButtons,
                         const QString& quitComboGlyphs)
    {
        if (m_HasGamepads != has || m_GamepadUiStyle != style ||
            m_SwapFaceButtons != swapFaceButtons || m_QuitComboGlyphs != quitComboGlyphs) {
            m_HasGamepads = has;
            m_GamepadUiStyle = style;
            m_SwapFaceButtons = swapFaceButtons;
            m_QuitComboGlyphs = quitComboGlyphs;
            buildMenuLevels();
        }
    }

    // Gamepad navigation
    void gamepadMoveUp();
    void gamepadMoveDown();
    void gamepadSelect();
    void gamepadBack();
    // Step the focused slider row (DPAD left/right); direction is -1 or +1.
    // Rapid consecutive presses accelerate bitrate only.
    void gamepadAdjustSlider(int direction);

signals:
    void playbackVolumeChanged(int percent);
    void systemVolumeRequested(int percent);
    void volumePageOpened();

protected:
    void paintOverlay(QPainter& painter) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    bool event(QEvent* event) override;

private:
    struct MenuItem {
        QString      label;
        QString      detail;       // shortcut key, status text, or "✓"
        MenuItemType type;
        MenuAction   action;
        int          targetLevel;  // for SubMenu: which level to navigate to
        bool         enabled;
        bool         toggleState;  // for Toggle: current on/off state
        bool         separatorAfter; // draw group separator after this item
        QString      payload;      // opaque action payload; never rendered

        MenuItem(QString label,
                 QString detail,
                 MenuItemType type,
                 MenuAction action,
                 int targetLevel,
                 bool enabled,
                 bool toggleState,
                 bool separatorAfter,
                 QString payload = {})
            : label(std::move(label)),
              detail(std::move(detail)),
              type(type),
              action(action),
              targetLevel(targetLevel),
              enabled(enabled),
              toggleState(toggleState),
              separatorAfter(separatorAfter),
              payload(std::move(payload))
        {
        }
    };

    struct MenuLevel {
        QString              title;
        std::vector<MenuItem> items;
    };

    enum class AnchorMode { RightEdge, LeftEdge, TopEdge, AtCursor };

    // Hit zones inside the slider row (local coordinates).
    enum class SliderZone { None, Minus, Track, Plus };

    struct SliderRowRects {
        QRect value;
        QRect track;
        QRect minus;
        QRect plus;
    };

    void buildMenuLevels();
    void navigateToLevel(int level);
    void repositionWindow();
    int rowY(int index) const;
    void revealFocusedRow();
    void cancelSliderDrag();
    void showInternal();     // shared show logic after geometry is set
    void schedulePointerOutsideCheck();
    void beginInteraction();
    void forceRepaint();     // synchronous repaint (requestUpdate is async on Windows)
    int  itemAtPos(const QPoint& pos) const;
    void dispatchActionItem(const MenuItem& item);

    // --- Bitrate slider row ---
    SliderRowRects sliderRowRects(int contentWidth, int itemY) const;
    SliderZone sliderZoneAt(const QPoint& localPos, int rowIdx) const;
    double sliderFraction(int row) const;
    void setSliderFromFraction(int row, double fraction);
    void setVolumeRow(int row, int percent);
    void setBitrateKbps(int bitrateKbps);           // clamp + refresh + schedule commit
    void adjustSliderStep(int row, int direction, int multiplier);
    void selectBitratePreset(const MenuItem& item); // snap to preset + commit now
    void commitBitrateNow();                        // flush pending change to callback
    void refreshBitrateDetails();                   // level-0 detail + preset checkmarks
    void rebuildFramerateLevel();   // preset rows: base list + display rate + active FPS
    void refreshFramerateDetails(); // level-0 detail + preset checkmarks
    void selectFrameratePreset(const MenuItem& item);

    std::vector<MenuLevel> m_MenuLevels;
    int  m_CurrentLevel;
    int  m_HoveredIndex;
    bool m_Visible;
    const bool m_FullscreenShortcutEnabled;
    bool m_AbsoluteMouse = true;
    bool m_LocalCursor = true;
    bool m_SunshineCursorShortcut = false;
    bool m_MouseCaptured = true;
    bool m_HasGamepads;
    GamepadUiStyle m_GamepadUiStyle;
    bool m_SwapFaceButtons;
    QString m_QuitComboGlyphs;
    FileMappingState m_FileMappingState;
    QString m_FileMappingDetail;
    bool m_RemoteUsbAvailable;
    bool m_RemoteUsbNeedsActivation = false;
    RemoteUsbState m_RemoteUsbState;
    std::vector<RemoteUsbDevice> m_RemoteUsbDevices;
    QString m_RemoteUsbActiveDeviceId;
    QString m_RemoteUsbDetail;

    ActionCallback m_ActionCallback;
    CloseCallback  m_CloseCallback;
    RemoteUsbDeviceCallback m_RemoteUsbDeviceCallback;
    RemoteUsbReleaseCallback m_RemoteUsbReleaseCallback;
    BitrateChangeCallback m_BitrateChangeCallback;
    FramerateChangeCallback m_FramerateChangeCallback;

    // Bitrate slider state. m_BitrateKbps is the on-screen value;
    // m_CommittedBitrateKbps is the last value sent to the callback.
    int m_BitrateKbps = 10000;
    // Session frame rate state (never persisted). m_AvailableRefreshRates:
    // attached displays' refresh rates, expanded into tiers by the panel.
    int m_ActiveFps = 0;
    QVector<int> m_AvailableRefreshRates;
    int m_PlaybackVolume = 100;
    int m_SystemVolume = -1;
    bool m_SystemVolumeBusy = false;
    int m_DragRow = -1;
    int m_CommittedBitrateKbps = 10000;
    QTimer m_BitrateCommitTimer;      // debounces callback while scrubbing
    bool m_SliderDragging = false;    // pointer is scrubbing the track
    SliderZone m_SliderPressedZone = SliderZone::None;
    SliderZone m_SliderHotZone = SliderZone::None;
    qreal m_WheelAccum = 0.0;         // high-resolution wheel accumulation
    QElapsedTimer m_SliderAdjustClock; // gamepad repeat acceleration window
    int m_SliderAdjustStreak = 0;

    // Parent rect in the panel's coordinate space. This is global for detached
    // desktop windows and parent-local for native Wayland child surfaces.
    int m_ParentX, m_ParentY, m_ParentW, m_ParentH;
    OverlayWindowMode m_WindowMode;

    // Layout constants (logical units, Qt 6 auto-scales)
    int m_ItemHeight;
    int m_FirstRow = 0;
    int m_VisibleRows = 0;
    int m_Padding;
    int m_MenuWidth;
    int m_ShadowMargin;
    int m_TitleHeight;
    int m_IconAreaWidth;

    // Fonts
    QFont m_LabelFont;
    QFont m_DetailFont;
    QFont m_TitleFont;
    QHash<QString, QIcon> m_MenuIcons;

    // Anti-flicker: grace period after show
    QElapsedTimer m_ShowTimer;
    QTimer m_LeaveTimer;
    bool m_CloseWhenPointerOutside;

    // Animations
    QPropertyAnimation* m_OpacityAnim;
    QPropertyAnimation* m_SlideAnim;    // animates x or y based on the anchor
    QVariantAnimation*  m_ContentSlideAnim; // animates content offset for level nav
    qreal  m_ContentOffset;   // horizontal paint offset during level transition
    bool   m_Closing;         // true while close animation is running
    QPoint m_TargetPosition;  // cached final position for show animation

    // Menu anchor mode and pointer position in the parent rect's coordinates.
    AnchorMode m_AnchorMode;
    std::optional<QPoint> m_TriggerPosition;
};
