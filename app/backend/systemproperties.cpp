#include "systemproperties.h"
#include "buildversion.h"
#include "utils.h"

#include <QGuiApplication>
#include <QLibraryInfo>
#include <QScreen>
#include <QSystemTrayIcon>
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
    SystemPropertyQueryThread(SystemProperties* properties)
        : QThread(properties), m_Properties(properties)
    {
        setObjectName("System Properties Async Query Thread");
    }

private:
    void run() override
    {
        bool hasHardwareAcceleration;
        bool rendererAlwaysFullScreen;
        bool supportsHdr;
        QSize maximumResolution;

        Session::getDecoderInfo(m_Properties->testWindow, hasHardwareAcceleration, rendererAlwaysFullScreen, supportsHdr, maximumResolution);

        // Propagate the decoder properties to the SystemProperties singleton and emit any change signals on the main thread
        QMetaObject::invokeMethod(m_Properties, "updateDecoderProperties",
                                  Qt::QueuedConnection,
                                  Q_ARG(bool, hasHardwareAcceleration),
                                  Q_ARG(bool, rendererAlwaysFullScreen),
                                  Q_ARG(QSize, maximumResolution),
                                  Q_ARG(bool, supportsHdr));
    }

private:
    SystemProperties* m_Properties;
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
    waitForAsyncLoad();
}

void SystemProperties::updateDecoderProperties(bool hasHardwareAcceleration, bool rendererAlwaysFullScreen, QSize maximumResolution, bool supportsHdr)
{
    SDL_assert(testWindow);

    if (hasHardwareAcceleration != this->hasHardwareAcceleration) {
        this->hasHardwareAcceleration = hasHardwareAcceleration;
        emit hasHardwareAccelerationChanged();
    }

    if (rendererAlwaysFullScreen != this->rendererAlwaysFullScreen) {
        this->rendererAlwaysFullScreen = rendererAlwaysFullScreen;
        emit rendererAlwaysFullScreenChanged();
    }

    if (maximumResolution != this->maximumResolution) {
        this->maximumResolution = maximumResolution;
        emit maximumResolutionChanged();
    }

    if (supportsHdr != this->supportsHdr) {
        this->supportsHdr = supportsHdr;
        emit supportsHdrChanged();
    }

    SDL_DestroyWindow(testWindow);
    testWindow = nullptr;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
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
    if (systemPropertyQueryThread) {
        // Already started/completed
        return;
    }

    // This isn't actually asynchronous (due to the need to synchronize with
    // SdlGamepadKeyNavigation), but we don't query it in the constructor
    // because it's expensive.
    unmappedGamepads = SdlInputHandler::getUnmappedGamepads();
    if (!unmappedGamepads.isEmpty()) {
        emit unmappedGamepadsChanged();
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

    systemPropertyQueryThread = new SystemPropertyQueryThread(this);
    systemPropertyQueryThread->start();
}

void SystemProperties::waitForAsyncLoad()
{
    if (systemPropertyQueryThread) {
        systemPropertyQueryThread->wait();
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
