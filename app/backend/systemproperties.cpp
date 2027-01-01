#include "systemproperties.h"
#include "buildversion.h"
#include "utils.h"

#include <QGuiApplication>
#include <QLibraryInfo>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QThread>
#include <QWindow>

#if defined(Q_OS_LINUX) && !defined(EMBEDDED_BUILD) && !defined(QT_NO_SYSTEMTRAYICON)
#include <QScopedPointer>
#include "statusnotifierhost.h"
#include <private/qguiapplication_p.h>
#include <qpa/qplatformnativeinterface.h>
#include <qpa/qplatformsystemtrayicon.h>
#include <qpa/qplatformtheme.h>
#endif

#include "gui/quitawareapplication.h"
#include "gui/shortcuttext.h"
#include "settings/shortcutbindings.h"
#include "settings/streamingpreferences.h"
#include "streaming/session.h"
#include "streaming/streamutils.h"
#include "streaming/video/videoenhancement.h"

#ifdef Q_OS_WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

class SystemPropertyQueryThread : public QThread
{
public:
    SystemPropertyQueryThread(SDL_Window* window, QObject* parent)
        : QThread(parent), m_Window(window)
    {
        setObjectName("System Properties Async Query Thread");
    }

    bool hasHardwareAcceleration = false;
    bool rendererAlwaysFullScreen = false;
    bool supportsHdr = false;
    QSize maximumResolution{ 0, 0 };

private:
    void run() override
    {
        Session::getDecoderInfo(m_Window, hasHardwareAcceleration, rendererAlwaysFullScreen,
                                supportsHdr, maximumResolution);
    }

    SDL_Window* const m_Window;
};

SystemProperties::SystemProperties()
{
    versionString = QString(VERSION_STR);
    hasDesktopEnvironment = WMUtils::isRunningDesktopEnvironment();
    isRunningWayland = WMUtils::isRunningWayland();
    isRunningXWayland = isRunningWayland && QGuiApplication::platformName() == "xcb";
    // Keep in sync with the style selection in main.cpp
    usesFluentTheme = QLibraryInfo::version() >= QVersionNumber(6, 8, 0);
    usesMaterial3Theme = !usesFluentTheme && QLibraryInfo::version() >= QVersionNumber(6, 5, 0);

    // Sunshine shortcut labels name the physical keys that reach the
    // host as Ctrl and Alt, so they change with these preferences.
    StreamingPreferences* prefs = StreamingPreferences::get();
    connect(prefs, &StreamingPreferences::swapWinAltKeysChanged, this,
            &SystemProperties::sunshineShortcutTextChanged);
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    connect(prefs, &StreamingPreferences::macKeyMappingEnabledChanged, this,
            &SystemProperties::sunshineShortcutTextChanged);
    connect(prefs, &StreamingPreferences::macWindowsKeysChanged, this,
            &SystemProperties::sunshineShortcutTextChanged);
#endif

#ifdef Q_OS_DARWIN
    isDarwin = true;
#else
    isDarwin = false;
#endif

#ifdef Q_OS_LINUX
    isLinux = true;
#else
    isLinux = false;
#endif

#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || defined(Q_OS_LINUX)
    // Windows attaches to an external usbipd-win server; macOS ships the
    // moonlight-usbd helper (usbipdcpp) inside the app bundle; Linux wraps
    // the standard usbip-host kernel stack (usbip + usbipd daemon).
    // The Android service is future work; see the platform table in
    // docs/remote-usb-reverse-tunnel.md.
    usbForwardingAvailable = true;
#endif

    QString nativeArch = QSysInfo::currentCpuArchitecture();

#ifdef Q_OS_WIN32
    {
        USHORT processArch, machineArch;

        // Use IsWow64Process2() because it doesn't lie on ARM64
        if (IsWow64Process2(GetCurrentProcess(), &processArch, &machineArch)) {
            switch (machineArch) {
            case IMAGE_FILE_MACHINE_I386:
                nativeArch = "i386";
                break;
            case IMAGE_FILE_MACHINE_AMD64:
                nativeArch = "x86_64";
                break;
            case IMAGE_FILE_MACHINE_ARM64:
                nativeArch = "arm64";
                break;
            }
        }

        isWow64 = nativeArch != QSysInfo::buildCpuArchitecture();
    }
#else
    isWow64 = false;
#endif

    if (nativeArch == "i386") {
        friendlyNativeArchName = "x86";
    }
    else if (nativeArch == "x86_64") {
        friendlyNativeArchName = "x64";
    }
    else {
        friendlyNativeArchName = nativeArch.toUpper();
    }

    // Assume we can probably launch a browser if we're in a GUI environment
    hasBrowser = hasDesktopEnvironment;

#ifdef HAVE_DISCORD
    hasDiscordIntegration = true;
#else
    hasDiscordIntegration = false;
#endif

#ifdef HAVE_PHYSICAL_DS5_HAPTICS
    hasPhysicalDualSenseHaptics = true;
#else
    hasPhysicalDualSenseHaptics = false;
#endif

    // These will be queried asynchronously to avoid blocking the UI
    hasHardwareAcceleration = true;
    rendererAlwaysFullScreen = false;
    supportsHdr = true;
    maximumResolution = QSize(0, 0);
}

SystemProperties::~SystemProperties()
{
    if (systemPropertyQueryThread) {
        systemPropertyQueryThread->wait();
    }
    releaseDecoderProbeWindow();
}

void SystemProperties::finishDecoderProbe()
{
    if (!testWindow) {
        return;
    }

    releaseDecoderProbeWindow();
    const auto& probe = *systemPropertyQueryThread;

    if (hasHardwareAcceleration != probe.hasHardwareAcceleration) {
        hasHardwareAcceleration = probe.hasHardwareAcceleration;
        emit hasHardwareAccelerationChanged();
    }

    if (rendererAlwaysFullScreen != probe.rendererAlwaysFullScreen) {
        rendererAlwaysFullScreen = probe.rendererAlwaysFullScreen;
        emit rendererAlwaysFullScreenChanged();
    }

    if (maximumResolution != probe.maximumResolution) {
        maximumResolution = probe.maximumResolution;
        emit maximumResolutionChanged();
    }

    if (supportsHdr != probe.supportsHdr) {
        supportsHdr = probe.supportsHdr;
        emit supportsHdrChanged();
    }
}

void SystemProperties::releaseDecoderProbeWindow()
{
    if (testWindow) {
        SDL_DestroyWindow(testWindow);
        testWindow = nullptr;
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

void SystemProperties::observeDisplayWindow(QWindow* window)
{
    Q_ASSERT(!m_DisplayWindow);
    m_DisplayWindow = window;
    m_DisplayRefreshTimer.setSingleShot(true);
    connect(&m_DisplayRefreshTimer, &QTimer::timeout, this,
            &SystemProperties::refreshCurrentDisplayMode);
    const auto scheduleRefresh = [this]() {
        m_DisplayRefreshTimer.start();
    };
    connect(window, &QWindow::screenChanged, this, scheduleRefresh);
    connect(qGuiApp, &QGuiApplication::screenAdded, this, scheduleRefresh);
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, scheduleRefresh);
    scheduleRefresh();
}

void SystemProperties::refreshCurrentDisplayMode()
{
    // While a stream is active the session thread owns the SDL video
    // subsystem and pumps its events, and the decoder probe thread calls SDL
    // from the worker during startup. Probing displays here would race with
    // either owner, so defer and retry shortly after it finishes instead of
    // leaving a stale cached mode until the next display event.
    const bool sessionActive = Session::get() != nullptr;
    const bool probeRunning =
        systemPropertyQueryThread != nullptr && systemPropertyQueryThread->isRunning();
    if (sessionActive || probeRunning) {
        m_DisplayRefreshTimer.start(1000);
        return;
    }
    QScreen* screen = m_DisplayWindow ? m_DisplayWindow->screen() : nullptr;
    if (screen != m_DisplayScreen) {
        if (m_DisplayScreen) {
            disconnect(m_DisplayScreen.data(), nullptr, this, nullptr);
        }
        m_DisplayScreen = screen;
        if (screen) {
            const auto scheduleRefresh = [this]() {
                m_DisplayRefreshTimer.start();
            };
            connect(screen, &QScreen::geometryChanged, this, scheduleRefresh);
            connect(screen, &QScreen::refreshRateChanged, this, scheduleRefresh);
            connect(screen, &QScreen::physicalDotsPerInchChanged, this, scheduleRefresh);
            connect(screen, &QScreen::logicalDotsPerInchChanged, this, scheduleRefresh);
        }
    }

    const auto mode = StreamUtils::displayModeForScreen(screen);
    if (mode.resolution != m_CurrentScreenResolution || mode.safeArea != m_CurrentScreenSafeArea ||
        mode.fps != m_CurrentScreenFps) {
        m_CurrentScreenResolution = mode.resolution;
        m_CurrentScreenSafeArea = mode.safeArea;
        m_CurrentScreenFps = mode.fps;
        emit currentDisplayModeChanged();
    }
}

QString SystemProperties::streamingShortcutText(Qt::Key key) const
{
    return ShortcutBindings::streamText(key);
}

QString SystemProperties::sunshineCursorShortcutText() const
{
    return ShortcutText::streamingForwarded(Qt::Key_N);
}

QString SystemProperties::sunshineDisplayShortcutText() const
{
    return ShortcutText::streamingForwarded(Qt::Key_F1) + QStringLiteral("–F13");
}

QString SystemProperties::sunshineVddShortcutText() const
{
    return ShortcutText::streamingForwarded(Qt::Key_V);
}

QVariantList SystemProperties::streamingKeyboardShortcuts() const
{
    return SdlInputHandler::streamingKeyboardShortcuts(hasDesktopEnvironment);
}

QString SystemProperties::appSwitchShortcutText() const
{
    return ShortcutText::switchApplications();
}

bool SystemProperties::isApplicationQuitRequested() const
{
    return QuitAwareApplication::isQuitRequested();
}

QString SystemProperties::systemTrayBackend() const
{
#if !defined(EMBEDDED_BUILD) && !defined(QT_NO_SYSTEMTRAYICON)
    if (!hasDesktopEnvironment) {
        return QString();
    }
#ifdef Q_OS_LINUX
    if (QGuiApplication::platformName() == QStringLiteral("xcb")) {
        // Qt selects a platform tray (normally StatusNotifier) at icon
        // construction time. Otherwise its widget fallback uses XEmbed.
        // Do not conflate these with QSystemTrayIcon's union availability.
        QScopedPointer<QPlatformSystemTrayIcon> backend(
            QGuiApplicationPrivate::platformTheme()->createPlatformSystemTrayIcon());
        if (backend) {
            return backend->isSystemTrayAvailable() && isStatusNotifierHostRegistered()
                       ? QStringLiteral("platform")
                       : QString();
        }

        auto* nativeInterface = QGuiApplication::platformNativeInterface();
        if (nativeInterface &&
            nativeInterface->nativeResourceForScreen(QByteArrayLiteral("traywindow"),
                                                     QGuiApplication::primaryScreen())) {
            return QStringLiteral("xembed");
        }
        return QString();
    }
#endif
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        return QString();
    }
#ifdef Q_OS_LINUX
    if (!isStatusNotifierHostRegistered()) {
        return QString();
    }
#endif
    return QStringLiteral("native");
#else
    return QString();
#endif
}

void SystemProperties::startAsyncLoad()
{
    // This isn't actually asynchronous (due to the need to synchronize with
    // SdlGamepadKeyNavigation), but we don't query it in the constructor
    // because it's expensive.
    unmappedGamepads = SdlInputHandler::getUnmappedGamepads();
    if (!unmappedGamepads.isEmpty()) {
        emit unmappedGamepadsChanged();
    }

    startDecoderProbe();
}

void SystemProperties::startDecoderProbe()
{
    if (systemPropertyQueryThread) {
        return;
    }

    // We initialize the video subsystem and test window on the main thread
    // because some platforms (macOS) do not support window creation on
    // non-main threads.
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return;
    }

    testWindow = StreamUtils::createTestWindow();
    if (!testWindow) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to create window for hardware decode test: %s",
                     SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return;
    }

    systemPropertyQueryThread = new SystemPropertyQueryThread(testWindow, this);
    connect(systemPropertyQueryThread, &QThread::finished, this,
            &SystemProperties::finishDecoderProbe, Qt::QueuedConnection);
    systemPropertyQueryThread->start();
}

void SystemProperties::prepareDecoderForStream(bool followScreenResolution)
{
    if (followScreenResolution) {
        startDecoderProbe();
    }
    if (systemPropertyQueryThread) {
        systemPropertyQueryThread->wait();
        // The queued finished signal may still be pending when the stream starts.
        finishDecoderProbe();
    }
}

/**
 * \brief Inform if the GPU is capable of Video enhancement
 *
 * Check if either Video Super-Resolution or SDR-to-HDR features can be used by the GPU.
 *
 * \return bool Returns true if the GPU is capable
 */
bool SystemProperties::isVideoEnhancementCapable()
{
    VideoEnhancement* videoEnhancement = &VideoEnhancement::getInstance();
    return videoEnhancement->isUIvisible() && (videoEnhancement->isVSRcapable() || videoEnhancement->isHDRcapable());
}

/**
 * \brief Inform if the GPU's driver is at an experiemental state of Video enhancement implementation
 *
 * \return bool Returns true if it is experimental yet
 */
bool SystemProperties::isVideoEnhancementExperimental()
{
    VideoEnhancement* videoEnhancement = &VideoEnhancement::getInstance();
    return videoEnhancement->isExperimental();
}
