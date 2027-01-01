#pragma once

#include <QObject>
#include <QPointer>
#include <QSize>
#include <QTimer>
#include <QVariantList>
#include <QWindow>

#include "SDL_compat.h"

class QScreen;
class SystemPropertyQueryThread;

class SystemProperties : public QObject
{
    Q_OBJECT

public:
    SystemProperties();
    ~SystemProperties();

    // Static properties queried synchronously during the constructor
    Q_PROPERTY(bool isRunningWayland MEMBER isRunningWayland CONSTANT)
    Q_PROPERTY(bool isRunningXWayland MEMBER isRunningXWayland CONSTANT)
    Q_PROPERTY(bool isWow64 MEMBER isWow64 CONSTANT)
    Q_PROPERTY(bool isDarwin MEMBER isDarwin CONSTANT)
    Q_PROPERTY(bool isLinux MEMBER isLinux CONSTANT)
    Q_PROPERTY(QString friendlyNativeArchName MEMBER friendlyNativeArchName CONSTANT)
    Q_PROPERTY(bool hasDesktopEnvironment MEMBER hasDesktopEnvironment CONSTANT)
    Q_PROPERTY(bool hasBrowser MEMBER hasBrowser CONSTANT)
    Q_PROPERTY(bool hasDiscordIntegration MEMBER hasDiscordIntegration CONSTANT)
    Q_PROPERTY(bool hasPhysicalDualSenseHaptics MEMBER hasPhysicalDualSenseHaptics CONSTANT)
    Q_PROPERTY(bool usesMaterial3Theme MEMBER usesMaterial3Theme CONSTANT)
    Q_PROPERTY(bool usesFluentTheme MEMBER usesFluentTheme CONSTANT)
    Q_PROPERTY(QString versionString MEMBER versionString CONSTANT)
    Q_PROPERTY(bool usbForwardingAvailable MEMBER usbForwardingAvailable CONSTANT)

    // Properties queried asynchronously (startAsyncLoad() must be called!)
    Q_PROPERTY(bool hasHardwareAcceleration MEMBER hasHardwareAcceleration NOTIFY hasHardwareAccelerationChanged)
    Q_PROPERTY(bool rendererAlwaysFullScreen MEMBER rendererAlwaysFullScreen NOTIFY rendererAlwaysFullScreenChanged)
    Q_PROPERTY(QString unmappedGamepads MEMBER unmappedGamepads NOTIFY unmappedGamepadsChanged)
    Q_PROPERTY(QSize maximumResolution MEMBER maximumResolution NOTIFY maximumResolutionChanged)
    Q_PROPERTY(bool supportsHdr MEMBER supportsHdr NOTIFY supportsHdrChanged)

    Q_PROPERTY(
        QSize currentScreenResolution READ currentScreenResolution NOTIFY currentDisplayModeChanged)
    Q_PROPERTY(
        QSize currentScreenSafeArea READ currentScreenSafeArea NOTIFY currentDisplayModeChanged)
    Q_PROPERTY(int currentScreenFps READ currentScreenFps NOTIFY currentDisplayModeChanged)
    Q_PROPERTY(QString sunshineCursorShortcutText READ sunshineCursorShortcutText NOTIFY
                   sunshineShortcutTextChanged)
    Q_PROPERTY(QString sunshineDisplayShortcutText READ sunshineDisplayShortcutText NOTIFY
                   sunshineShortcutTextChanged)
    Q_PROPERTY(QString sunshineVddShortcutText READ sunshineVddShortcutText NOTIFY
                   sunshineShortcutTextChanged)

    QSize currentScreenResolution() const { return m_CurrentScreenResolution; }
    QSize currentScreenSafeArea() const { return m_CurrentScreenSafeArea; }
    int currentScreenFps() const { return m_CurrentScreenFps; }
    QString sunshineCursorShortcutText() const;
    QString sunshineDisplayShortcutText() const;
    QString sunshineVddShortcutText() const;
    Q_INVOKABLE void observeDisplayWindow(QWindow* window);
    Q_INVOKABLE bool isVideoEnhancementCapable();
    Q_INVOKABLE bool isVideoEnhancementExperimental();
    Q_INVOKABLE QString systemTrayBackend() const;
    Q_INVOKABLE bool isApplicationQuitRequested() const;
    Q_INVOKABLE QString streamingShortcutText(Qt::Key key) const;
    Q_INVOKABLE QVariantList streamingKeyboardShortcuts() const;
    Q_INVOKABLE QString appSwitchShortcutText() const;

    Q_INVOKABLE void startAsyncLoad();
    Q_INVOKABLE void prepareDecoderForStream(bool followScreenResolution);

signals:
    void unmappedGamepadsChanged();
    void hasHardwareAccelerationChanged();
    void rendererAlwaysFullScreenChanged();
    void maximumResolutionChanged();
    void supportsHdrChanged();
    void currentDisplayModeChanged();
    void sunshineShortcutTextChanged();

private:
    void startDecoderProbe();
    void finishDecoderProbe();
    void releaseDecoderProbeWindow();

    SystemPropertyQueryThread* systemPropertyQueryThread = nullptr;
    SDL_Window* testWindow = nullptr;

    // Properties set by the constructor
    bool isRunningWayland;
    bool isRunningXWayland;
    bool isWow64;
    QString friendlyNativeArchName;
    bool hasDesktopEnvironment;
    bool hasBrowser;
    bool hasDiscordIntegration;
    bool hasPhysicalDualSenseHaptics;
    QString versionString;
    bool usesMaterial3Theme;
    bool usesFluentTheme;
    bool isDarwin;
    bool isLinux;
    bool usbForwardingAvailable = false;

    // Properties only set if startAsyncLoad() is called
    bool hasHardwareAcceleration;
    bool rendererAlwaysFullScreen;
    QSize maximumResolution;
    bool supportsHdr;
    QString unmappedGamepads;

    void refreshCurrentDisplayMode();
    QPointer<QWindow> m_DisplayWindow;
    QPointer<QScreen> m_DisplayScreen;
    QTimer m_DisplayRefreshTimer;
    QSize m_CurrentScreenResolution;
    QSize m_CurrentScreenSafeArea;
    int m_CurrentScreenFps = 0;
};

