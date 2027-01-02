#include "audio/systemvolume.h"
#include "session.h"
#include "backend/streamlock.h"
#include "videocallbacks.h"
#include "video/perfstatscatalog.h"
#include "video/overlaystatsbar.h"
#include "clipboardhelperclient.h"
#ifdef Q_OS_WIN
#include "filetransfer/streamfiledrop.h"
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#endif
#include "filemappingclient.h"
#include "filemappingux.h"
#include "settings/streamingpreferences.h"
#include "streaming/streamutils.h"
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
#include "streaming/waylandqtsdlbridge.h"
#include "streaming/waylandwindowmetrics.h"
#endif
#include "streaming/audio/dualsensehaptics.h"
#include "streaming/audio/dualsensehapticscalibration.h"
#include "streaming/input/mousemodestatus.h"
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
#include "streaming/input/stylusreplaytest.h"
#include "streaming/input/gamepadglyphs.h"
#endif
#include "backend/richpresencemanager.h"
#include "backend/nvhttp.h"
#include "backend/reconnectbudget.h"
#include "backend/identitymanager.h"
#include "backend/usbforwardingbackend.h"
#include "backend/usbforwardingenvironment.h"
#include "backend/usbforwardinglocalserver.h"
#include "gui/windowsdisplaygeometry.h"
#include "gui/shortcuttext.h"

#include <Limelight.h>
#include <DynamicHdr.h>
#include "SDL_compat.h"
#include "utils.h"
#include <QCoreApplication>
#include <QHostInfo>
#include <QThread>

#ifdef HAVE_FFMPEG
#include "video/ffmpeg.h"
#endif
#ifdef HAVE_PYROWAVE
#include "video/pyrowave.h"
#endif

#ifdef Q_OS_DARWIN
#include "streaming/macnotchspace.h"
#include "streaming/video/macqteventpumpinputguard.h"
#endif

#ifdef HAVE_SLVIDEO
#include "video/slvid.h"
#endif

#ifdef Q_OS_WIN32
// Scaling the icon down on Win32 looks dreadful, so render at lower res
#define ICON_SIZE 32
#include <windows.h>
#include <SDL_syswm.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#else
#define ICON_SIZE 64
#endif

#define SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER 100
#define SDL_CODE_GAMECONTROLLER_RUMBLE 101
#define SDL_CODE_GAMECONTROLLER_RUMBLE_TRIGGERS 102
#define SDL_CODE_GAMECONTROLLER_SET_MOTION_EVENT_STATE 103
#define SDL_CODE_GAMECONTROLLER_SET_CONTROLLER_LED 104
#define SDL_CODE_GAMECONTROLLER_SET_ADAPTIVE_TRIGGERS 105
#define SDL_CODE_FLUSH_TOUCHPAD_FRAME 106
#define SDL_CODE_CURSOR_UPDATE 107
#define SDL_CODE_FLUSH_CURSOR_VISIBILITY 108
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
#define SDL_CODE_PROCESS_QT_OVERLAY_EVENTS 109
#endif

#include <openssl/rand.h>

#include <QtEndian>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QThreadPool>
#include <QSet>
#include <QRunnable>
#include <QReadLocker>
#include <QSvgRenderer>
#include <QPainter>
#include <QImage>
#include <QGuiApplication>
#include <QCursor>
#include <QProcess>
#include <QScreen>
#include <QtGlobal>
#include <QMutexLocker>
#include <QUuid>
#include <QElapsedTimer>
#include <QUrl>

#include <utility>
#include <vector>

namespace {

int SDLCALL keepNonRumbleEvent(void*, SDL_Event* event)
{
    return event->type != SDL_USEREVENT ||
           (event->user.code != SDL_CODE_GAMECONTROLLER_RUMBLE &&
            event->user.code != SDL_CODE_GAMECONTROLLER_RUMBLE_TRIGGERS);
}

void stopControllerRumbleAtConnectionBoundary(SdlInputHandler* inputHandler)
{
    SDL_FilterEvents(keepNonRumbleEvent, nullptr);
    if (inputHandler != nullptr) {
        inputHandler->stopAllRumble();
    }
}

QRect qtWindowCreationGeometryForSdl(QWindow* window)
{
    if (!window) {
        return {};
    }

#ifdef Q_OS_WIN32
    const QRect nativeFrame = WindowsDisplayGeometry::windowRect(window);
    QRect nativeClient;
    if (WindowsDisplayGeometry::clientRectForOverlappedWindow(
                window, nativeFrame, nativeClient)) {
        return nativeClient;
    }
#endif

    const QRect client = window->geometry();
#ifdef Q_OS_DARWIN
    return client;
#else
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
    if (WaylandQtSdlBridge::isNativeWayland()) {
        return client;
    }
#endif
    const qreal scale = window->devicePixelRatio();
    return QRect(qRound(client.x() * scale),
                 qRound(client.y() * scale),
                 qMax(1, qRound(client.width() * scale)),
                 qMax(1, qRound(client.height() * scale)));
#endif
}

enum class SdlDisplayMatchPolicy
{
    AllowFallback,
    ExactOnly,
};

QScreen* qtScreenForSdlDisplay(int displayIndex,
                               SdlDisplayMatchPolicy matchPolicy = SdlDisplayMatchPolicy::AllowFallback)
{
    if (displayIndex < 0) {
        return nullptr;
    }

    const char* displayName = SDL_GetDisplayName(displayIndex);
    const QString name = displayName ? QString::fromUtf8(displayName) : QString();

#ifdef Q_OS_WIN32
    WindowsDisplayGeometry::Monitor monitor;
    if (WindowsDisplayGeometry::monitorForName(name, monitor)) {
        if (QScreen* screen = WindowsDisplayGeometry::screenForMonitor(monitor)) {
            return screen;
        }
    }
#endif

    const auto screens = QGuiApplication::screens();
    for (QScreen* screen : screens) {
        if (screen && screen->name().compare(name, Qt::CaseInsensitive) == 0) {
            return screen;
        }
    }

    SDL_Rect displayBounds;
    if (SDL_GetDisplayBounds(displayIndex, &displayBounds) == 0) {
        const QRect sdlBounds(displayBounds.x, displayBounds.y,
                              displayBounds.w, displayBounds.h);
        QList<QScreen*> sizeMatches;
        for (QScreen* screen : screens) {
            if (!screen) {
                continue;
            }
            if (screen->geometry() == sdlBounds) {
                return screen;
            }

            const qreal scale = screen->devicePixelRatio();
            const QSize nativeSize(qRound(screen->geometry().width() * scale),
                                   qRound(screen->geometry().height() * scale));
            if (nativeSize == sdlBounds.size()) {
                sizeMatches.append(screen);
            }
        }

        if (sizeMatches.size() == 1) {
            return sizeMatches.first();
        }
        if (matchPolicy == SdlDisplayMatchPolicy::AllowFallback) {
            if (QScreen* cursorScreen = QGuiApplication::screenAt(QCursor::pos())) {
                if (sizeMatches.contains(cursorScreen)) {
                    return cursorScreen;
                }
            }
        }
    }

    if (matchPolicy == SdlDisplayMatchPolicy::ExactOnly) {
        return nullptr;
    }

    if (QScreen* cursorScreen = QGuiApplication::screenAt(QCursor::pos())) {
        return cursorScreen;
    }
    return QGuiApplication::primaryScreen();
}

QRect qtOverlayGeometryForSdlWindow(SDL_Window* window)
{
    if (!window) {
        return {};
    }

    int x, y, width, height;
    SDL_GetWindowPosition(window, &x, &y);
    SDL_GetWindowSize(window, &width, &height);
    if (width <= 0 || height <= 0) {
        return {};
    }

    const int displayIndex = SDL_GetWindowDisplayIndex(window);

#ifdef Q_OS_DARWIN
    return QRect(x, y, width, height);
#else
#ifdef Q_OS_WIN32
    WindowsDisplayGeometry::Monitor monitor;
    if (WindowsDisplayGeometry::monitorForRect(
                QRect(x, y, width, height), monitor)) {
        QScreen* screen = WindowsDisplayGeometry::screenForMonitor(monitor);
        if (screen) {
            const qreal scale = WindowsDisplayGeometry::scaleFactor(monitor, screen);
            const QPoint logicalOrigin = screen->geometry().topLeft();
            return QRect(logicalOrigin.x() + qRound((x - monitor.bounds.left()) / scale),
                         logicalOrigin.y() + qRound((y - monitor.bounds.top()) / scale),
                         qMax(1, qRound(width / scale)),
                         qMax(1, qRound(height / scale)));
        }
    }
#endif

    QScreen* screen = qtScreenForSdlDisplay(displayIndex);
    SDL_Rect displayBounds;
    if (screen && displayIndex >= 0 &&
            SDL_GetDisplayBounds(displayIndex, &displayBounds) == 0) {
        const qreal scale = screen->devicePixelRatio();
        const QPoint logicalOrigin = screen->geometry().topLeft();
        return QRect(logicalOrigin.x() + qRound((x - displayBounds.x) / scale),
                     logicalOrigin.y() + qRound((y - displayBounds.y) / scale),
                     qMax(1, qRound(width / scale)),
                     qMax(1, qRound(height / scale)));
    }

    // Keep the overlay available if platform display metadata is incomplete.
    // At this point screen is the cursor screen or the primary screen.
    if (screen) {
        const qreal scale = screen->devicePixelRatio();
        const QSize logicalSize(qMax(1, qRound(width / scale)),
                                qMax(1, qRound(height / scale)));
        return QRect(screen->geometry().topLeft(), logicalSize);
    }

    return QRect(x, y, width, height);
#endif
}

// SDL 事件队列默认容量不小,但满的时候 SDL_PushEvent 会静默失败。这里排队
// 的事件丢了症状都很隐蔽(震动失灵、传感器停发、重连后画面不恢复等),
// 所以至少把失败写进日志。
static void pushEventOrWarn(SDL_Event& event)
{
    if (SDL_PushEvent(&event) < 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Failed to queue SDL event (type=0x%x): %s",
                    event.type, SDL_GetError());
    }
}

OverlayMenuPanel::MenuAction menuPlacementActionForPreference(
        StreamingPreferences::OverlayMenuPosition position)
{
    switch (position) {
    case StreamingPreferences::OMP_TOP_EDGE:
        return OverlayMenuPanel::MenuAction::SetMenuPlacementTop;
    case StreamingPreferences::OMP_RIGHT_EDGE:
        return OverlayMenuPanel::MenuAction::SetMenuPlacementRight;
    case StreamingPreferences::OMP_LEFT_EDGE:
        return OverlayMenuPanel::MenuAction::SetMenuPlacementLeft;
    case StreamingPreferences::OMP_BUTTON:
        return OverlayMenuPanel::MenuAction::SetMenuPlacementButton;
    case StreamingPreferences::OMP_DISABLED:
    default:
        return OverlayMenuPanel::MenuAction::SetMenuPlacementDisabled;
    }
}

std::optional<StreamingPreferences::OverlayMenuPosition> menuPlacementForAction(
        OverlayMenuPanel::MenuAction action)
{
    switch (action) {
    case OverlayMenuPanel::MenuAction::SetMenuPlacementTop:
        return StreamingPreferences::OMP_TOP_EDGE;
    case OverlayMenuPanel::MenuAction::SetMenuPlacementRight:
        return StreamingPreferences::OMP_RIGHT_EDGE;
    case OverlayMenuPanel::MenuAction::SetMenuPlacementLeft:
        return StreamingPreferences::OMP_LEFT_EDGE;
    case OverlayMenuPanel::MenuAction::SetMenuPlacementButton:
        return StreamingPreferences::OMP_BUTTON;
    case OverlayMenuPanel::MenuAction::SetMenuPlacementDisabled:
        return StreamingPreferences::OMP_DISABLED;
    default:
        return std::nullopt;
    }
}

#ifdef Q_OS_WIN32
bool qtWindowNativeMonitorBounds(QWindow* window, QRect& bounds)
{
    WindowsDisplayGeometry::Monitor monitor;
    if (!WindowsDisplayGeometry::monitorForWindow(window, monitor)) {
        return false;
    }

    bounds = monitor.bounds;
    return bounds.isValid();
}
#endif
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QQuickOpenGLUtils>
#endif

#define CONN_TEST_SERVER "qt.conntest.moonlight-stream.org"

CONNECTION_LISTENER_CALLBACKS Session::k_ConnCallbacks = {
    Session::clStageStarting,
    nullptr,
    Session::clStageFailed,
    nullptr,
    Session::clConnectionTerminated,
    Session::clLogMessage,
    Session::clRumble,
    Session::clConnectionStatusUpdate,
    Session::clSetHdrMode,
    Session::clRumbleTriggers,
    Session::clSetMotionEventState,
    Session::clSetControllerLED,
    Session::clSetAdaptiveTriggers,
    nullptr, // resolutionChanged (unused on Qt client)
    Session::clClipboardData,
    Session::clCursorUpdate,
    nullptr,
    nullptr,
    nullptr // ds5HapticsIrExtended (Qt uses the existing IR v2 renderer)
};

Session* Session::s_ActiveSession;
QSemaphore Session::s_ActiveSessionSemaphore(1);

class AbrFeedbackTask : public QRunnable
{
public:
    AbrFeedbackTask(NvAddress address,
                    uint16_t httpsPort,
                    QSslCertificate serverCert,
                    QString uuid,
                    double packetLoss,
                    double rttMs,
                    double decodeFps,
                    int droppedFrames,
                    std::shared_ptr<std::atomic_bool> inFlight,
                    std::shared_ptr<std::atomic_int> currentBitrateKbps)
        : m_Address(address),
          m_HttpsPort(httpsPort),
          m_ServerCert(serverCert),
          m_Uuid(uuid),
          m_PacketLoss(packetLoss),
          m_RttMs(rttMs),
          m_DecodeFps(decodeFps),
          m_DroppedFrames(droppedFrames),
          m_InFlight(inFlight),
          m_CurrentBitrateKbps(currentBitrateKbps)
    {
    }

    virtual void run() override
    {
        try {
            NvHTTP http(m_Address, m_HttpsPort, m_ServerCert, true, nullptr, m_Uuid);
            QJsonObject response = http.sendAbrFeedback(m_PacketLoss,
                                                        m_RttMs,
                                                        m_DecodeFps,
                                                        m_DroppedFrames,
                                                        m_CurrentBitrateKbps->load(),
                                                        2000);

            int newBitrate = response.value("newBitrate").toInt(0);
            if (newBitrate > 0) {
                m_CurrentBitrateKbps->store(newBitrate);
                qInfo() << "Sunshine ABR adjusted bitrate to" << newBitrate << "Kbps:" << response.value("reason").toString();
            }
        }
        catch (const std::exception& e) {
            qWarning() << "Sunshine ABR feedback failed:" << e.what();
        }

        m_InFlight->store(false);
    }

private:
    NvAddress m_Address;
    uint16_t m_HttpsPort;
    QSslCertificate m_ServerCert;
    QString m_Uuid;
    double m_PacketLoss;
    double m_RttMs;
    double m_DecodeFps;
    int m_DroppedFrames;
    std::shared_ptr<std::atomic_bool> m_InFlight;
    std::shared_ptr<std::atomic_int> m_CurrentBitrateKbps;
};

QString fileMappingStateName(OverlayMenuPanel::FileMappingState state)
{
    return FileMappingUx::stateName(state);
}

QString appendFileMappingDiagnostic(const QString& event,
                                    const QString& detail = QString(),
                                    const QString& hostUuid = QString(),
                                    const QString& sessionId = QString())
{
    return FileMappingUx::appendDiagnostic(event, detail, hostUuid, sessionId);
}

bool isFileMappingPathInsideDirectory(const QString& path, const QString& directory)
{
    const QString target = QDir::cleanPath(QFileInfo(path).canonicalFilePath());
    const QString base = QDir::cleanPath(QFileInfo(directory).canonicalFilePath());
    if (target.isEmpty() || base.isEmpty()) {
        return false;
    }

#if defined(Q_OS_WIN)
    return target.compare(base, Qt::CaseInsensitive) == 0 ||
           target.startsWith(base + QLatin1Char('/'), Qt::CaseInsensitive);
#else
    return target == base || target.startsWith(base + QLatin1Char('/'));
#endif
}

bool isMoonlightGeneratedFileMappingMirrorPath(const QString& path)
{
    if (path.isEmpty() || QFileInfo(path).fileName() == QStringLiteral("Latest")) {
        return false;
    }
    return isFileMappingPathInsideDirectory(path, FileMappingUx::diagnosticsDirectory());
}

class FileMappingSmokeTask : public QRunnable
{
public:
    FileMappingSmokeTask(NvComputer computer,
                         QString mappingId,
                         QString path,
                         quint64 offset,
                         quint32 length,
                         int timeoutMs)
        : m_Computer(std::move(computer)),
          m_MappingId(std::move(mappingId)),
          m_Path(std::move(path)),
          m_Offset(offset),
          m_Length(length),
          m_TimeoutMs(timeoutMs)
    {
    }

    virtual void run() override
    {
        FileMappingClient client(&m_Computer);
        FileMappingClient::SmokeResult result = client.smokeRead(m_MappingId,
                                                                 m_Path,
                                                                 m_Offset,
                                                                 m_Length,
                                                                 m_TimeoutMs);
        if (!result.ok) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "File mapping smoke failed: mapping=%s path=%s error=%s",
                        m_MappingId.toUtf8().constData(),
                        m_Path.toUtf8().constData(),
                        result.error.toUtf8().constData());
            return;
        }

        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "File mapping smoke passed: mapping=%s path=%s",
                    m_MappingId.toUtf8().constData(),
                    m_Path.toUtf8().constData());
    }

private:
    NvComputer m_Computer;
    QString m_MappingId;
    QString m_Path;
    quint64 m_Offset;
    quint32 m_Length;
    int m_TimeoutMs;
};

int readBoundedEnvInt(const char* name, int fallback, int minimum, int maximum)
{
    bool ok = false;
    int value = qEnvironmentVariableIntValue(name, &ok);
    if (!ok) {
        return fallback;
    }
    return qBound(minimum, value, maximum);
}

void Session::clStageStarting(int stage)
{
    // We know this is called on the same thread as LiStartConnection()
    // which happens to be the main thread, so it's cool to interact
    // with the GUI in these callbacks.
    emit s_ActiveSession->stageStarting(QString::fromLocal8Bit(LiGetStageName(stage)));
}

void Session::clStageFailed(int stage, int errorCode)
{
    if (s_ActiveSession->isReconnecting()) {
        return;
    }
    // Perform the port test now, while we're on the async connection thread and not blocking the UI.
    unsigned int portFlags = LiGetPortFlagsFromStage(stage);
    s_ActiveSession->m_PortTestResults = LiTestClientConnectivity(CONN_TEST_SERVER, 443, portFlags);

    char failingPorts[128];
    LiStringifyPortFlags(portFlags, ", ", failingPorts, sizeof(failingPorts));

    emit s_ActiveSession->stageFailed(QString::fromLocal8Bit(LiGetStageName(stage)), errorCode, QString(failingPorts));
}

void Session::clConnectionTerminated(int errorCode)
{
    auto expected = ReconnectState::Attempt;
    if (s_ActiveSession->m_ReconnectState.compare_exchange_strong(expected,
                                                                  ReconnectState::Terminated) ||
        expected == ReconnectState::Terminated) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Reconnect attempt terminated: %d", errorCode);
        return;
    }

    // Decide whether this looks like a transient network interruption that we
    // should try to silently reconnect from, rather than tearing down the
    // session and dropping the user back to the app grid.
    bool recoverable;
    switch (errorCode) {
    case ML_ERROR_GRACEFUL_TERMINATION:
    case ML_ERROR_PROTECTED_CONTENT:
    case ML_ERROR_FRAME_CONVERSION:
        // Graceful quit or host-side fatal errors: don't try to reconnect.
        recoverable = false;
        break;
    default:
        // NO_VIDEO_TRAFFIC / NO_VIDEO_FRAME / UNEXPECTED_EARLY_TERMINATION and
        // unknown codes are treated as recoverable network problems.
        recoverable = true;
        break;
    }

    // Only attempt reconnect if video actually started and the user didn't request
    // to quit. A window alone is not enough here: startup failures can create the
    // SDL window, then terminate before the first frame and otherwise loop forever
    // behind a black screen.
    if (recoverable &&
        s_ActiveSession->m_HasReceivedVideo &&
        !s_ActiveSession->m_ShouldExit &&
        !s_ActiveSession->m_ConnectionInterrupted) {

        s_ActiveSession->m_LastTerminationErrorCode = errorCode;
        s_ActiveSession->m_ConnectionInterrupted = true;

        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Connection interrupted (error %d); attempting to reconnect",
                    errorCode);

        // Wake the main loop so it can begin the reconnect flow
        SDL_Event event;
        event.type = SDL_QUIT;
        event.quit.timestamp = SDL_GetTicks();
        pushEventOrWarn(event);
        return;
    }

    // Display the termination dialog if this was not intended
    unsigned int portFlags = LiGetPortFlagsFromTerminationErrorCode(errorCode);
    s_ActiveSession->m_PortTestResults = LiTestClientConnectivity(CONN_TEST_SERVER, 443, portFlags);
    s_ActiveSession->displayTerminationError(errorCode);

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Connection terminated: %d",
                 errorCode);

    // Push a quit event to the main loop
    SDL_Event event;
    event.type = SDL_QUIT;
    event.quit.timestamp = SDL_GetTicks();
    pushEventOrWarn(event);
}

void Session::displayTerminationError(int errorCode)
{
    unsigned int portFlags = LiGetPortFlagsFromTerminationErrorCode(errorCode);

    switch (errorCode) {
    case ML_ERROR_GRACEFUL_TERMINATION:
        break;

    case ML_ERROR_NO_VIDEO_TRAFFIC:
        m_UnexpectedTermination = true;

        {
            char ports[128];
            SDL_assert(portFlags != 0);
            LiStringifyPortFlags(portFlags, ", ", ports, sizeof(ports));
            emit displayLaunchError(tr("No video received from host.") + "\n\n"+
                                    tr("Check your firewall and port forwarding rules for port(s): %1").arg(ports));
        }
        break;

    case ML_ERROR_NO_VIDEO_FRAME:
        m_UnexpectedTermination = true;
        emit displayLaunchError(tr("Your network connection isn't performing well. Reduce your video bitrate setting or try a faster connection."));
        break;

    case ML_ERROR_PROTECTED_CONTENT:
    case ML_ERROR_UNEXPECTED_EARLY_TERMINATION:
        m_UnexpectedTermination = true;
        emit displayLaunchError(tr("Something went wrong on your host PC when starting the stream.") + "\n\n" +
                                tr("Make sure you don't have any DRM-protected content open on your host PC. You can also try restarting your host PC."));
        break;

    case ML_ERROR_FRAME_CONVERSION:
        m_UnexpectedTermination = true;
        emit displayLaunchError(tr("The host PC reported a fatal video encoding error.") + "\n\n" +
                                tr("Try disabling HDR mode, changing the streaming resolution, or changing your host PC's display resolution."));
        break;

    default:
        m_UnexpectedTermination = true;

        // We'll assume large errors are hex values
        bool hexError = qAbs(errorCode) > 1000;
        emit displayLaunchError(tr("Connection terminated") + "\n\n" +
                                tr("Error code: %1").arg(errorCode, hexError ? 8 : 0, hexError ? 16 : 10, QChar('0')));
        break;
    }
}


void Session::clLogMessage(const char* format, ...)
{
    va_list ap;

    va_start(ap, format);
    SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION,
                    SDL_LOG_PRIORITY_INFO,
                    format,
                    ap);
    va_end(ap);
}

bool Session::queueTouchpadFrameFlush()
{
    // Push an event onto the main loop so touchpad contacts already queued by
    // SDL can be collected into a single frame before they are sent.
    SDL_Event flushEvent = {};
    flushEvent.type = SDL_USEREVENT;
    flushEvent.user.code = SDL_CODE_FLUSH_TOUCHPAD_FRAME;
    return SDL_PushEvent(&flushEvent) > 0;
}

bool Session::queueCursorVisibilityFlush()
{
    // Called from SDL's timer thread. Cursor APIs must run on the main thread on
    // macOS, so bounce back through the event loop.
    SDL_Event flushEvent = {};
    flushEvent.type = SDL_USEREVENT;
    flushEvent.user.code = SDL_CODE_FLUSH_CURSOR_VISIBILITY;
    return SDL_PushEvent(&flushEvent) > 0;
}

void Session::clRumble(unsigned short controllerNumber, unsigned short lowFreqMotor, unsigned short highFreqMotor)
{
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event rumbleEvent = {};
    rumbleEvent.type = SDL_USEREVENT;
    rumbleEvent.user.code = SDL_CODE_GAMECONTROLLER_RUMBLE;
    rumbleEvent.user.data1 = (void*)(uintptr_t)controllerNumber;
    rumbleEvent.user.data2 = (void*)(uintptr_t)((lowFreqMotor << 16) | highFreqMotor);
    pushEventOrWarn(rumbleEvent);
}

void Session::clConnectionStatusUpdate(int connectionStatus)
{
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Connection status update: %d",
                connectionStatus);

    if (!s_ActiveSession->m_Preferences->connectionWarnings) {
        return;
    }

    if (s_ActiveSession->m_MouseEmulationRefCount > 0) {
        // Don't display the overlay if mouse emulation is already using it
        return;
    }

    switch (connectionStatus)
    {
    case CONN_STATUS_POOR:
        s_ActiveSession->m_OverlayManager.updateOverlayText(Overlay::OverlayStatusUpdate,
                                                            s_ActiveSession->m_StreamConfig.bitrate > 5000 ?
                                                                "Slow connection to PC\nReduce your bitrate" : "Poor connection to PC");
        s_ActiveSession->m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, true);
        break;
    case CONN_STATUS_OKAY:
        s_ActiveSession->m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, false);
        break;
    }
}

void Session::clSetHdrMode(bool enabled, void* hdrMetadata)
{
    // Renderers retrieve this same snapshot through LiGetHdrMetadata(). Keep
    // accepting the callback argument so our listener ABI matches common-c.
    Q_UNUSED(hdrMetadata);

    // If we're in the process of recreating our decoder when we get
    // this callback, we'll drop it. The main thread will make the
    // callback when it finishes creating the new decoder.
    if (SDL_TryLockMutex(s_ActiveSession->m_DecoderLock) == 0) {
        IVideoDecoder* decoder = s_ActiveSession->m_VideoDecoder;
        if (decoder != nullptr) {
            decoder->setHdrMode(enabled);
        }
        SDL_UnlockMutex(s_ActiveSession->m_DecoderLock);
    }
}

void Session::clClipboardData(const char* data, int length)
{
    Session* session = s_ActiveSession;
    if (session == nullptr) {
        return;
    }

    std::lock_guard<std::mutex> lock(session->m_ClipboardHelperMutex);
    if (session->m_ClipboardHelper == nullptr) {
        return;
    }

    // Queues internally; safe to call from the recv thread.
    session->m_ClipboardHelper->handleIncomingFrame(data, length);
}

void Session::stopClipboardHelper()
{
    ClipboardHelperClient* helper;
    {
        // Detach only after any in-flight receive callback has returned.
        // Do not hold the lock while waiting for the helper process to exit.
        std::lock_guard<std::mutex> lock(m_ClipboardHelperMutex);
        helper = m_ClipboardHelper;
        m_ClipboardHelper = nullptr;
    }
    delete helper;
}

void Session::clCursorUpdate(const LI_CURSOR_UPDATE* update)
{
    Session* session = s_ActiveSession;
    if (session == nullptr || update == nullptr) {
        return;
    }

    auto pending = std::make_shared<RemoteCursorUpdate>();
    pending->hasShape = (update->flags & LI_CURSOR_UPDATE_FLAG_SHAPE) != 0;
    pending->visible = (update->flags & LI_CURSOR_UPDATE_FLAG_VISIBLE) != 0;
    pending->shapeId = update->shapeId;
    pending->width = update->width;
    pending->height = update->height;
    pending->hotspotX = update->hotspotX;
    pending->hotspotY = update->hotspotY;
    if (pending->hasShape && update->pixels != nullptr && update->pixelDataLength != 0) {
        pending->bgra = QByteArray(
            reinterpret_cast<const char*>(update->pixels),
            static_cast<int>(update->pixelDataLength));
    }

    bool queueCursorEvent = false;
    {
        std::lock_guard<std::mutex> lock(session->m_CursorUpdateMutex);
        if (session->m_PendingCursorUpdate != nullptr) {
            session->m_PendingCursorUpdate->coalesce(*pending);
        } else {
            session->m_PendingCursorUpdate = pending;
        }
        if (!session->m_CursorUpdateEventQueued) {
            session->m_CursorUpdateEventQueued = true;
            queueCursorEvent = true;
        }
    }

    if (!queueCursorEvent) {
        return;
    }

    SDL_Event cursorEvent = {};
    cursorEvent.type = SDL_USEREVENT;
    cursorEvent.user.code = SDL_CODE_CURSOR_UPDATE;
    if (SDL_PushEvent(&cursorEvent) <= 0) {
        std::lock_guard<std::mutex> lock(session->m_CursorUpdateMutex);
        // Keep the latest mailbox value. A subsequent callback will enqueue
        // another wakeup after observing the cleared flag.
        session->m_CursorUpdateEventQueued = false;
    }
}

void Session::clDs5HapticsPcm(const LI_DS5_HAPTICS_PCM_FRAME* frame)
{
    Session* session = s_ActiveSession;
    if (session != nullptr && session->m_DualSenseHapticsRenderer != nullptr && frame != nullptr) {
        // submit() copies into a bounded queue before this receive callback returns.
        session->m_DualSenseHapticsRenderer->submit(*frame);
    }
}

void Session::clDs5HapticsState(std::uint16_t controllerNumber, const std::uint8_t* state)
{
    Session* session = s_ActiveSession;
    if (session != nullptr && session->m_DualSenseHapticsRenderer != nullptr) {
        // Accept on the same receive path as PCM. Device writes belong to the renderer worker.
        session->m_DualSenseHapticsRenderer->updateControl(controllerNumber, state);
    }
}

void Session::clDs5OutputExtension(const LI_DS5_OUTPUT_EXTENSION* output)
{
    Session* session = s_ActiveSession;
    if (session != nullptr && session->m_DualSenseHapticsRenderer != nullptr && output != nullptr) {
        session->m_DualSenseHapticsRenderer->updateOutput(*output);
    }
}

void Session::clDs5HapticsIrV2(const LI_DS5_HAPTICS_IR_FRAME_V2* frame)
{
    if (frame == nullptr) {
        return;
    }

    Session* session = s_ActiveSession;
    bool startedNative = false;
    if (session != nullptr && session->m_DualSenseHapticsRenderer != nullptr &&
        session->m_DualSenseHapticsRenderer->submit(*frame, startedNative)) {
        if (startedNative) {
            clRumble(frame->controllerNumber, 0, 0);
        }
        return;
    }

    // IR lanes preserve authored left/right intent, while SDL exposes the
    // common low/high-frequency motor model. Fold both lanes into spectral
    // energy here; device-specific renderers can replace this calibration.
    const auto output = dualsense_haptics::renderIrV2(*frame);
    clRumble(frame->controllerNumber, output.lowFrequency, output.highFrequency);
}

void Session::clRumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger)
{
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event rumbleEvent = {};
    rumbleEvent.type = SDL_USEREVENT;
    rumbleEvent.user.code = SDL_CODE_GAMECONTROLLER_RUMBLE_TRIGGERS;
    rumbleEvent.user.data1 = (void*)(uintptr_t)controllerNumber;
    rumbleEvent.user.data2 = (void*)(uintptr_t)((leftTrigger << 16) | rightTrigger);
    pushEventOrWarn(rumbleEvent);
}

void Session::clSetMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz)
{
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event setMotionEventStateEvent = {};
    setMotionEventStateEvent.type = SDL_USEREVENT;
    setMotionEventStateEvent.user.code = SDL_CODE_GAMECONTROLLER_SET_MOTION_EVENT_STATE;
    setMotionEventStateEvent.user.data1 = (void*)(uintptr_t)controllerNumber;
    setMotionEventStateEvent.user.data2 = (void*)(uintptr_t)((motionType << 16) | reportRateHz);
    pushEventOrWarn(setMotionEventStateEvent);
}

void Session::clSetControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b)
{
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event setControllerLEDEvent = {};
    setControllerLEDEvent.type = SDL_USEREVENT;
    setControllerLEDEvent.user.code = SDL_CODE_GAMECONTROLLER_SET_CONTROLLER_LED;
    setControllerLEDEvent.user.data1 = (void*)(uintptr_t)controllerNumber;
    setControllerLEDEvent.user.data2 = (void*)(uintptr_t)(r << 16 | g << 8 | b);
    pushEventOrWarn(setControllerLEDEvent);
}

void Session::clSetAdaptiveTriggers(uint16_t controllerNumber, uint8_t eventFlags, uint8_t typeLeft, uint8_t typeRight, uint8_t *left, uint8_t *right){
    // We push an event for the main thread to handle in order to properly synchronize
    // with the removal of game controllers that could result in our game controller
    // going away during this callback.
    SDL_Event setControllerLEDEvent = {};
    setControllerLEDEvent.type = SDL_USEREVENT;
    setControllerLEDEvent.user.code = SDL_CODE_GAMECONTROLLER_SET_ADAPTIVE_TRIGGERS;
    setControllerLEDEvent.user.data1 = (void*)(uintptr_t)controllerNumber;

    // Based on the following SDL code:
    // https://github.com/libsdl-org/SDL/blob/120c76c84bbce4c1bfed4e9eb74e10678bd83120/test/testgamecontroller.c#L286-L307
    DualSenseOutputReport *state = (DualSenseOutputReport *) SDL_malloc(sizeof(DualSenseOutputReport));
    if (state == nullptr) {
        SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                     "Unable to allocate DualSense adaptive trigger report");
        return;
    }
    SDL_zero(*state);
    state->validFlag0 = (eventFlags & DS_EFFECT_RIGHT_TRIGGER) | (eventFlags & DS_EFFECT_LEFT_TRIGGER);
    state->rightTriggerEffectType = typeRight;
    SDL_memcpy(state->rightTriggerEffect, right, sizeof(state->rightTriggerEffect));
    state->leftTriggerEffectType = typeLeft;
    SDL_memcpy(state->leftTriggerEffect, left, sizeof(state->leftTriggerEffect));

    setControllerLEDEvent.user.data2 = (void *) state;
    if (SDL_PushEvent(&setControllerLEDEvent) <= 0) {
        SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                     "Unable to queue DualSense adaptive trigger effect: %s",
                     SDL_GetError());
        SDL_free(state);
    }
}

bool Session::chooseDecoder(StreamingPreferences::VideoDecoderSelection vds,
                            StreamingPreferences::RendererSelection renderer, SDL_Window* window,
                            int videoFormat, int width, int height, int frameRate, bool enableVsync,
                            bool enableFramePacing, bool enableVideoEnhancement,
                            bool ignoreAspectRatio, bool testOnly, IVideoDecoder*& chosenDecoder,
                            int hdrMode, bool forcePullDecoder)
{
    StreamingPreferences::resolveVideoPipeline(videoFormat, vds, renderer);
    DECODER_PARAMETERS params = {};

    // We should never have vsync enabled for test-mode.
    // It introduces unnecessary delay for renderers that may
    // block while waiting for a backbuffer swap.
    SDL_assert(!enableVsync || !testOnly);

    params.width = width;
    params.height = height;
    params.frameRate = frameRate;
    params.videoFormat = videoFormat;
    // Legacy 10-bit probes default to PQ, while an 8-bit fallback is always
    // SDR even when the original session requested HDR. PyroWave carries the
    // selected signal mode separately from its single format ID.
    params.hdrMode = videoFormat == VIDEO_FORMAT_PYROWAVE      ? hdrMode
                     : (videoFormat & VIDEO_FORMAT_MASK_10BIT) ? (hdrMode == 2 ? 2 : 1)
                                                               : 0;
    params.window = window;
    params.enableVsync = enableVsync;
    params.enableFramePacing = enableFramePacing;
    // Preserve the saved preference while making the effective decoder state
    // match the UI: video enhancement is unavailable with software decoding.
    params.enableVideoEnhancement = enableVideoEnhancement &&
                                    vds != StreamingPreferences::VDS_FORCE_SOFTWARE;
    params.ignoreAspectRatio = ignoreAspectRatio;
    params.testOnly = testOnly;
    params.vds = vds;
    params.renderer = renderer;

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "V-sync %s",
                enableVsync ? "enabled" : "disabled");

    // PyroWave is a dedicated compute decoder, not an FFmpeg/Vulkan Video or
    // SLVideo codec. Route it before conventional decoder selection on every
    // platform, including probe and decoder recreation.
    if (videoFormat == VIDEO_FORMAT_PYROWAVE) {
#ifdef HAVE_PYROWAVE
        chosenDecoder = new PyrowaveVideoDecoder(testOnly);
        if (chosenDecoder->initialize(&params)) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "PyroWave video decoder chosen");
            return true;
        }
        delete chosenDecoder;
#endif
        chosenDecoder = nullptr;
        // Never send the experimental format to a conventional decoder.
        return false;
    }

#ifdef HAVE_SLVIDEO
    // The callback contract is selected before the host negotiates a codec. If
    // the preferred decoder uses pull mode, keep all fallback choices in pull
    // mode too; SLVideo only consumes push callbacks and would otherwise stall
    // when the host falls back to H.264.
    if (!forcePullDecoder) {
        chosenDecoder = new SLVideoDecoder(testOnly);
        if (chosenDecoder->initialize(&params)) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "SLVideo video decoder chosen");
            return true;
        } else {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unable to load SLVideo decoder");
            delete chosenDecoder;
            chosenDecoder = nullptr;
        }
    }
#endif

#ifdef HAVE_FFMPEG
    chosenDecoder = new FFmpegVideoDecoder(testOnly);
    if (chosenDecoder->initialize(&params)) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "FFmpeg-based video decoder chosen");
        return true;
    }
    else {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to load FFmpeg decoder");
        delete chosenDecoder;
        chosenDecoder = nullptr;
    }
#endif

#if !defined(HAVE_FFMPEG) && !defined(HAVE_SLVIDEO)
#error No video decoding libraries available!
#endif

    // If we reach this, we didn't initialize any decoders successfully
    return false;
}

int Session::drSetup(int videoFormat, int width, int height, int frameRate, void *, int)
{
    s_ActiveSession->m_ActiveVideoFormat = videoFormat;
    s_ActiveSession->m_ActiveVideoWidth = width;
    s_ActiveSession->m_ActiveVideoHeight = height;
    s_ActiveSession->m_ActiveVideoFrameRate = frameRate;

    // Defer decoder setup until we've started streaming so we
    // don't have to hide and show the SDL window (which seems to
    // cause pointer hiding to break on Windows).

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Video stream is %dx%dx%d (format 0x%x)",
                width, height, frameRate, videoFormat);

    return 0;
}

int Session::drSubmitDecodeUnit(PDECODE_UNIT du)
{
    s_ActiveSession->m_HasReceivedVideo = true;

    // Use a lock since we'll be yanking this decoder out
    // from underneath the session when we initiate destruction.
    // We need to destroy the decoder on the main thread to satisfy
    // some API constraints (like DXVA2). If we can't acquire it,
    // that means the decoder is about to be destroyed, so we can
    // safely return DR_OK and wait for the IDR frame request by
    // the decoder reinitialization code.

    if (SDL_TryLockMutex(s_ActiveSession->m_DecoderLock) == 0) {
        IVideoDecoder* decoder = s_ActiveSession->m_VideoDecoder;
        if (decoder != nullptr) {
            int ret = decoder->submitDecodeUnit(du);
            SDL_UnlockMutex(s_ActiveSession->m_DecoderLock);
            return ret;
        }
        else {
            SDL_UnlockMutex(s_ActiveSession->m_DecoderLock);
            return DR_OK;
        }
    }
    else {
        // Decoder is going away. Ignore anything coming in until
        // the lock is released.
        return DR_OK;
    }
}

void Session::getDecoderInfo(SDL_Window* window,
                             bool& isHardwareAccelerated, bool& isFullScreenOnly,
                             bool& isHdrSupported, QSize& maxResolution)
{
    IVideoDecoder* decoder;

    // Since AV1 support on the host side is in its infancy, let's not consider
    // _only_ a working AV1 decoder to be acceptable and still show the warning
    // dialog indicating lack of hardware decoding support.

    // Try an HEVC Main10 decoder first to see if we have HDR support
    if (chooseDecoder(StreamingPreferences::VDS_FORCE_HARDWARE,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_H265_MAIN10, 1920, 1080, 60,
                      false, false, false, false, true, decoder)) {
        isHardwareAccelerated = decoder->isHardwareAccelerated();
        isFullScreenOnly = decoder->isAlwaysFullScreen();
        isHdrSupported = decoder->isHdrSupported();
        maxResolution = decoder->getDecoderMaxResolution();
        delete decoder;

        return;
    }

    // Try an AV1 Main10 decoder next to see if we have HDR support
    if (chooseDecoder(StreamingPreferences::VDS_FORCE_HARDWARE,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_AV1_MAIN10, 1920, 1080, 60,
                      false, false, false, false, true, decoder)) {
        // If we've got a working AV1 Main 10-bit decoder, we'll enable the HDR checkbox
        // but we will still continue probing to get other attributes for HEVC or H.264
        // decoders. See the AV1 comment at the top of the function for more info.
        isHdrSupported = decoder->isHdrSupported();
        delete decoder;
    }
    else {
        // If we found no hardware decoders with HDR, check for a renderer
        // that supports HDR rendering with software decoded frames.
        if (chooseDecoder(StreamingPreferences::VDS_FORCE_SOFTWARE,
                          StreamingPreferences::RS_PROBE_ONLY,
                          window, VIDEO_FORMAT_H265_MAIN10, 1920, 1080, 60,
                          false, false, false, false, true, decoder) ||
            chooseDecoder(StreamingPreferences::VDS_FORCE_SOFTWARE,
                          StreamingPreferences::RS_PROBE_ONLY,
                          window, VIDEO_FORMAT_AV1_MAIN10, 1920, 1080, 60,
                          false, false, false, false, true, decoder)) {
            isHdrSupported = decoder->isHdrSupported();
            delete decoder;
        }
        else {
            // We weren't compiled with an HDR-capable renderer or we don't
            // have the required GPU driver support for any HDR renderers.
            isHdrSupported = false;
        }
    }

    // Try a regular hardware accelerated HEVC decoder now
    if (chooseDecoder(StreamingPreferences::VDS_FORCE_HARDWARE,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_H265, 1920, 1080, 60,
                      false, false, false, false, true, decoder)) {
        isHardwareAccelerated = decoder->isHardwareAccelerated();
        isFullScreenOnly = decoder->isAlwaysFullScreen();
        maxResolution = decoder->getDecoderMaxResolution();
        delete decoder;

        return;
    }


#if 0 // See AV1 comment at the top of this function
    if (chooseDecoder(StreamingPreferences::VDS_FORCE_HARDWARE,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_AV1_MAIN8, 1920, 1080, 60,
                      false, false, false, false, true, decoder)) {
        isHardwareAccelerated = decoder->isHardwareAccelerated();
        isFullScreenOnly = decoder->isAlwaysFullScreen();
        maxResolution = decoder->getDecoderMaxResolution();
        delete decoder;

        return;
    }
#endif

    // If we still didn't find a hardware decoder, try H.264 now.
    // This will fall back to software decoding, so it should always work.
    if (chooseDecoder(StreamingPreferences::VDS_AUTO,
                      StreamingPreferences::RS_PROBE_ONLY,
                      window, VIDEO_FORMAT_H264, 1920, 1080, 60,
                      false, false, false, false, true, decoder)) {
        isHardwareAccelerated = decoder->isHardwareAccelerated();
        isFullScreenOnly = decoder->isAlwaysFullScreen();
        maxResolution = decoder->getDecoderMaxResolution();
        delete decoder;

        return;
    }

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Failed to find ANY working H.264 or HEVC decoder!");
}

Session::DecoderAvailability
Session::getDecoderAvailability(SDL_Window* window, StreamingPreferences::VideoDecoderSelection vds,
                                int videoFormat, int width, int height, int frameRate, int hdrMode)
{
    IVideoDecoder* decoder;

    if (!chooseDecoder(vds, StreamingPreferences::RS_PROBE_ONLY, window, videoFormat, width, height,
                       frameRate, false, false, false, false, true, decoder, hdrMode)) {
        return DecoderAvailability::None;
    }

    bool hw = decoder->isHardwareAccelerated();

    delete decoder;

    return hw ? DecoderAvailability::Hardware : DecoderAvailability::Software;
}

bool Session::populateDecoderProperties(SDL_Window* window)
{
    IVideoDecoder* decoder;
    const int videoFormat = m_SupportedVideoFormats.first();

    // NB: We pass the real renderer selection rather than RS_PROBE_ONLY
    // here because this is operating on the real streaming window, and
    // instantiating Metal or AVSBDL renderers can interfere with MoltenVK's
    // attempt to change the window's colorspace, causing washed out colors.
    if (!chooseDecoder(m_Preferences->videoDecoderSelection, m_Preferences->rendererSelection,
                       window, videoFormat, m_StreamConfig.width,
                       m_StreamConfig.height, m_StreamConfig.fps, false, false, false, false, true,
                       decoder, m_StreamConfig.hdrMode)) {
        return false;
    }

    if (m_StreamConfig.hdrMode != 0) {
        const bool hdr10Plus = m_StreamConfig.hdrMode == StreamingPreferences::HDR_PQ &&
                               (videoFormat & VIDEO_FORMAT_MASK_10BIT) &&
                               (videoFormat & (VIDEO_FORMAT_MASK_H265 | VIDEO_FORMAT_MASK_AV1)) &&
                               decoder->supportsHdr10Plus();
        m_StreamConfig.dynamicHdrCaps = hdr10Plus ? DYNAMIC_HDR_CAPS_HDR10_PLUS : 0;
        // The SDP writer omits an all-zero report with the automatic preference.
        // Send the base-HDR preference when the selected renderer has no support.
        constexpr int automatic = 0;
        constexpr int baseHdrOnly = 3;
        m_StreamConfig.dynamicHdrPreference = hdr10Plus ? automatic : baseHdrOnly;
    }

    m_VideoCallbacks.capabilities = decoder->getDecoderCapabilities();
    if (m_VideoCallbacks.capabilities & CAPABILITY_PULL_RENDERER) {
        // It is an error to pass a push callback when in pull mode
        m_VideoCallbacks.submitDecodeUnit = nullptr;
    }
    else {
        m_VideoCallbacks.submitDecodeUnit = drSubmitDecodeUnit;
    }

    if (Utils::getEnvironmentVariableOverride("COLOR_SPACE_OVERRIDE", &m_StreamConfig.colorSpace)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Using colorspace override: %d",
                    m_StreamConfig.colorSpace);
    }
    else {
        m_StreamConfig.colorSpace = decoder->getDecoderColorspace();
    }

    if (Utils::getEnvironmentVariableOverride("COLOR_RANGE_OVERRIDE", &m_StreamConfig.colorRange)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Using color range override: %d",
                    m_StreamConfig.colorRange);
    }
    else {
        m_StreamConfig.colorRange = decoder->getDecoderColorRange();
    }

    if (decoder->isAlwaysFullScreen()) {
        m_IsFullScreen = true;
    }

    delete decoder;

    return true;
}

Session::Session(NvComputer* computer, NvApp& app, StreamingPreferences* preferences,
                 QString launchDisplayName, std::optional<bool> launchUseVdd)
    : m_Preferences(preferences ? preferences : StreamingPreferences::get()),
      m_IsFullScreen(m_Preferences->windowMode != StreamingPreferences::WM_WINDOWED ||
                     !WMUtils::isRunningDesktopEnvironment()),
      m_Computer(&m_SessionHost), m_App(app), m_LaunchDisplayName(std::move(launchDisplayName)),
      m_LaunchUseVdd(launchUseVdd), m_Window(nullptr), m_VideoDecoder(nullptr),
      m_DecoderLock(SDL_CreateMutex()), m_AudioLock(SDL_CreateMutex()), m_AudioMuted(false),
      m_PlaybackVolume(m_Preferences->playbackVolume), m_QtWindow(nullptr),
      m_WaylandStreamWindow(nullptr),
      m_UnexpectedTermination(true), // Failure prior to streaming is unexpected
      m_InputHandler(nullptr), m_MouseEmulationRefCount(0), m_FlushingWindowEventsRef(0),
      m_ShouldExit(false), m_ConnectionInterrupted(false), m_HasReceivedVideo(false),
      m_LastTerminationErrorCode(0), m_AsyncConnectionSuccess(false),
      m_LastClientSdrWhiteNits(0.0f), m_PortTestResults(0), m_OpusDecoder(nullptr),
      m_AudioRenderer(nullptr), m_AudioRendererSuspended(false),
      m_DualSenseHapticsRenderer(nullptr), m_AudioSampleCount(0), m_DropAudioEndTime(0),
      m_MenuPanel(nullptr), m_DeferCaptureRestore(false), m_PendingMicToggle(false),
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
      m_StylusReplayTest(nullptr), m_WasCapturedBeforeStylusReplayPanel(false),
#endif
      m_SunshineAbrEnabled(false), m_LastAbrFeedbackTicks(0),
      m_AbrFeedbackInFlight(std::make_shared<std::atomic_bool>(false)),
      m_AbrCurrentBitrateKbps(std::make_shared<std::atomic_int>(0)), m_Toast(nullptr),
      m_FileMappingState(OverlayMenuPanel::FileMappingState::Unknown),
      m_FileMappingDetail(tr("Checking")), m_FileMappingToast(), m_FileMappingToastPending(false),
      m_FileMappingProbeState(nullptr), m_FileMappingMountState(nullptr), m_FileMappingMountPath(),
      m_FileMappingSessionId(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      m_MenuCloseTicks(0), m_MicStream(nullptr)
{
    QReadLocker hostLock(&computer->lock);
    m_SessionHost = *computer;
    m_StreamLock = new StreamLock(computer->uuid, computer->name, this);
#ifdef HAVE_EASYTIER
    if (!computer->easyTierAddress.isNull() && computer->activeAddress == computer->easyTierAddress)
        m_DirectRoute = EasyTier::current({ computer->uuid, computer->serverCert });
#endif
    memset(&m_LastAbrVideoStats, 0, sizeof(m_LastAbrVideoStats));
    m_ClipboardHelper = nullptr;
}

Session::~Session()
{
    // NB: This may not get destroyed for a long time! Don't put any non-trivial cleanup here.
    // Use Session::exec() or DeferredSessionCleanupTask instead.

    if (m_ClipboardHelper != nullptr) {
        stopClipboardHelper();
    }

    if (m_UsbTunnel != nullptr) {
        m_UsbTunnel->disconnect(this);
        m_UsbTunnel->stop();
        delete m_UsbTunnel;
        m_UsbTunnel = nullptr;
    }

    if (m_UsbLocalServer != nullptr) {
        m_UsbLocalServer->stop();
        delete m_UsbLocalServer;
        m_UsbLocalServer = nullptr;
    }

    delete m_DualSenseHapticsRenderer;
    m_DualSenseHapticsRenderer = nullptr;

    SDL_DestroyMutex(m_DecoderLock);
    SDL_DestroyMutex(m_AudioLock);
}

void Session::updateRemoteUsbMenuState()
{
    if (m_MenuPanel == nullptr) {
        return;
    }

    m_MenuPanel->updateRemoteUsbState(
        m_Preferences->usbForwardingEnabled, m_RemoteUsbState,
        m_RemoteUsbDevices, m_RemoteUsbActiveDeviceId, m_RemoteUsbDetail);
}

void Session::refreshRemoteUsbDevices()
{
    m_RemoteUsbDevices.clear();

    if (m_Preferences->usbForwardingEnabled) {
        /* Only shared (bound) devices can be forwarded, so the overlay lists
         * exactly those. Binding itself is a desktop-side, elevated action. */
        const QVariantList shared = UsbForwardingBackend::get()->devices();
        for (const QVariant& entry : shared) {
            const QVariantMap device = entry.toMap();
            if (!device.value(QStringLiteral("isBound")).toBool() ||
                !device.value(QStringLiteral("isConnected")).toBool()) {
                continue;
            }
            // Linux：共享后端口上被换成另一台设备（busid 相同、身份不符）
            // 时禁止转发，避免张冠李戴；isReplaced 仅 Linux 后端产生。
            if (device.value(QStringLiteral("isReplaced")).toBool()) {
                continue;
            }
            OverlayMenuPanel::RemoteUsbDevice menuDevice;
            menuDevice.id = device.value(QStringLiteral("busId")).toString();
            if (menuDevice.id.isEmpty()) {
                continue;
            }
            menuDevice.label = device.value(QStringLiteral("description")).toString();
            if (menuDevice.label.isEmpty()) {
                menuDevice.label = tr("USB device");
            }
            menuDevice.detail = device.value(QStringLiteral("vidPid")).toString().toUpper();
            menuDevice.supported = device.value(QStringLiteral("isSupported")).toBool();
            m_RemoteUsbDevices.push_back(std::move(menuDevice));
        }
    }

    if (m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Open &&
        m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Opening &&
        m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Stopping) {
        if (!m_Preferences->usbForwardingEnabled) {
            m_RemoteUsbState = OverlayMenuPanel::RemoteUsbState::Unavailable;
            m_RemoteUsbDetail = tr("Unavailable");
        } else if (m_RemoteUsbDevices.empty()) {
            m_RemoteUsbState = OverlayMenuPanel::RemoteUsbState::Available;
            m_RemoteUsbDetail = tr("No shared devices");
        } else {
            m_RemoteUsbState = OverlayMenuPanel::RemoteUsbState::Available;
            m_RemoteUsbDetail = tr("%1 available").arg(m_RemoteUsbDevices.size());
        }
    }

    updateRemoteUsbMenuState();
}

void Session::enumerateRemoteUsb()
{
    if (!m_Preferences->usbForwardingEnabled) {
        refreshRemoteUsbDevices();
        return;
    }
    // Refreshing the list must not hide the active operation or its Stop action.
    if (m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Open &&
        m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Opening &&
        m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Stopping) {
        m_RemoteUsbState = OverlayMenuPanel::RemoteUsbState::Discovering;
        m_RemoteUsbDetail = tr("Scanning");
    }
    updateRemoteUsbMenuState();

    UsbForwardingBackend* backend = UsbForwardingBackend::get();
    /* devicesChanged is emitted on the Qt thread once the probe finishes. */
    connect(backend, &UsbForwardingBackend::devicesChanged,
            this, &Session::refreshRemoteUsbDevices,
            static_cast<Qt::ConnectionType>(Qt::QueuedConnection |
                                            Qt::UniqueConnection));
    backend->refresh();
}

void Session::startRemoteUsb(const QString &deviceId)
{
    if (!m_Preferences->usbForwardingEnabled || deviceId.isEmpty()) {
        return;
    }
    if (m_UsbTunnel != nullptr || m_UsbCapabilityPending) {
        showStreamingToast(tr("Another USB device is already being forwarded."),
                           3000);
        return;
    }

    bool supported = false;
    for (const auto& device : m_RemoteUsbDevices) {
        if (device.id == deviceId) {
            supported = device.supported;
            break;
        }
    }
    if (!supported) {
        showStreamingToast(tr("This USB device cannot be forwarded."), 3000);
        return;
    }

    UsbForwarding::TunnelConfig config;
    config.busId = deviceId.toUtf8();

    IdentityManager* identity = IdentityManager::get();
    if (identity == nullptr || m_Computer == nullptr) {
        showStreamingToast(tr("USB forwarding is unavailable for this host."),
                           3000);
        return;
    }
    NvAddress address;
    uint16_t httpsPort;
    QString uuid;
#ifdef HAVE_EASYTIER
    std::shared_ptr<EasyTier::Route> usbRoute;
#endif
    {
        QReadLocker locker(&m_Computer->lock);
        address = m_Computer->activeAddress;
        httpsPort = m_Computer->activeHttpsPort;
        uuid = m_Computer->uuid;
        config.host = m_Computer->activeAddress.address();
        config.pinnedServerCertificate = m_Computer->serverCert;
#ifdef HAVE_EASYTIER
        if (!address.isNull() && address == m_Computer->easyTierAddress) {
            usbRoute = EasyTier::current({ uuid, config.pinnedServerCertificate });
            if (!usbRoute || usbRoute->endpoint != address) {
                locker.unlock();
                showStreamingToast(tr("The remote direct connection is no longer available."),
                                   3000);
                return;
            }
        }
#endif
    }
    config.sslConfiguration = identity->getSslConfig();

    m_RemoteUsbActiveDeviceId = deviceId;
    m_RemoteUsbState = OverlayMenuPanel::RemoteUsbState::Opening;
    m_RemoteUsbDetail = tr("Checking host USB forwarding support");
    m_UsbCapabilityPending = true;
    const auto generation = ++m_UsbCapabilityGeneration;
    updateRemoteUsbMenuState();

    struct Result {
        std::optional<UsbForwarding::Capability> capability;
        bool hostUpdateRequired = false;
        QString localError;
    };
    auto result = std::make_shared<Result>();
    // Capture a connection snapshot, never Session or NvComputer, on the worker.
    auto worker = QThread::create([result, address, httpsPort, uuid,
#ifdef HAVE_EASYTIER
                                   usbRoute,
#endif
                                   certificate = config.pinnedServerCertificate] {
        result->localError = UsbForwardingEnvironment::readinessError(
            UsbForwardingEnvironment::probeServices());
        if (!result->localError.isEmpty())
            return;
        try {
            NvHTTP http(address, httpsPort, certificate, true, nullptr, uuid);
            result->capability = http.getUsbForwardingCapability();
#ifdef HAVE_EASYTIER
            if (usbRoute && result->capability->available) {
                if (result->capability->port != usbRoute->remoteUsbPort) {
                    result->localError =
                        Session::tr("The USB port does not match the remote connection. Check the "
                                    "USB forwarding port in Sunshine.");
                    result->capability.reset();
                } else
                    result->capability->port = usbRoute->localUsbPort();
            }
#endif
        } catch (const QtNetworkReplyException& error) {
            result->hostUpdateRequired = error.getError() == QNetworkReply::ContentNotFoundError;
        } catch (const std::exception&) {
            // Never surface/log a response body that could contain credentials.
        }
    });
    connect(worker, &QThread::finished, this,
            [this, result, generation, config = std::move(config)]() mutable {
        if (generation != m_UsbCapabilityGeneration) return;
        m_UsbCapabilityPending = false;
        if (!m_Preferences->usbForwardingEnabled) {
            teardownUsbTunnel();
            return;
        }
        if (!result->localError.isEmpty() || !result->capability || !result->capability->available) {
            const QString message = !result->localError.isEmpty() ? result->localError : result->hostUpdateRequired
                ? tr("Update Sunshine to use automatic USB forwarding setup.")
                : !result->capability ? tr("Could not check host USB forwarding. Try again.")
                : result->capability->reason == QStringLiteral("disabled")
                    ? tr("Enable USB forwarding in Sunshine settings and restart the host.")
                    : tr("Host USB forwarding is unavailable. Check its driver and settings.");
            teardownUsbTunnel();
            m_RemoteUsbDetail = message;
            updateRemoteUsbMenuState();
            showStreamingToast(message, 5000);
            return;
        }
        config.port = result->capability->port;
        config.sessionToken = result->capability->token;
        startConfiguredRemoteUsb(std::move(config));
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

void Session::startConfiguredRemoteUsb(UsbForwarding::TunnelConfig config)
{
#ifdef Q_OS_DARWIN
    /* macOS has no resident USB/IP service: spawn the bundled moonlight-usbd
     * for this device and point the tunnel at its ephemeral loopback port.
     * Spawned on the Session thread with blocking waits (like the clipboard
     * helper), never on the capability worker above. */
    m_UsbLocalServer = new UsbForwardingLocalServer();
    quint16 helperPort = 0;
    QString helperError;
    if (!m_UsbLocalServer->start({QString::fromUtf8(config.busId)},
                                 &helperPort, &helperError)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "USB helper failed to start: %s",
                    helperError.toUtf8().constData());
        const QString message = helperError.contains(QLatin1String("device_occupied"))
                ? tr("This USB device is in use by macOS and cannot be forwarded.")
                : helperError.contains(QLatin1String("device_not_found"))
                      ? tr("The USB device was unplugged. Refresh the list and try again.")
                      : tr("Could not start the local USB sharing service.");
        delete m_UsbLocalServer;
        m_UsbLocalServer = nullptr;
        teardownUsbTunnel();
        m_RemoteUsbDetail = message;
        updateRemoteUsbMenuState();
        showStreamingToast(message, 5000);
        return;
    }
    config.localHost = QStringLiteral("127.0.0.1");
    config.localPort = helperPort;
#endif

    m_RemoteUsbDetail = tr("Connecting");
    updateRemoteUsbMenuState();
    m_UsbTunnel = new UsbForwarding::Tunnel(std::move(config), this);
    connect(m_UsbTunnel, &UsbForwarding::Tunnel::forwarding, this, [this] {
        m_RemoteUsbState = OverlayMenuPanel::RemoteUsbState::Open;
        m_RemoteUsbDetail = tr("Connected");
        updateRemoteUsbMenuState();
        showStreamingToast(tr("USB tunnel connected. Check device availability on the host."), 4000);
    });
    connect(m_UsbTunnel, &UsbForwarding::Tunnel::finished,
            this, [this](const QString& message) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "USB tunnel finished: %s",
                    message.toUtf8().constData());
        if (!message.isEmpty()) {
            showStreamingToast(message, 4000);
        }
        teardownUsbTunnel();
    });

    QString startError;
    if (!m_UsbTunnel->start(&startError)) {
        showStreamingToast(startError, 4000);
        teardownUsbTunnel();
    }
}

void Session::stopRemoteUsb()
{
    if (m_UsbTunnel == nullptr && !m_UsbCapabilityPending) {
        return;
    }
    m_RemoteUsbState = OverlayMenuPanel::RemoteUsbState::Stopping;
    m_RemoteUsbDetail = tr("Releasing");
    updateRemoteUsbMenuState();
    teardownUsbTunnel();
}

void Session::teardownUsbTunnel()
{
    ++m_UsbCapabilityGeneration;
    m_UsbCapabilityPending = false;
    if (m_UsbTunnel != nullptr) {
        m_UsbTunnel->disconnect(this);
        m_UsbTunnel->stop();
        m_UsbTunnel->deleteLater();
        m_UsbTunnel = nullptr;
    }
    if (m_UsbLocalServer != nullptr) {
        m_UsbLocalServer->stop();
        delete m_UsbLocalServer;
        m_UsbLocalServer = nullptr;
    }
    m_RemoteUsbActiveDeviceId.clear();
    m_RemoteUsbState = OverlayMenuPanel::RemoteUsbState::Available;
    refreshRemoteUsbDevices();
}

bool Session::followsScreenResolution() const
{
    return m_Preferences->followsScreenResolutionForLaunch();
}

QObject* Session::streamLock() const
{
    return m_StreamLock;
}

void Session::inheritStreamApproval(const StreamLock& source)
{
    m_StreamLock->inheritApproval(source);
}

bool Session::initialize(QQuickWindow* qtWindow, const QSize& decoderLimit)
{
    if (!m_StreamLock->authorized()) {
        emit displayLaunchError(tr("The stream lock changed. Start the stream again."));
        return false;
    }
    m_QtWindow = qtWindow;
#ifdef Q_OS_WIN32
    // Capture this on the Qt thread. The launch request is assembled later on
    // a worker thread, where reading QWindow/QScreen state would be unsafe.
    if (m_QtWindow != nullptr && m_QtWindow->screen() != nullptr) {
        m_ClientDisplayName = m_QtWindow->screen()->name();
    }
#endif

    // SDL reads this hint when the video subsystem initializes. Configure it for
    // each session so preference changes take effect on the next stream without
    // restarting Moonlight. This hint makes sens only on macOS currently.
    bool nativeTouchpadEnabled = m_Preferences->enableNativeTouchpad;
    SDL_SetHint(SDL_HINT_TRACKPAD_IS_TOUCH_ONLY, nativeTouchpadEnabled ? "1" : "0");

    m_BaseStreamResolution = m_Preferences->streamResolutionForLaunch();
    int streamFps = m_Preferences->streamFpsForLaunch();
    const bool followResolution = followsScreenResolution();
    const bool followFps = m_Preferences->followsScreenFpsForLaunch();
    const int scalePercent = m_Preferences->streamResolutionScalePercent();
    if (followResolution || followFps) {
        QScreen* screen = qtWindow ? qtWindow->screen() : QGuiApplication::primaryScreen();
        const auto mode = StreamUtils::displayModeForScreen(screen);
        if (followResolution && StreamingPreferences::canFollowScreenResolution(
                                    mode.resolution, decoderLimit, scalePercent)) {
            m_BaseStreamResolution = mode.resolution;
        }
        if (followFps && mode.fps > 0) {
            streamFps = mode.fps;
        }
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Resolved stream display mode: %dx%d at %d FPS",
                    m_BaseStreamResolution.width(), m_BaseStreamResolution.height(), streamFps);
    }

#ifdef Q_OS_DARWIN
    if (qEnvironmentVariableIntValue("I_WANT_BUGGY_FULLSCREEN") == 0) {
        // The safe-area resolution needs SDL's native fullscreen Space even
        // in exclusive mode. Borderless mode already requests a Space.
        bool shouldUseFullScreenSpaces = m_Preferences->windowMode != StreamingPreferences::WM_FULLSCREEN;
        const auto displayCount = QGuiApplication::screens().size();
        for (int i = 0; !shouldUseFullScreenSpaces && i < displayCount; ++i) {
            SDL_DisplayMode native;
            SDL_Rect safe;
            if (StreamUtils::getNativeDesktopMode(i, &native, &safe) &&
                (safe.h != native.h || safe.w != native.w) &&
                m_BaseStreamResolution == QSize(safe.w, safe.h)) {
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Using a fullscreen Space for the native safe area");
                shouldUseFullScreenSpaces = true;
            }
        }

        // Using modesetting on modern versions of macOS is extremely unreliable
        // and leads to hangs, deadlocks, and other nasty stuff. The only time
        // people seem to use it is to get the full screen on notched Macs,
        // which borderless presentation can do without changing the display mode.
        //
        // https://github.com/moonlight-stream/moonlight-qt/issues/973
        // https://github.com/moonlight-stream/moonlight-qt/issues/999
        // https://github.com/moonlight-stream/moonlight-qt/issues/1211
        // https://github.com/moonlight-stream/moonlight-qt/issues/1218
        SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, shouldUseFullScreenSpaces ? "1" : "0");
    }
#endif

    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return false;
    }

    // Stop text input. SDL enables it by default
    // when we initialize the video subsystem, but this
    // causes an IME popup when certain keys are held down
    // on macOS.
    SDL_StopTextInput();

    LiInitializeStreamConfiguration(&m_StreamConfig);
    const QSize requestedVideoSize =
        StreamingPreferences::scaleStreamResolution(m_BaseStreamResolution, scalePercent);
    m_StreamConfig.width = requestedVideoSize.width();
    m_StreamConfig.height = requestedVideoSize.height();

    int x, y, width, height;
    getWindowDimensions(x, y, width, height);

    // Create a hidden window to use for decoder initialization tests
    SDL_Window* testWindow = StreamUtils::createTestWindow();
    if (!testWindow) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to create window for hardware decode test: %s",
                     SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return false;
    }

    qInfo() << "Server GPU:" << m_Computer->gpuModel;
    qInfo() << "Server GFE version:" << m_Computer->gfeVersion;

    LiInitializeVideoCallbacks(&m_VideoCallbacks);
    m_VideoCallbacks.setup = drSetup;

    m_StreamConfig.fps = streamFps;
    m_StreamConfig.videoFecPercentage = m_Preferences->fecPercentage;

#ifndef STEAM_LINK
    // Opt-in to all encryption features if we detect that the platform
    // has AES cryptography acceleration instructions and more than 2 cores.
    if (StreamUtils::hasFastAes() && SDL_GetCPUCount() > 2) {
        m_StreamConfig.encryptionFlags = ENCFLG_ALL;
    }
    else {
        // Enable audio encryption as long as we're not on Steam Link.
        // That hardware can hardly handle Opus decoding at all.
        m_StreamConfig.encryptionFlags = ENCFLG_AUDIO;
    }
#endif

    RAND_bytes(reinterpret_cast<unsigned char*>(m_StreamConfig.remoteInputAesKey),
               sizeof(m_StreamConfig.remoteInputAesKey));

    // Only the first 4 bytes are populated in the RI key IV
    RAND_bytes(reinterpret_cast<unsigned char*>(m_StreamConfig.remoteInputAesIv), 4);

    switch (m_Preferences->audioConfig)
    {
    case StreamingPreferences::AC_STEREO:
        m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
        break;
    case StreamingPreferences::AC_51_SURROUND:
        m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_51_SURROUND;
        break;
    case StreamingPreferences::AC_71_SURROUND:
        m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_71_SURROUND;
        break;
    case StreamingPreferences::AC_714_SURROUND:
        m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_714_SURROUND;
        break;
    }

    m_StreamConfig.enableMic = m_Preferences->enableMicrophone;

    LiInitializeAudioCallbacks(&m_AudioCallbacks);
    m_AudioCallbacks.init = arInit;
    m_AudioCallbacks.cleanup = arCleanup;
    m_AudioCallbacks.decodeAndPlaySample = arDecodeAndPlaySample;
    m_AudioCallbacks.capabilities = getAudioRendererCapabilities(m_StreamConfig.audioConfiguration);

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Audio channel count: %d",
                CHANNEL_COUNT_FROM_AUDIO_CONFIGURATION(m_StreamConfig.audioConfiguration));
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Audio channel mask: %X",
                CHANNEL_MASK_FROM_AUDIO_CONFIGURATION(m_StreamConfig.audioConfiguration));

    // Start with all codecs and profiles in priority order
    m_SupportedVideoFormats.append(VIDEO_FORMAT_AV1_HIGH10_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_AV1_MAIN10);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H265_REXT10_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H265_MAIN10);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_AV1_HIGH8_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_AV1_MAIN8);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H265_REXT8_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H265);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H264_HIGH8_444);
    m_SupportedVideoFormats.append(VIDEO_FORMAT_H264);

    switch (m_Preferences->videoCodecConfig) {
    case StreamingPreferences::VCC_FORCE_PYROWAVE:
    case StreamingPreferences::VCC_AUTO: {
        // Codecs are checked in order of ascending decode complexity to ensure
        // the the deprioritized list prefers lighter codecs for software decoding

        // H.264 is already the lowest priority codec, so we don't need to do
        // any probing for deprioritization for it here.

        auto hevcDA = getDecoderAvailability(testWindow,
                                             m_Preferences->videoDecoderSelection,
                                             m_Preferences->enableYUV444 ?
                                                 (m_Preferences->enableHdr ? VIDEO_FORMAT_H265_REXT10_444 : VIDEO_FORMAT_H265_REXT8_444) :
                                                 (m_Preferences->enableHdr ? VIDEO_FORMAT_H265_MAIN10 : VIDEO_FORMAT_H265),
                                             m_StreamConfig.width,
                                             m_StreamConfig.height,
                                             m_StreamConfig.fps);
        if (hevcDA == DecoderAvailability::None && m_Preferences->enableHdr) {
            // Remove all 10-bit HEVC profiles
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_H265 & VIDEO_FORMAT_MASK_10BIT);

            // Check if we have 10-bit AV1 support
            auto av1DA = getDecoderAvailability(testWindow,
                                                m_Preferences->videoDecoderSelection,
                                                m_Preferences->enableYUV444 ? VIDEO_FORMAT_AV1_HIGH10_444 : VIDEO_FORMAT_AV1_MAIN10,
                                                m_StreamConfig.width,
                                                m_StreamConfig.height,
                                                m_StreamConfig.fps);
            if (av1DA == DecoderAvailability::None) {
                // Remove all 10-bit AV1 profiles
                m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_AV1 & VIDEO_FORMAT_MASK_10BIT);

                // There are no available 10-bit profiles, so reprobe for 8-bit HEVC
                // and we'll proceed as normal for an SDR streaming scenario.
                SDL_assert(!(m_SupportedVideoFormats & VIDEO_FORMAT_MASK_10BIT));
                hevcDA = getDecoderAvailability(testWindow,
                                                m_Preferences->videoDecoderSelection,
                                                m_Preferences->enableYUV444 ? VIDEO_FORMAT_H265_REXT8_444 : VIDEO_FORMAT_H265,
                                                m_StreamConfig.width,
                                                m_StreamConfig.height,
                                                m_StreamConfig.fps);
            }
        }

        if (hevcDA != DecoderAvailability::Hardware) {
            // Deprioritize HEVC unless the user forced software decoding and enabled HDR.
            // We need HEVC in that case because we cannot support 10-bit content with H.264,
            // which would ordinarily be prioritized for software decoding performance.
            if (m_Preferences->videoDecoderSelection != StreamingPreferences::VDS_FORCE_SOFTWARE || !m_Preferences->enableHdr) {
                m_SupportedVideoFormats.deprioritizeByMask(VIDEO_FORMAT_MASK_H265);
            }
        }

        // Deprioritize AV1 unless we can't hardware decode HEVC, and have HDR enabled
        // or we're on Windows or a non-x86 Linux/BSD.
        //
        // Normally, we'd assume hardware that can't decode HEVC definitely can't decode
        // AV1 either, and we wouldn't even bother probing for AV1 support. However, some
        // Windows business systems have HEVC support disabled in firmware from the factory,
        // yet they can still decode AV1 in hardware. To avoid falling back to H.264 on
        // these systems, we don't deprioritize AV1. This firmware-based HEVC licensing
        // behavior seems to be unique to Windows, and Linux on the same system is able
        // to decode HEVC in hardware normally using VAAPI.
        // https://www.reddit.com/r/GeForceNOW/comments/1omsckt/psa_be_wary_of_purchasing_dell_computers_with/
        //
        // Some embedded Linux platforms have incomplete V4L2 decoding support which can
        // lead to unusual cases where a system might support H.264 and AV1 but not HEVC,
        // even if the underlying hardware supports all three. RK3588 is an example of
        // such a SoC. To handle this situation, we will also probe for AV1 if we're on
        // a non-x86 non-macOS UNIX system.
        //
        // We want to keep AV1 at the top of the list for HDR with software decoding
        // because dav1d is higher performance than FFmpeg's HEVC software decoder.
        if (hevcDA == DecoderAvailability::Hardware
#if !defined(Q_OS_WIN32) && (!(defined(Q_OS_UNIX) && !defined(Q_OS_DARWIN)) || defined(Q_PROCESSOR_X86))
            || !m_Preferences->enableHdr
#endif
            ) {
            m_SupportedVideoFormats.deprioritizeByMask(VIDEO_FORMAT_MASK_AV1);
        }
        else if (!m_Preferences->enableHdr &&
                   getDecoderAvailability(testWindow,
                                          m_Preferences->videoDecoderSelection,
                                          m_Preferences->enableYUV444 ? VIDEO_FORMAT_AV1_HIGH8_444 : VIDEO_FORMAT_AV1_MAIN8,
                                          m_StreamConfig.width,
                                          m_StreamConfig.height,
                                          m_StreamConfig.fps) != DecoderAvailability::Hardware) {
            m_SupportedVideoFormats.deprioritizeByMask(VIDEO_FORMAT_MASK_AV1);
        }

#ifdef Q_OS_DARWIN
        {
            // Prior to GFE 3.11, GFE did not allow us to constrain
            // the number of reference frames, so we have to fixup the SPS
            // to allow decoding via VideoToolbox on macOS. Since we don't
            // have fixup code for HEVC, just avoid it if GFE is too old.
            QVector<int> gfeVersion = NvHTTP::parseQuad(m_Computer->gfeVersion);
            if (gfeVersion.isEmpty() || // Very old versions don't have GfeVersion at all
                    gfeVersion[0] < 3 ||
                    (gfeVersion[0] == 3 && gfeVersion[1] < 11)) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Disabling HEVC on macOS due to old GFE version");
                m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_H265);
            }
        }
#endif
        break;
    }
    case StreamingPreferences::VCC_FORCE_H264:
        m_SupportedVideoFormats.removeByMask(~VIDEO_FORMAT_MASK_H264);
        break;
    case StreamingPreferences::VCC_FORCE_HEVC:
    case StreamingPreferences::VCC_FORCE_HEVC_HDR_DEPRECATED:
        m_SupportedVideoFormats.removeByMask(~VIDEO_FORMAT_MASK_H265);
        break;
    case StreamingPreferences::VCC_FORCE_AV1:
        // We'll try to fall back to HEVC first if AV1 fails. We'd rather not fall back
        // straight to H.264 if the user asked for AV1 and the host doesn't support it.
        m_SupportedVideoFormats.removeByMask(~(VIDEO_FORMAT_MASK_AV1 | VIDEO_FORMAT_MASK_H265));
        break;
    }

    // NB: Since deprioritization puts codecs in reverse order (at the bottom of the list),
    // we want to deprioritize for the most critical attributes last to ensure they are the
    // lowest priority codecs during server negotiation. Here we do that with YUV 4:4:4 and
    // HDR to ensure we never pick a codec profile that doesn't meet the user's requirement
    // if we can avoid it.

    // Mask off YUV 4:4:4 codecs if the option is not enabled
    if (!m_Preferences->enableYUV444) {
        m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_YUV444);
    }
    else {
        // Deprioritize YUV 4:2:0 codecs if the user wants YUV 4:4:4
        //
        // NB: Since this happens first before deprioritizing HDR, we will
        // pick a YUV 4:4:4 profile instead of a 10-bit profile if they
        // aren't both available together for any codec.
        m_SupportedVideoFormats.deprioritizeByMask(~VIDEO_FORMAT_MASK_YUV444);
    }

    // Mask off 10-bit codecs if HDR is not enabled
    if (!m_Preferences->enableHdr) {
        m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_10BIT);
    }
    else {
        // Deprioritize 8-bit codecs if HDR is enabled
        m_SupportedVideoFormats.deprioritizeByMask(~VIDEO_FORMAT_MASK_10BIT);

        // Set the HDR mode (PQ or HLG) based on user preference
        m_StreamConfig.hdrMode = static_cast<int>(m_Preferences->hdrMode);
    }

#ifdef HAVE_PYROWAVE
    // Probe after ordering the legacy formats: PyroWave uses one format ID
    // for both SDR and HDR and must not be classified by the legacy 10-bit mask.
    const bool pyrowaveRequested = m_Preferences->pyrowaveRequested();
    if (pyrowaveRequested &&
        (m_Preferences->enableYUV444 || !m_Preferences->pyrowaveColorOverridesCompatible())) {
        emitLaunchWarning(
            tr("PyroWave requires full-range 4:2:0 video with BT.709 SDR or BT.2020 HDR10/HLG. "
               "Using another codec for this session."));
    } else if (pyrowaveRequested) {
        IVideoDecoder* pyrowaveDecoder = nullptr;
        if (chooseDecoder(m_Preferences->videoDecoderSelection, m_Preferences->rendererSelection,
                          testWindow, VIDEO_FORMAT_PYROWAVE, m_StreamConfig.width,
                          m_StreamConfig.height, m_StreamConfig.fps, false, false, false, false,
                          true, pyrowaveDecoder, m_StreamConfig.hdrMode)) {
            delete pyrowaveDecoder;
            m_SupportedVideoFormats.prepend(VIDEO_FORMAT_PYROWAVE);
            // This decoder only consumes the base HDR signal. The decoder
            // probe below reports that preference for HDR sessions.
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "PyroWave support detected; advertising experimental format");
        } else {
            emitLaunchWarning(tr("PyroWave could not initialize on this device. Using another "
                                 "codec for this session."));
        }
    }
#else
    if (m_Preferences->pyrowaveRequested()) {
        emitLaunchWarning(tr("PyroWave support is not included in this build. "
                             "Using another codec for this session."));
    }
#endif

    switch (m_Preferences->windowMode)
    {
    default:
        // Normally we'd default to fullscreen desktop when starting in windowed
        // mode, but in the case of a slow GPU, we want to use real fullscreen
        // to allow the display to assist with the video scaling work.
        if (WMUtils::isGpuSlow()) {
            m_FullScreenFlag = SDL_WINDOW_FULLSCREEN;
            break;
        }
        // Fall-through
    case StreamingPreferences::WM_FULLSCREEN_DESKTOP:
        // Only use full-screen desktop mode if we're running a desktop environment
        if (WMUtils::isRunningDesktopEnvironment()) {
            m_FullScreenFlag = SDL_WINDOW_FULLSCREEN_DESKTOP;
            break;
        }
        // Fall-through
    case StreamingPreferences::WM_FULLSCREEN:
#ifdef Q_OS_DARWIN
        if (qEnvironmentVariableIntValue("I_WANT_BUGGY_FULLSCREEN") == 0) {
            // Don't use "real" fullscreen on macOS by default. See comments above.
            m_FullScreenFlag = SDL_WINDOW_FULLSCREEN_DESKTOP;
        }
        else {
            m_FullScreenFlag = SDL_WINDOW_FULLSCREEN;
        }
#else
        m_FullScreenFlag = SDL_WINDOW_FULLSCREEN;
#endif
        break;
    }

#if !SDL_VERSION_ATLEAST(2, 0, 11)
    // HACK: Using a full-screen window breaks mouse capture on the Pi's LXDE
    // GUI environment. Force the session to use windowed mode (which won't
    // really matter anyway because the MMAL renderer always draws full-screen).
    if (qgetenv("DESKTOP_SESSION") == "LXDE-pi") {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Forcing windowed mode on LXDE-Pi");
        m_FullScreenFlag = 0;
    }
#endif

    // Check for validation errors/warnings and emit
    // signals for them, if appropriate
    bool ret = validateLaunch(testWindow);

    if (ret) {
        const QSize validatedVideoSize(m_StreamConfig.width, m_StreamConfig.height);
        const bool resolutionDowngraded = validatedVideoSize != requestedVideoSize;
        if (resolutionDowngraded) {
            // A compatibility downgrade applies to the host display request as well as the video.
            m_BaseStreamResolution = validatedVideoSize;
        }

        // Retain the best legacy format for hosts that don't negotiate
        // PyroWave. The remaining formats have already been ordered and
        // filtered by the usual decoder and host checks above.
        m_StreamConfig.supportedVideoFormats = m_SupportedVideoFormats.front();
#ifdef HAVE_PYROWAVE
        if (m_StreamConfig.supportedVideoFormats == VIDEO_FORMAT_PYROWAVE) {
            for (int format : m_SupportedVideoFormats) {
                if (format != VIDEO_FORMAT_PYROWAVE) {
                    m_StreamConfig.supportedVideoFormats |= format;
                    break;
                }
            }
        }
#endif

        // Populate decoder-dependent properties.
        // Must be done after validateLaunch() since m_StreamConfig is finalized.
        ret = populateDecoderProperties(testWindow);
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
        // The renderer probe may have switched the test window from Vulkan to GL.
        m_WaylandPreferVulkan = (SDL_GetWindowFlags(testWindow) & SDL_WINDOW_VULKAN) != 0;
#endif
    }

    SDL_DestroyWindow(testWindow);

    if (!ret) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return false;
    }

    return true;
}

bool Session::emitLaunchWarning(QString text)
{
    if (!m_Preferences->configurationWarnings) {
        return false;
    }
    // Queue this launch warning to be displayed after validation
    m_LaunchWarnings.append(text);
    emit launchWarningsChanged();
    return true;
}

void Session::markMouseModeShortcutHintShown()
{
    m_Preferences->setMouseModeShortcutHintShown(true);
}

bool Session::validateLaunch(SDL_Window* testWindow)
{
    if (!m_Computer->isSupportedServerVersion) {
        emit displayLaunchError(tr("The version of GeForce Experience on %1 is not supported by this build of Moonlight. You must update Moonlight to stream from %1.").arg(m_Computer->name));
        return false;
    }

    if (StreamingPreferences::isAbsoluteMouseMode(m_Preferences->mouseMode) &&
        !m_App.isAppCollectorGame && !m_Preferences->mouseModeShortcutHintShown) {
        // The launch toast teaches the toggle shortcut once per installation;
        // after that, later sessions skip it and in-stream notices only name
        // the active mode. Only remember that the warning was queued here;
        // persistence waits for validation so a failed launch can still show
        // the first explanation once the problem is fixed.
        const auto shortcut = m_Shortcuts.text.value(Qt::Key_M);
        if (emitLaunchWarning(MouseModeStatus::mouseModeToast(true, shortcut)) &&
            !shortcut.isEmpty()) {
            m_MouseModeLaunchHintShown = true;
        }
    }

    if (!(m_SupportedVideoFormats & VIDEO_FORMAT_PYROWAVE) &&
        m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_FORCE_SOFTWARE) {
        emitLaunchWarning(tr("Your settings selection to force software decoding may cause poor streaming performance."));
    }

    if (m_SupportedVideoFormats & VIDEO_FORMAT_MASK_AV1) {
        if (m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport & SCM_MASK_AV1) == 0) {
            if (m_Preferences->legacyVideoCodecConfig() == StreamingPreferences::VCC_FORCE_AV1) {
                emitLaunchWarning(tr("Your host software or GPU doesn't support encoding AV1."));
            }

            // Moonlight-common-c will handle this case already, but we want
            // to set this explicitly here so we can do our hardware acceleration
            // check below.
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_AV1);
        }
        else {
            if (!m_Preferences->enableHdr && // HDR is checked below
                m_Preferences->videoDecoderSelection ==
                    StreamingPreferences::VDS_AUTO && // Force hardware decoding checked below
                m_Preferences->legacyVideoCodecConfig() !=
                    StreamingPreferences::VCC_AUTO && // Auto VCC is already checked in initialize()
                getDecoderAvailability(testWindow, m_Preferences->videoDecoderSelection,
                                       VIDEO_FORMAT_AV1_MAIN8, m_StreamConfig.width,
                                       m_StreamConfig.height,
                                       m_StreamConfig.fps) != DecoderAvailability::Hardware) {
                emitLaunchWarning(tr("Using software decoding due to your selection to force AV1 without GPU support. This may cause poor streaming performance."));
            }

            if (m_Preferences->legacyVideoCodecConfig() == StreamingPreferences::VCC_FORCE_AV1) {
                m_SupportedVideoFormats.removeByMask(~VIDEO_FORMAT_MASK_AV1);
            }
        }
    }

    if (m_SupportedVideoFormats & VIDEO_FORMAT_MASK_H265) {
        if (m_Computer->maxLumaPixelsHEVC == 0) {
            if (m_Preferences->legacyVideoCodecConfig() == StreamingPreferences::VCC_FORCE_HEVC) {
                emitLaunchWarning(tr("Your host PC doesn't support encoding HEVC."));
            }

            // Moonlight-common-c will handle this case already, but we want
            // to set this explicitly here so we can do our hardware acceleration
            // check below.
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_H265);
        }
        else {
            if (!m_Preferences->enableHdr && // HDR is checked below
                m_Preferences->videoDecoderSelection ==
                    StreamingPreferences::VDS_AUTO && // Force hardware decoding checked below
                m_Preferences->legacyVideoCodecConfig() !=
                    StreamingPreferences::VCC_AUTO && // Auto VCC is already checked in initialize()
                getDecoderAvailability(testWindow, m_Preferences->videoDecoderSelection,
                                       VIDEO_FORMAT_H265, m_StreamConfig.width,
                                       m_StreamConfig.height,
                                       m_StreamConfig.fps) != DecoderAvailability::Hardware) {
                emitLaunchWarning(tr("Using software decoding due to your selection to force HEVC without GPU support. This may cause poor streaming performance."));
            }

            if (m_Preferences->legacyVideoCodecConfig() == StreamingPreferences::VCC_FORCE_HEVC) {
                m_SupportedVideoFormats.removeByMask(~VIDEO_FORMAT_MASK_H265);
            }
        }
    }

    if (!(m_SupportedVideoFormats & ~VIDEO_FORMAT_MASK_H264) &&
            m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_AUTO &&
            getDecoderAvailability(testWindow,
                                   m_Preferences->videoDecoderSelection,
                                   VIDEO_FORMAT_H264,
                                   m_StreamConfig.width,
                                   m_StreamConfig.height,
                                   m_StreamConfig.fps) != DecoderAvailability::Hardware) {

        if (m_Preferences->legacyVideoCodecConfig() == StreamingPreferences::VCC_FORCE_H264) {
            emitLaunchWarning(tr("Using software decoding due to your selection to force H.264 without GPU support. This may cause poor streaming performance."));
        } else {
            if (m_Computer->maxLumaPixelsHEVC == 0 &&
                    getDecoderAvailability(testWindow,
                                           m_Preferences->videoDecoderSelection,
                                           VIDEO_FORMAT_H265,
                                           m_StreamConfig.width,
                                           m_StreamConfig.height,
                                           m_StreamConfig.fps) == DecoderAvailability::Hardware) {
                emitLaunchWarning(tr("Your host PC and client PC don't support the same video codecs. This may cause poor streaming performance."));
            }
            else {
                emitLaunchWarning(tr("Your client GPU doesn't support H.264 decoding. This may cause poor streaming performance."));
            }
        }
    }

    if (m_Preferences->enableHdr) {
        // Legacy server codec masks do not describe the independently
        // negotiated PyroWave HDR path. Still filter legacy fallback formats,
        // but do not report HDR as unavailable while PyroWave remains viable.
        const bool pyrowaveHdr = (m_SupportedVideoFormats & VIDEO_FORMAT_PYROWAVE) != 0;
        if (m_Preferences->legacyVideoCodecConfig() == StreamingPreferences::VCC_FORCE_H264) {
            emitLaunchWarning(tr("HDR is not supported using the H.264 codec."));
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_10BIT);
        } else if (!(m_SupportedVideoFormats & VIDEO_FORMAT_MASK_10BIT)) {
            if (!pyrowaveHdr) {
                emitLaunchWarning(tr("This PC's GPU doesn't support 10-bit HEVC or AV1 decoding "
                                     "for HDR streaming."));
            }
        }
        // Check that the server GPU supports HDR
        else if (m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport &
                                                                SCM_MASK_10BIT) == 0) {
            if (!pyrowaveHdr) {
                emitLaunchWarning(tr("Your host PC doesn't support HDR streaming."));
            }
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_10BIT);
        } else if (m_Preferences->legacyVideoCodecConfig() !=
                   StreamingPreferences::VCC_AUTO) { // Auto was already checked during init
            bool displayedHdrSoftwareDecodeWarning = false;

            // Check that the available HDR-capable codecs on the client and server are compatible
            if (m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport & SCM_AV1_MAIN10)) {
                auto da = getDecoderAvailability(testWindow,
                                                 m_Preferences->videoDecoderSelection,
                                                 VIDEO_FORMAT_AV1_MAIN10,
                                                 m_StreamConfig.width,
                                                 m_StreamConfig.height,
                                                 m_StreamConfig.fps);
                if (da == DecoderAvailability::None) {
                    emitLaunchWarning(tr("This PC's GPU doesn't support AV1 Main10 decoding for HDR streaming."));
                    m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_AV1_MAIN10);
                }
                else if (da == DecoderAvailability::Software &&
                           m_Preferences->videoDecoderSelection != StreamingPreferences::VDS_FORCE_SOFTWARE &&
                           !displayedHdrSoftwareDecodeWarning) {
                    emitLaunchWarning(tr("Using software decoding due to your selection to force HDR without GPU support. This may cause poor streaming performance."));
                    displayedHdrSoftwareDecodeWarning = true;
                }
            }
            if (m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport & SCM_HEVC_MAIN10)) {
                auto da = getDecoderAvailability(testWindow,
                                                 m_Preferences->videoDecoderSelection,
                                                 VIDEO_FORMAT_H265_MAIN10,
                                                 m_StreamConfig.width,
                                                 m_StreamConfig.height,
                                                 m_StreamConfig.fps);
                if (da == DecoderAvailability::None) {
                    emitLaunchWarning(tr("This PC's GPU doesn't support HEVC Main10 decoding for HDR streaming."));
                    m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_H265_MAIN10);
                }
                else if (da == DecoderAvailability::Software &&
                         m_Preferences->videoDecoderSelection != StreamingPreferences::VDS_FORCE_SOFTWARE &&
                         !displayedHdrSoftwareDecodeWarning) {
                    emitLaunchWarning(tr("Using software decoding due to your selection to force HDR without GPU support. This may cause poor streaming performance."));
                    displayedHdrSoftwareDecodeWarning = true;
                }
            }
        }

        // Check for compatibility between server and client codecs
        if ((m_SupportedVideoFormats & VIDEO_FORMAT_MASK_10BIT) && // Ignore this check if we already failed one above
            !(m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport) & VIDEO_FORMAT_MASK_10BIT)) {
            if (!pyrowaveHdr) {
                emitLaunchWarning(
                    tr("Your host PC and client PC don't support the same HDR video codecs."));
            }
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_10BIT);
        }
    }

    if (m_Preferences->enableYUV444) {
        if (!(m_Computer->serverCodecModeSupport & SCM_MASK_YUV444)) {
            emitLaunchWarning(tr("Your host PC doesn't support YUV 4:4:4 streaming."));
            m_SupportedVideoFormats.removeByMask(VIDEO_FORMAT_MASK_YUV444);
        }
        else {
            m_SupportedVideoFormats.removeByMask(~m_SupportedVideoFormats.maskByServerCodecModes(m_Computer->serverCodecModeSupport));

            if (!m_SupportedVideoFormats.isEmpty() &&
                !(m_SupportedVideoFormats.front() & VIDEO_FORMAT_MASK_YUV444)) {
                emitLaunchWarning(tr("Your host PC doesn't support YUV 4:4:4 streaming for selected video codec."));
            }
            else if (m_Preferences->videoDecoderSelection != StreamingPreferences::VDS_FORCE_SOFTWARE) {
                while (!m_SupportedVideoFormats.isEmpty() &&
                       (m_SupportedVideoFormats.front() & VIDEO_FORMAT_MASK_YUV444) &&
                       getDecoderAvailability(testWindow,
                                              m_Preferences->videoDecoderSelection,
                                              m_SupportedVideoFormats.front(),
                                              m_StreamConfig.width,
                                              m_StreamConfig.height,
                                              m_StreamConfig.fps) != DecoderAvailability::Hardware) {
                    if (m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_FORCE_HARDWARE) {
                        m_SupportedVideoFormats.removeFirst();
                    }
                    else {
                        emitLaunchWarning(tr("Using software decoding due to your selection to force YUV 4:4:4 without GPU support. This may cause poor streaming performance."));
                        break;
                    }
                }
                if (!m_SupportedVideoFormats.isEmpty() &&
                    !(m_SupportedVideoFormats.front() & VIDEO_FORMAT_MASK_YUV444)) {
                    emitLaunchWarning(tr("This PC's GPU doesn't support YUV 4:4:4 decoding for selected video codec."));
                }
            }
        }
    }

    if (m_StreamConfig.width >= 3840) {
        // Only allow 4K on GFE 3.x+
        if (m_Computer->gfeVersion.isEmpty() || m_Computer->gfeVersion.startsWith("2.")) {
            emitLaunchWarning(tr("GeForce Experience 3.0 or higher is required for 4K streaming."));

            m_StreamConfig.width = 1920;
            m_StreamConfig.height = 1080;
        }
    }

    // Test if audio works at the specified audio configuration
    bool audioTestPassed = testAudio(m_StreamConfig.audioConfiguration);

    // Gracefully degrade to stereo if surround sound doesn't work
    if (!audioTestPassed && CHANNEL_COUNT_FROM_AUDIO_CONFIGURATION(m_StreamConfig.audioConfiguration) > 2) {
        audioTestPassed = testAudio(AUDIO_CONFIGURATION_STEREO);
        if (audioTestPassed) {
            m_StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
            emitLaunchWarning(tr("Your selected surround sound setting is not supported by the current audio device."));
        }
    }

    // If nothing worked, warn the user that audio will not work
    if (!audioTestPassed) {
        emitLaunchWarning(tr("Failed to open audio device. Audio will be unavailable during this session."));
    }

    // Check for unmapped gamepads
    if (!SdlInputHandler::getUnmappedGamepads().isEmpty()) {
        emitLaunchWarning(tr("An attached gamepad has no mapping and won't be usable. Visit the Moonlight help to resolve this."));
    }

    // If we removed all codecs with the checks above, use H.264 as the codec of last resort.
    if (m_SupportedVideoFormats.empty()) {
        m_SupportedVideoFormats.append(VIDEO_FORMAT_H264);
    }

    // NVENC will fail to initialize when any dimension exceeds 4096 using:
    // - H.264 on all versions of NVENC
    // - HEVC prior to Pascal
    //
    // However, if we aren't using Nvidia hosting software, don't assume anything about
    // encoding capabilities by using HEVC Main 10 support. It will likely be wrong.
    if ((m_StreamConfig.width > 4096 || m_StreamConfig.height > 4096) && m_Computer->isNvidiaServerSoftware) {
        // Pascal added support for 8K HEVC encoding support. Maxwell 2 could encode HEVC but only up to 4K.
        // We can't directly identify Pascal, but we can look for HEVC Main10 which was added in the same generation.
        if (m_Computer->maxLumaPixelsHEVC == 0 || !(m_Computer->serverCodecModeSupport & SCM_HEVC_MAIN10)) {
            emit displayLaunchError(tr("Your host PC's GPU doesn't support streaming video resolutions over 4K."));
            return false;
        }
        else if ((m_SupportedVideoFormats & ~VIDEO_FORMAT_MASK_H264) == 0) {
            emit displayLaunchError(tr("Video resolutions over 4K are not supported by the H.264 codec."));
            return false;
        }
    }

    if (!(m_SupportedVideoFormats & VIDEO_FORMAT_PYROWAVE) &&
        m_Preferences->videoDecoderSelection == StreamingPreferences::VDS_FORCE_HARDWARE &&
        !(m_SupportedVideoFormats &
          VIDEO_FORMAT_MASK_10BIT) && // HDR was already checked for hardware decode support above
        getDecoderAvailability(testWindow, m_Preferences->videoDecoderSelection,
                               m_SupportedVideoFormats.front(), m_StreamConfig.width,
                               m_StreamConfig.height, m_StreamConfig.fps,
                               m_StreamConfig.hdrMode) != DecoderAvailability::Hardware) {
        if (m_Preferences->legacyVideoCodecConfig() == StreamingPreferences::VCC_AUTO) {
            emit displayLaunchError(tr("Your selection to force hardware decoding cannot be satisfied due to missing hardware decoding support on this PC's GPU."));
        } else {
            emit displayLaunchError(tr("Your codec selection and force hardware decoding setting are not compatible. This PC's GPU lacks support for decoding your chosen codec."));
        }

        // Fail the launch, because we won't manage to get a decoder for the actual stream
        return false;
    }

#ifdef HAVE_PHYSICAL_DS5_HAPTICS
    if (m_Preferences->dualSenseHapticsMode == StreamingPreferences::DSHM_PHYSICAL) {
        if (!DualSenseHapticsRenderer::isAvailable()) {
#ifdef Q_OS_WIN32
            emitLaunchWarning(tr(
                "Physical DualSense haptics was selected, but no DualSense was found yet, neither "
                "over USB nor over Bluetooth. Moonlight will keep checking during this stream."));
#else
            emitLaunchWarning(tr(
                "Physical DualSense haptics was selected, but no active USB DualSense four-channel "
                "audio endpoint was found yet. Moonlight will keep checking during this stream."));
#endif
        }
    }
#endif

    // The queued warnings are displayed by the stream segue right after
    // validation passes, so this is the point where the shortcut explanation
    // is guaranteed to be shown.
    if (m_MouseModeLaunchHintShown) {
        m_Preferences->setMouseModeShortcutHintShown(true);
    }

    return true;
}


class DeferredSessionCleanupTask : public QRunnable
{
public:
    DeferredSessionCleanupTask(Session* session) :
        m_Session(session) {}

private:
    virtual ~DeferredSessionCleanupTask() override
    {
        // Allow another session to start now that we're cleaned up
        Session::s_ActiveSession = nullptr;
        Session::s_ActiveSessionSemaphore.release();

        // Notify that the session is ready to be cleaned up
        emit m_Session->readyForDeletion();
    }

    void run() override
    {
        // Only quit the running app if our session terminated gracefully
        bool shouldQuit =
                !m_Session->m_UnexpectedTermination &&
                m_Session->m_Preferences->quitAppAfter;

        // Notify the UI
        if (shouldQuit) {
            emit m_Session->quitStarting();
        }
        else {
            emit m_Session->sessionFinished(m_Session->m_PortTestResults);
        }

        // The video decoder must already be destroyed, since it could
        // try to interact with APIs that can only be called between
        // LiStartConnection() and LiStopConnection().
        SDL_assert(m_Session->m_VideoDecoder == nullptr);

        // Finish cleanup of the connection state
        QMetaObject::invokeMethod(m_Session, &Session::stopMicrophone, Qt::BlockingQueuedConnection);
        if (m_Session->m_DualSenseHapticsRenderer != nullptr) {
            m_Session->m_DualSenseHapticsRenderer->setControllerTarget(-1);
        }
        LiStopConnection();
        stopControllerRumbleAtConnectionBoundary(nullptr);
        delete m_Session->m_DualSenseHapticsRenderer;
        m_Session->m_DualSenseHapticsRenderer = nullptr;

        // Perform a best-effort app quit
        if (shouldQuit) {
            NvHTTP http(m_Session->m_Computer);

            // Logging is already done inside NvHTTP
            try {
                http.quitApp();
            } catch (const GfeHttpResponseException&) {
            } catch (const QtNetworkReplyException&) {
            }

            // Session is finished now
            emit m_Session->sessionFinished(m_Session->m_PortTestResults);
        }

#ifdef HAVE_EASYTIER
        m_Session->m_DirectRoute.reset();
#endif
        // Exit the entire program if requested
        if (m_Session->m_ShouldExit) {
            QCoreApplication::instance()->quit();
        }
    }

    Session* m_Session;
};

void Session::getWindowDimensions(int& x, int& y,
                                  int& width, int& height)
{
    int displayIndex = 0;

    if (m_Window != nullptr) {
        displayIndex = SDL_GetWindowDisplayIndex(m_Window);
        SDL_assert(displayIndex >= 0);
    }
    // Create our window on the same display that Qt's UI
    // was being displayed on.
    else {
        Q_ASSERT(m_QtWindow != nullptr);
        if (m_QtWindow != nullptr) {
            QScreen* screen = m_QtWindow->screen();
            if (screen != nullptr) {
#ifdef Q_OS_WIN32
                QRect displayRect;
                const bool hasNativeDisplayRect =
                        qtWindowNativeMonitorBounds(m_QtWindow, displayRect);
                if (!hasNativeDisplayRect) {
                    displayRect = screen->geometry();
                }
#else
                QRect displayRect = screen->geometry();
#endif

                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Qt UI screen is at (%d,%d) %dx%d",
                            displayRect.x(), displayRect.y(),
                            displayRect.width(), displayRect.height());
                for (int i = 0; i < SDL_GetNumVideoDisplays(); i++) {
                    SDL_Rect displayBounds;

                    if (SDL_GetDisplayBounds(i, &displayBounds) == 0) {
#ifdef Q_OS_WIN32
                        const bool matchesDisplay = hasNativeDisplayRect
                                ? (displayBounds.x == displayRect.x() &&
                                   displayBounds.y == displayRect.y() &&
                                   displayBounds.w == displayRect.width() &&
                                   displayBounds.h == displayRect.height())
                                : (displayBounds.x == displayRect.x() &&
                                   displayBounds.y == displayRect.y());
#else
                        const bool matchesDisplay =
                                displayBounds.x == displayRect.x() &&
                                displayBounds.y == displayRect.y();
#endif
                        if (matchesDisplay) {
                            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                        "SDL found matching display %d",
                                        i);
                            displayIndex = i;
                            break;
                        }
                    }
                    else {
                        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                                    "SDL_GetDisplayBounds(%d) failed: %s",
                                    i, SDL_GetError());
                    }
                }
            }
            else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Qt window is not associated with a QScreen!");
            }
        }
    }

    // Get the usable display bounds
    SDL_Rect usableBounds;
    if (SDL_GetDisplayUsableBounds(displayIndex, &usableBounds) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_GetDisplayUsableBounds() failed: %s",
                     SDL_GetError());
        SDL_zero(usableBounds);
    }

    // Use the usable display bounds if they are valid
    //
    // 上游给两个方向都留了 5% 的窗口边框余量（moonlight-qt#2103：串流分辨率
    // 等于显示器分辨率且任务栏自动隐藏时，窗口铺满整个屏幕，标题栏被顶到屏幕外，
    // 看起来和全屏没有区别）。但窗口边框只占高度：宽度等于可用区域时，两侧透明
    // 的拖拽边框落在屏幕外，客户区仍然完整可见，标题栏也不受影响。所以余量只需
    // 留给高度，宽度允许用满可用区域；否则 2560x1080 的串流在 2560 宽的屏幕上
    // 会被无谓地缩到 80%（#347）。
    //
    // hasDisplayUsableBounds() 是平台级判断：任一显示器的可用区域与整个显示器
    // 不同，就说明后端会上报保留区域（Wayland 不上报）。它不按显示器判断，目标
    // 显示器没有保留区域时可用区域就是整个显示器，精确匹配同样成立，不该因为它
    // 没有任务栏而缩到 80%。
    bool exactFit = false;
    if (usableBounds.w != 0 && WMUtils::hasDisplayUsableBounds() &&
        m_StreamConfig.width <= usableBounds.w &&
        m_StreamConfig.height <= ((int)(usableBounds.h * 0.95f))) {
        // We fit pixel-perfect in the usable area and the title bar stays on
        // screen, so don't scale at all
        exactFit = true;
        width = m_StreamConfig.width;
        height = m_StreamConfig.height;
    } else if (usableBounds.w != 0 || SDL_GetDisplayBounds(displayIndex, &usableBounds) == 0) {
        // Otherwise, use 80% of usable bounds and preserve aspect ratio
        SDL_Rect src, dst;
        src.x = src.y = dst.x = dst.y = 0;
        src.w = m_StreamConfig.width;
        src.h = m_StreamConfig.height;

        dst.w = ((int)(usableBounds.w * 0.80f)) & ~0x1; // even width
        dst.h = ((int)(usableBounds.h * 0.80f)) & ~0x1; // even height

        StreamUtils::scaleSourceToDestinationSurface(&src, &dst);

        // Only scale the size down, never up
        if (m_StreamConfig.width >= dst.w || m_StreamConfig.height >= dst.h) {
            width = dst.w;
            height = dst.h;
        } else {
            width = m_StreamConfig.width;
            height = m_StreamConfig.height;
        }
    } else {
        // Oh well, hope for the best
        width = m_StreamConfig.width;
        height = m_StreamConfig.height;
    }

    if (exactFit) {
        // 窗口宽度可以用满可用区域，若仍按整个显示器居中，单侧的保留区域
        // （dock、侧边面板）会被盖住一截，所以精确匹配时在可用区域内居中。
        x = usableBounds.x + (usableBounds.w - width) / 2;
        y = usableBounds.y + (usableBounds.h - height) / 2;
    } else {
        x = y = SDL_WINDOWPOS_CENTERED_DISPLAY(displayIndex);
    }
}

void Session::updateOptimalWindowDisplayMode()
{
    // Qt owns output selection and shell state for an imported Wayland
    // surface. SDL cannot observe wl_surface output enter/leave events for a
    // surface owned by another toolkit, and modes are compositor-managed.
    if (m_WaylandStreamWindow != nullptr) {
        return;
    }

    SDL_DisplayMode desktopMode, bestMode, mode;
    int displayIndex = SDL_GetWindowDisplayIndex(m_Window);

    // Try the current display mode first. On macOS, this will be the normal
    // scaled desktop resolution setting.
    if (SDL_GetDesktopDisplayMode(displayIndex, &desktopMode) == 0) {
        // If this doesn't fit the selected resolution, use the native
        // resolution of the panel (unscaled).
        if (desktopMode.w < m_ActiveVideoWidth || desktopMode.h < m_ActiveVideoHeight) {
            SDL_Rect safeArea;
            if (!StreamUtils::getNativeDesktopMode(displayIndex, &desktopMode, &safeArea)) {
                return;
            }
        }
    }
    else {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "SDL_GetDesktopDisplayMode() failed: %s",
                    SDL_GetError());
        return;
    }

    // On devices with slow GPUs, we will try to match the display mode
    // to the video stream to offload the scaling work to the display.
    //
    // We also try to match the video resolution if we're using KMSDRM,
    // because scaling on the display is generally higher quality than
    // scaling performed by drmModeSetPlane().
    bool matchVideo;
    if (!Utils::getEnvironmentVariableOverride("MATCH_DISPLAY_MODE_TO_VIDEO", &matchVideo)) {
        matchVideo = WMUtils::isGpuSlow() || QString(SDL_GetCurrentVideoDriver()) == "KMSDRM";
    }

    bestMode = desktopMode;
    bestMode.refresh_rate = 0;
    if (!matchVideo) {
        // Start with the native desktop resolution and try to find
        // the highest refresh rate that our stream FPS evenly divides.
        int numDisplayModes = SDL_GetNumDisplayModes(displayIndex);
        for (int i = 0; i < numDisplayModes; i++) {
            if (SDL_GetDisplayMode(displayIndex, i, &mode) == 0) {
                if (mode.w == desktopMode.w && mode.h == desktopMode.h &&
                    mode.refresh_rate % m_StreamConfig.fps == 0) {
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                "Found display mode with desktop resolution: %dx%dx%d",
                                mode.w, mode.h, mode.refresh_rate);
                    if (mode.refresh_rate > bestMode.refresh_rate) {
                        bestMode = mode;
                    }
                }
            }
        }
    }

    // If we didn't find a mode that matched the current resolution and
    // had a high enough refresh rate, start looking for lower resolution
    // modes that can meet the required refresh rate and minimum video
    // resolution. We will also try to pick a display mode that matches
    // aspect ratio closest to the video stream.
    if (bestMode.refresh_rate == 0) {
        float bestModeAspectRatio = 0;
        float videoAspectRatio = (float)m_ActiveVideoWidth / (float)m_ActiveVideoHeight;
        int numDisplayModes = SDL_GetNumDisplayModes(displayIndex);
        for (int i = 0; i < numDisplayModes; i++) {
            if (SDL_GetDisplayMode(displayIndex, i, &mode) == 0) {
                float modeAspectRatio = (float)mode.w / (float)mode.h;
                if (mode.w >= m_ActiveVideoWidth && mode.h >= m_ActiveVideoHeight &&
                        mode.refresh_rate % m_StreamConfig.fps == 0) {
                    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                "Found display mode with video resolution: %dx%dx%d",
                                mode.w, mode.h, mode.refresh_rate);
                    if (mode.refresh_rate >= bestMode.refresh_rate &&
                            (bestModeAspectRatio == 0 || fabs(videoAspectRatio - modeAspectRatio) <= fabs(videoAspectRatio - bestModeAspectRatio))) {
                        bestMode = mode;
                        bestModeAspectRatio = modeAspectRatio;
                    }
                }
            }
        }
    }

    if (bestMode.refresh_rate == 0) {
        // We may find no match if the user has moved a 120 FPS
        // stream onto a 60 Hz monitor (since no refresh rate can
        // divide our FPS setting). We'll stick to the default in
        // this case.
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "No matching display mode found; using desktop mode");
        bestMode = desktopMode;
    }

    if ((SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN) {
        // Only print when the window is actually in full-screen exclusive mode,
        // otherwise we're not actually using the mode we've set here
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Chosen best display mode: %dx%dx%d",
                    bestMode.w, bestMode.h, bestMode.refresh_rate);
    }

    SDL_SetWindowDisplayMode(m_Window, &bestMode);
}

void Session::toggleFullscreen()
{
    bool fullScreen = !isStreamingWindowFullscreen();

#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN)
    // Destroy the video decoder before toggling full-screen because D3D9 can try
    // to put the window back into full-screen before we've managed to destroy
    // the renderer. This leads to excessive flickering and can cause the window
    // decorations to get messed up as SDL and D3D9 fight over the window style.
    //
    // On Apple Silicon Macs, the AVSampleBufferDisplayLayer may cause WindowServer
    // to deadlock when transitioning out of fullscreen. Destroy the decoder before
    // exiting fullscreen as a workaround. See issue #973.
    SDL_LockMutex(m_DecoderLock);
    delete m_VideoDecoder;
    m_VideoDecoder = nullptr;
    SDL_UnlockMutex(m_DecoderLock);

    // Fake that the renderer died to ensure it's re-created even if the window
    // size doesn't change when entering or leaving full-screen mode.
    SDL_Event event;
    event.type = SDL_RENDER_DEVICE_RESET;
    SDL_PushEvent(&event);
#endif

    // Qt owns the native Wayland toplevel, so only Qt may change its shell state.
    if (m_WaylandStreamWindow != nullptr) {
        if (fullScreen) {
            m_WaylandStreamWindow->showFullScreen();
        } else {
            m_WaylandStreamWindow->showNormal();
        }
        processQtOverlayEvents();
    } else {
        setSdlWindowFullscreen(fullScreen);
    }

#ifdef Q_OS_DARWIN
    // SDL on macOS has a bug that causes the window size to be reset to crazy
    // large dimensions when exiting out of true fullscreen mode. We can work
    // around the issue by manually resetting the position and size here.
    if (!fullScreen && m_FullScreenFlag == SDL_WINDOW_FULLSCREEN) {
        int x, y, width, height;
        getWindowDimensions(x, y, width, height);
        SDL_SetWindowSize(m_Window, width, height);
        SDL_SetWindowPosition(m_Window, x, y);
    }
#endif

    // Input handler might need to start/stop keyboard grab after changing modes
    m_InputHandler->updateKeyboardGrabState();

    // Input handler might need stop/stop mouse grab after changing modes
    m_InputHandler->updatePointerRegionLock();
}

bool Session::setSdlWindowFullscreen(bool fullscreen)
{
#ifdef Q_OS_DARWIN
    if (m_MacNotchSpace) {
        const bool wasActive = m_MacNotchSpace->isActive();
        m_MacNotchSpace.reset();
        if (!fullscreen && wasActive) {
            return true;
        }
    }
    if (fullscreen && m_Preferences->windowMode == StreamingPreferences::WM_FULLSCREEN_DESKTOP &&
        m_FullScreenFlag == SDL_WINDOW_FULLSCREEN_DESKTOP &&
        SDL_GetHintBoolean(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, SDL_TRUE)) {
        m_MacNotchSpace = MacNotchSpace::enter(m_Window, m_BaseStreamResolution.width(),
                                               m_BaseStreamResolution.height());
        if (m_MacNotchSpace) {
            m_MacNotchSpace->setOverlayWindows(m_MenuButton, m_MenuPanel, m_Toast, m_PerfStatsBar);
            return true;
        }
    }
#endif
    if (SDL_SetWindowFullscreen(m_Window, fullscreen ? m_FullScreenFlag : 0) != 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "SDL_SetWindowFullscreen() failed: %s",
                    SDL_GetError());
        return false;
    }
    if (fullscreen) {
        SDL_RaiseWindow(m_Window);
    }
    return true;
}

bool Session::isStreamingWindowFullscreen() const
{
#ifdef Q_OS_DARWIN
    if (m_MacNotchSpace && m_MacNotchSpace->isActive()) {
        return true;
    }
#endif
    if (m_WaylandStreamWindow != nullptr) {
        return m_WaylandStreamWindow->windowStates().testFlag(Qt::WindowFullScreen);
    }
    return m_Window != nullptr && (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN) != 0;
}

bool Session::usesQtWaylandStreamWindow() const
{
    return m_WaylandStreamWindow != nullptr;
}

void Session::minimizeStreamingWindow()
{
    // The detached button is a separate topmost window. Hide it before the
    // asynchronous minimize/focus notifications arrive.
    if (m_MenuButton) {
        m_MenuButton->hideButton();
    }
#ifdef Q_OS_DARWIN
    // A full-screen Space belongs to the carrier. Remove it before minimizing its SDL child.
    m_MacNotchSpace.reset();
#endif
    if (m_WaylandStreamWindow != nullptr) {
        m_WaylandStreamWindow->showMinimized();
        processQtOverlayEvents();
    } else if (m_Window != nullptr) {
        SDL_MinimizeWindow(m_Window);
    }
}

// ---- Qt-based overlay menu methods ----

QRect Session::qtOverlayParentGeometry() const
{
    if (m_WaylandStreamWindow != nullptr) {
        return QRect(QPoint(), m_WaylandStreamWindow->size());
    }
    return qtOverlayGeometryForSdlWindow(m_Window);
}

QRect Session::qtOverlayButtonBounds() const
{
    const QRect window = qtOverlayParentGeometry();
    if (!window.isValid() || !m_InputHandler || !isStreamingWindowFullscreen()) {
        return window;
    }

    // In fullscreen the absolute pointer can be confined to the video, while
    // the Qt window also includes the letterbox or pillarbox bars.
    const SDL_Rect video = m_InputHandler->getVideoRegion(window.width(), window.height());
    return QRect(window.x() + video.x, window.y() + video.y, video.w, video.h);
}

QPoint Session::qtOverlayPositionForSdlPoint(int x, int y) const
{
    const QRect parentRect = qtOverlayParentGeometry();
    if (!parentRect.isValid() || m_Window == nullptr) {
        return QCursor::pos();
    }

    if (!m_WaylandStreamWindow) {
        int w, h;
        SDL_GetWindowSize(m_Window, &w, &h);
        return OverlayButtonPlacement::mapWindowPoint(QPoint(x, y), QSize(w, h), parentRect);
    }
    return parentRect.topLeft() + QPoint(x, y);
}

#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
void Session::syncWaylandSdlWindowState()
{
    if (m_WaylandStreamWindow == nullptr || m_Window == nullptr) {
        return;
    }

    const QSize logicalSize = m_WaylandStreamWindow->size();
    const qreal scale = m_WaylandStreamWindow->devicePixelRatio();
    const WaylandWindowMetrics::Size calculatedPixelSize =
        WaylandWindowMetrics::pixelSize({ logicalSize.width(), logicalSize.height() }, scale);
    const QSize pixelSize(calculatedPixelSize.width, calculatedPixelSize.height);

    int sdlWidth = 0;
    int sdlHeight = 0;
    SDL_GetWindowSize(m_Window, &sdlWidth, &sdlHeight);
    if (pixelSize != QSize(sdlWidth, sdlHeight)) {
        // The imported Qt surface owns scaling. SDL is deliberately not marked
        // high-DPI-aware, so its external-surface size is expressed in pixels.
        SDL_SetWindowSize(m_Window, pixelSize.width(), pixelSize.height());
        SDL_GetWindowSize(m_Window, &sdlWidth, &sdlHeight);
    }

    // wl_pointer coordinates use Qt's logical surface size. SDL touch events
    // are normalized against the imported SDL window's physical extent, so
    // retain both sizes to reconstruct the Wayland surface coordinate.
    if (m_InputHandler != nullptr) {
        m_InputHandler->setWaylandWindowCoordinateMetrics(
            { { logicalSize.width(), logicalSize.height() }, { sdlWidth, sdlHeight } });
    }

    const Qt::WindowStates states = m_WaylandStreamWindow->windowStates();
    const bool visible = m_WaylandStreamWindow->isVisible() && !isStreamingWindowMinimized();
    QScreen* screen = m_WaylandStreamWindow->screen();
    const qreal refreshRate = screen != nullptr ? screen->refreshRate() : 0.0;
    const bool outputChanged =
        m_WaylandWindowSnapshot.valid &&
        (screen != m_WaylandWindowSnapshot.screen ||
         !qFuzzyCompare(scale + 1.0, m_WaylandWindowSnapshot.devicePixelRatio + 1.0) ||
         !qFuzzyCompare(refreshRate + 1.0, m_WaylandWindowSnapshot.refreshRate + 1.0));
    const bool qtStateChanged = logicalSize != m_WaylandWindowSnapshot.size ||
                                states != m_WaylandWindowSnapshot.states ||
                                visible != m_WaylandWindowSnapshot.visible || outputChanged;
    m_WaylandWindowSnapshot.size = logicalSize;
    m_WaylandWindowSnapshot.states = states;
    m_WaylandWindowSnapshot.visible = visible;
    m_WaylandWindowSnapshot.screen = screen;
    m_WaylandWindowSnapshot.devicePixelRatio = scale;
    m_WaylandWindowSnapshot.refreshRate = refreshRate;
    m_WaylandWindowSnapshot.valid = true;

    if (qtStateChanged) {
        syncQtOverlayWindowsWithSdlWindowState();
        if (m_InputHandler != nullptr) {
            m_InputHandler->refreshRemoteCursorScale();
            m_InputHandler->updateKeyboardGrabState();
            m_InputHandler->updatePointerRegionLock();
        }
    }

    if (outputChanged && m_VideoDecoder != nullptr) {
        SDL_Event resetEvent = {};
        resetEvent.type = SDL_RENDER_DEVICE_RESET;
        if (SDL_PushEvent(&resetEvent) < 0) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Failed to queue renderer reset for Wayland output change: %s",
                        SDL_GetError());
        }
    }
}
#endif

void Session::showQtOverlayMenu(std::optional<QPoint> pointerGlobalPosition,
                                bool closeWhenPointerOutside)
{
    if (!m_MenuPanel || m_MenuPanel->isMenuVisible() || m_MenuPanel->isClosing()) return;
    if (!isStreamingWindowVisible()) return;

    // Wait for decoder initialization on Wayland.
    if (m_WaylandStreamWindow != nullptr && m_VideoDecoder == nullptr) {
        return;
    }

    // Check if overlay menu is disabled before releasing mouse capture
    if (m_Preferences->overlayMenuPosition == StreamingPreferences::OMP_DISABLED) {
        return; // Do not show
    }

    const QRect parentRect = qtOverlayParentGeometry();
    if (!parentRect.isValid()) {
        return;
    }

    // Save capture state and release mouse
    m_WasCapturedBeforeMenu = m_InputHandler->isCaptureActive();
    if (m_WasCapturedBeforeMenu) {
        m_InputHandler->setCaptureActive(false);
    }

    // Flush stale mouse motion events from relative mode
    SDL_FlushEvent(SDL_MOUSEMOTION);

    // Rebuild for the current gamepad set before applying dynamic menu state.
    GamepadUiStyle gamepadUiStyle = m_InputHandler->getGamepadUiStyle();
    m_MenuPanel->setGamepadHints(m_InputHandler->hasConnectedGamepads(), gamepadUiStyle,
                                 m_Preferences->swapFaceButtons,
                                 m_InputHandler->getGamepadQuitEnabled()
                                     ? SdlInputHandler::gamepadQuitComboText(
                                           gamepadUiStyle, m_InputHandler->getGamepadQuitCombo(),
                                           m_Preferences->swapFaceButtons)
                                     : QString());

    if (m_Preferences->usbForwardingEnabled &&
        m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Opening &&
        m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Open &&
        m_RemoteUsbState != OverlayMenuPanel::RemoteUsbState::Stopping) {
        enumerateRemoteUsb();
    }

    // Update dynamic state before showing
    m_MenuPanel->updateMicrophoneState(m_MicStream != nullptr);
    const int currentBitrate = m_AbrCurrentBitrateKbps->load();
    m_MenuPanel->updateBitrateState(currentBitrate > 0 ? currentBitrate : negotiatedBitrateKbps());
    m_MenuPanel->updateGamepadMouseState(m_InputHandler->isMouseEmulationActive());
    m_MenuPanel->updateMenuPositionState(
            menuPlacementActionForPreference(m_Preferences->overlayMenuPosition));
    updateFileMappingMenuState();
    updateRemoteUsbMenuState();
    updateMouseMenuState();

    // Show menu based on user preference
    switch (m_Preferences->overlayMenuPosition) {
    case StreamingPreferences::OMP_LEFT_EDGE:
        m_MenuPanel->showAtLeftEdge(parentRect.x(), parentRect.y(),
                                    parentRect.width(), parentRect.height(),
                                    pointerGlobalPosition,
                                    closeWhenPointerOutside);
        break;
    case StreamingPreferences::OMP_TOP_EDGE:
        m_MenuPanel->showAtTopEdge(parentRect.x(), parentRect.y(),
                                   parentRect.width(), parentRect.height(),
                                   pointerGlobalPosition,
                                   closeWhenPointerOutside);
        break;
    case StreamingPreferences::OMP_BUTTON:
    {
        // Open next to the current button position, including after the user drags it.
        const QPoint menuPosition = pointerGlobalPosition.value_or(
                m_MenuButton ? m_MenuButton->geometry().center() : QCursor::pos());
        m_MenuPanel->showAtCursor(parentRect.x(), parentRect.y(),
                                  parentRect.width(), parentRect.height(),
                                  menuPosition,
                                  closeWhenPointerOutside && pointerGlobalPosition.has_value());
        // Hide button while menu is visible
        if (m_MenuButton) {
            m_MenuButton->hideButton();
        }
        break;
    }
    case StreamingPreferences::OMP_RIGHT_EDGE:
    default:
        m_MenuPanel->showAtRightEdge(parentRect.x(), parentRect.y(),
                                     parentRect.width(), parentRect.height(),
                                     pointerGlobalPosition,
                                     closeWhenPointerOutside);
        break;
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Qt overlay menu shown at (%d,%d) %dx%d",
                parentRect.x(), parentRect.y(), parentRect.width(), parentRect.height());
}

void Session::updateMouseMenuState()
{
    // Opening the menu releases capture temporarily. Show the lock that will
    // apply when control returns to the stream, not the current SDL grab.
    const auto mode = m_InputHandler->getMouseMode();
    m_MenuPanel->updateMouseState(StreamingPreferences::isAbsoluteMouseMode(mode),
                                  mode == StreamingPreferences::MM_ABSOLUTE_LOCAL,
                                  supportsSunshineCursorShortcut(), m_WasCapturedBeforeMenu,
                                  m_InputHandler->isPointerRegionLockEnabled(),
                                  ShortcutText::streamingForwarded(Qt::Key_N));
}

void Session::hideQtOverlayMenu()
{
    if (!m_MenuPanel || !m_MenuPanel->isMenuVisible()) return;
    m_MenuPanel->closeMenu();
    // Note: close callback handles mouse capture restore
}

void Session::toggleQtOverlayMenu()
{
    if (!m_MenuPanel) return;

    if (m_MenuPanel->isMenuVisible()) {
        hideQtOverlayMenu();
    } else {
        showQtOverlayMenu();
    }
}

bool Session::isStreamingWindowVisible() const
{
    if (m_WaylandStreamWindow != nullptr) {
        return m_WaylandStreamWindow->isVisible() && !isStreamingWindowMinimized();
    }

    if (m_Window == nullptr) {
        return false;
    }

    Uint32 windowFlags = SDL_GetWindowFlags(m_Window);
    if (!(windowFlags & SDL_WINDOW_SHOWN) ||
        (windowFlags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))) {
        return false;
    }
#ifdef Q_OS_WIN32
    // A menu-close callback can run before SDL has consumed the native
    // minimize event. Do not show the overlay again during that interval.
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(m_Window, &info) && info.subsystem == SDL_SYSWM_WINDOWS) {
        return IsWindowVisible(info.info.win.window) && !IsIconic(info.info.win.window);
    }
#endif
    return true;
}

bool Session::isStreamingWindowFocused() const
{
    if (m_WaylandStreamWindow != nullptr) {
        return m_WaylandStreamWindow->isActive();
    }

    return m_Window != nullptr && (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

bool Session::isStreamingWindowMinimized() const
{
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
    if (m_WaylandStreamWindow != nullptr) {
        return WaylandQtSdlBridge::isStreamWindowMinimized(m_WaylandStreamWindow);
    }
#endif
    return m_Window != nullptr && (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED) != 0;
}

void Session::syncQtOverlayWindowsWithSdlWindowState()
{
    // Detached overlay windows use WindowStaysOnTopHint so they can sit above
    // the SDL stream window. Hide them while another application owns input
    // focus; otherwise the button would remain visible above that application
    // even though the stream window itself is covered.
    if (!isStreamingWindowVisible() || !isStreamingWindowFocused()) {
        if (m_MenuPanel && m_MenuPanel->isMenuVisible()) {
            m_MenuPanel->closeMenu();
        }
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
        if (m_StylusReplayTest) {
            // This also cancels a deferred request that has not become visible yet.
            m_StylusReplayTest->closePanel();
        }
#endif
        if (m_MenuButton) {
            m_MenuButton->hideButton();
        }
        if (m_Toast) {
            m_Toast->dismissImmediately();
        }
        updatePerfStatsBarGeometry();
        return;
    }

    // 统计条跟随窗口可见性与焦点；几何取视频内容区域。
    updatePerfStatsBarGeometry();

    if (!m_MenuButton) {
        return;
    }

    if (!m_VideoDecoder || m_Preferences->overlayMenuPosition != StreamingPreferences::OMP_BUTTON ||
        (m_MenuPanel && (m_MenuPanel->isMenuVisible() || m_MenuPanel->isClosing()))) {
        m_MenuButton->hideButton();
        return;
    }

    const QRect parentRect = qtOverlayButtonBounds();
    if (parentRect.isValid()) {
        m_MenuButton->showButton(parentRect.x(), parentRect.y(),
                                 parentRect.width(), parentRect.height());
    }
}

void Session::dispatchQtMenuAction(OverlayMenuPanel::MenuAction action)
{
    // Reconnect pumps Qt events while the control stream is being replaced.
    // Avoid sending mouse actions or replacing the reconnect notification.
    if ((m_ConnectionInterrupted || isReconnecting()) &&
        (action == OverlayMenuPanel::MenuAction::ToggleMouseMode ||
         action == OverlayMenuPanel::MenuAction::ToggleCursorHide ||
         action == OverlayMenuPanel::MenuAction::ToggleHostCursor ||
         action == OverlayMenuPanel::MenuAction::UngrabInput)) {
        return;
    }
    if (const auto placement = menuPlacementForAction(action)) {
        m_Preferences->setOverlayMenuPosition(*placement);
        m_Preferences->save();
        return;
    }

    // Map OverlayMenuPanel::MenuAction to SdlInputHandler::KeyCombo
    SdlInputHandler::KeyCombo combo;
    switch (action) {
    case OverlayMenuPanel::MenuAction::Quit:
        combo = SdlInputHandler::KeyComboQuit;
        break;
    case OverlayMenuPanel::MenuAction::QuitAndExit:
        combo = SdlInputHandler::KeyComboQuitAndExit;
        break;
    case OverlayMenuPanel::MenuAction::ToggleFullScreen:
        combo = SdlInputHandler::KeyComboToggleFullScreen;
        // Defer capture restore until after fullscreen toggle completes
        m_DeferCaptureRestore = true;
        break;
    case OverlayMenuPanel::MenuAction::ToggleStatsOverlay:
        combo = SdlInputHandler::KeyComboToggleStatsOverlay;
        break;
    case OverlayMenuPanel::MenuAction::ToggleStatsCompact:
        // 精简模式即时生效并落盘；菜单条目状态跟随刷新。
        m_Preferences->perfStatsCompact = !m_Preferences->perfStatsCompact;
        m_Preferences->savePerfStatsCompact();
        if (m_MenuPanel) {
            m_MenuPanel->updateStatsCompactState(m_Preferences->perfStatsCompact);
        }
        applyPerfStatsPreferences();
        return;
    case OverlayMenuPanel::MenuAction::ToggleMouseMode:
        combo = SdlInputHandler::KeyComboToggleMouseMode;
        break;
    case OverlayMenuPanel::MenuAction::ToggleCursorHide:
        combo = SdlInputHandler::KeyComboToggleCursorHide;
        break;
    case OverlayMenuPanel::MenuAction::ToggleHostCursor:
        m_InputHandler->requestHostCursorToggle();
        return;
    case OverlayMenuPanel::MenuAction::ToggleMinimize:
        combo = SdlInputHandler::KeyComboToggleMinimize;
        break;
    case OverlayMenuPanel::MenuAction::UngrabInput:
        // Opening the menu has already released capture. Keep it released
        // when the user explicitly selects Ungrab, rather than recapturing
        // it when the menu's close animation finishes.
        if (m_MenuPanel && m_MenuPanel->isClosing() && m_WasCapturedBeforeMenu) {
            m_WasCapturedBeforeMenu = false;
            m_InputHandler->raiseAllKeys();
            showStreamingToast(QCoreApplication::translate(
                "MouseModeStatus", "Mouse released. Click the stream to resume control."));
            return;
        }
        combo = SdlInputHandler::KeyComboUngrabInput;
        break;
    case OverlayMenuPanel::MenuAction::PasteText:
        combo = SdlInputHandler::KeyComboPasteText;
        break;
    case OverlayMenuPanel::MenuAction::TogglePointerRegionLock:
        combo = SdlInputHandler::KeyComboTogglePointerRegionLock;
        break;

    case OverlayMenuPanel::MenuAction::ShowHostFiles:
        appendFileMappingDiagnostic(
                QStringLiteral("overlay.click_host_files"),
                QStringLiteral("state=%1 detail=%2 mount_path=%3")
                        .arg(fileMappingStateName(m_FileMappingState),
                             m_FileMappingDetail,
                             m_FileMappingMountPath),
                m_Computer ? m_Computer->uuid : QString(),
                m_FileMappingSessionId);
        if (m_FileMappingState == OverlayMenuPanel::FileMappingState::Checking ||
            m_FileMappingState == OverlayMenuPanel::FileMappingState::Unknown) {
            showStreamingToast(tr("Checking host file sharing..."), 2000);
        }
        else if (m_FileMappingState == OverlayMenuPanel::FileMappingState::Mounting) {
            showStreamingToast(tr("Preparing host files..."), 2000);
        }
        else if (m_FileMappingState == OverlayMenuPanel::FileMappingState::Open &&
                 !m_FileMappingMountPath.isEmpty()) {
            openFileMappingMountPath();
            showStreamingToast(tr("Opening host files..."), 2000);
        }
        else if (m_FileMappingState == OverlayMenuPanel::FileMappingState::Available) {
            startFileMappingMount();
        }
        else if (m_FileMappingState == OverlayMenuPanel::FileMappingState::Error ||
                 m_FileMappingState == OverlayMenuPanel::FileMappingState::Unavailable) {
            showStreamingToast(m_FileMappingToast.isEmpty()
                               ? tr("Host file sharing is not available. Retrying...")
                               : m_FileMappingToast + tr(" Retrying..."),
                               4500);
            startFileMappingUxProbe();
        }
        else {
            showStreamingToast(tr("Host file sharing is not available."), 3000);
        }
        return;

    // --- Microphone toggle ---
    // Deferred: toggle mic outside processEvents() to avoid QAudioSource heap corruption
    case OverlayMenuPanel::MenuAction::ToggleMicrophone:
        m_PendingMicToggle = true;
        return;

    // --- Gamepad mouse emulation toggle ---
    // Immediately activates/deactivates mouse emulation on the connected gamepad
    case OverlayMenuPanel::MenuAction::ToggleGamepadMouse:
    {
        if (m_InputHandler) {
            bool nowActive = m_InputHandler->toggleGamepadMouseEmulation();
            if (m_MenuPanel) {
                m_MenuPanel->updateGamepadMouseState(nowActive);
            }
        }
        return;
    }

    // --- Bitrate ---
    // Adjustments from the overlay menu (scrubber row + presets) arrive via
    // the panel's bitrate change callback; nothing to dispatch here.

#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
    case OverlayMenuPanel::MenuAction::OpenStylusReplayPanel:
        // Developer-only integration boundary: transfer capture ownership,
        // then delegate all test UI and replay behavior to StylusReplayTest.
        m_WasCapturedBeforeStylusReplayPanel =
                m_WasCapturedBeforeStylusReplayPanel || m_WasCapturedBeforeMenu;
        m_WasCapturedBeforeMenu = false;
        if (m_StylusReplayTest) {
            const QRect parentRect = qtOverlayParentGeometry();
            if (parentRect.isValid()) {
                m_StylusReplayTest->requestShow(parentRect);
            }
            else {
                restoreCaptureAfterStylusReplayPanel();
            }
        }
        else {
            restoreCaptureAfterStylusReplayPanel();
        }
        return;
#endif

    default:
        return;
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Qt overlay menu action: %d", (int)action);
    m_InputHandler->performSpecialKeyCombo(combo);
    if (combo == SdlInputHandler::KeyComboTogglePointerRegionLock && m_MenuPanel &&
        m_MenuPanel->isMenuVisible())
        updateMouseMenuState();

    // Restore mouse capture after window-state-changing actions complete
    if (m_DeferCaptureRestore) {
        m_DeferCaptureRestore = false;
        if (m_WasCapturedBeforeMenu) {
            // Allow the window to settle after fullscreen/minimize toggle
            SDL_Delay(100);
            SDL_FlushEvent(SDL_MOUSEMOTION);

            // Recapture via the proper input handler path, which handles
            // pointer region lock, keyboard grab, and relative mouse mode
            m_InputHandler->setCaptureActive(true);
            m_WasCapturedBeforeMenu = false;

            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Deferred capture restore completed after window state change");
        }
    }
}

#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
void Session::restoreCaptureAfterStylusReplayPanel()
{
    if (!m_WasCapturedBeforeStylusReplayPanel) {
        return;
    }

    m_WasCapturedBeforeStylusReplayPanel = false;
    if (m_MenuPanel && (m_MenuPanel->isMenuVisible() || m_MenuPanel->isClosing())) {
        // Let the overlay menu restore capture when it closes instead of
        // recapturing input underneath a visible menu.
        m_WasCapturedBeforeMenu = true;
        return;
    }

    if (isStreamingWindowVisible()) {
        SDL_RaiseWindow(m_Window);
        SDL_FlushEvent(SDL_MOUSEMOTION);
        m_InputHandler->setCaptureActive(true);
    }
}

#endif

void Session::showStreamingToast(const QString& message, int durationMs)
{
    if (!m_Toast) {
        m_PendingStreamingToasts.append({ message, durationMs });
        return;
    }

    const QRect parentRect = qtOverlayParentGeometry();
    if (!parentRect.isValid()) {
        return;
    }
    m_Toast->showToast(parentRect.x(), parentRect.y(),
                       parentRect.width(), parentRect.height(),
                       message, durationMs);
}

bool Session::isPerfStatsBarEnabled() const
{
    return m_PerfStatsBarEnabled.load(std::memory_order_relaxed);
}

void Session::updatePerfStatsBar(const PerfStatsSample& sample)
{
    // 解码线程进入；合并尚未处理的采样，避免 Qt 队列积压。
    {
        std::lock_guard<std::mutex> locker(m_PerfSampleMutex);
        m_PendingPerfSample = sample;
    }
    if (!m_PerfSampleQueued.exchange(true, std::memory_order_acq_rel)) {
        QMetaObject::invokeMethod(this, "applyPerfStatsSample", Qt::QueuedConnection);
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
        // 主循环没有待处理事件时会在 SDL_WaitEventTimeout 里等最长 1 秒，光排一个
        // Qt 调用不会把它叫醒，采样要等超时才被处理。和悬浮按钮一样推一个唤醒事件，
        // 让首个采样和之后的每次刷新都立刻上屏。
        SDL_Event wakeEvent = {};
        wakeEvent.type = SDL_USEREVENT;
        wakeEvent.user.code = SDL_CODE_PROCESS_QT_OVERLAY_EVENTS;
        pushEventOrWarn(wakeEvent);
#endif
    }
}

void Session::applyPerfStatsSample()
{
    m_PerfSampleQueued.store(false, std::memory_order_release);
    if (m_PerfStatsBar == nullptr || !m_PerfStatsBarEnabled.load(std::memory_order_relaxed)) {
        return;
    }
    PerfStatsSample sample;
    {
        std::lock_guard<std::mutex> locker(m_PerfSampleMutex);
        sample = m_PendingPerfSample;
    }
    m_PerfStatsBar->pushSample(sample);
}

void Session::togglePerfStatsOverlay()
{
    // 与旧文本覆盖层的热键行为一致：会话内临时切换，不写偏好，
    // 避免被其他操作的 save() 顺带落盘。
    m_PerfStatsBarRequested.store(!m_PerfStatsBarRequested.load(std::memory_order_relaxed),
                                  std::memory_order_relaxed);
    applyPerfStatsPreferences();
}

void Session::applyPerfStatsPreferences()
{
    if (m_PerfStatsBar == nullptr) {
        // EGLFS cannot host a second native window. Keep its legacy renderer
        // overlay live and allow the normal preference/hotkey toggle to work.
        m_PerfStatsBarEnabled.store(false, std::memory_order_relaxed);
        m_OverlayManager.setOverlayState(Overlay::OverlayDebug,
                                         m_PerfStatsBarRequested.load(std::memory_order_relaxed));
        return;
    }

    const bool enabled = m_PerfStatsBarRequested.load(std::memory_order_relaxed);
    m_PerfStatsBarEnabled.store(enabled, std::memory_order_relaxed);
    // Keep the legacy text overlay enabled as a fallback for decoders that do
    // not publish structured samples. FFmpeg, PyroWave, and SLVideo publish to
    // the themed bar directly.
#ifndef STEAM_LINK
    m_OverlayManager.setOverlayState(Overlay::OverlayDebug, enabled && !m_PerfStatsBarHasSample);
#endif
    m_PerfStatsBar->setConfig(PerfStatsBarConfig::fromPreferences(
        *m_Preferences, PerfStatsCatalog::resolveBarLanguage(m_Preferences->perfStatsLanguage)));
    updatePerfStatsBarGeometry();
}

#ifdef Q_OS_WIN32
// The Windows modal move loop can keep SDL_PollEvent from returning until
// the drag ends. Follow each move before SDL coalesces queued window events.
int SDLCALL Session::watchStatsBarMove(void* userdata, SDL_Event* event)
{
    if (event->type != SDL_WINDOWEVENT || event->window.event != SDL_WINDOWEVENT_MOVED) {
        return 1;
    }

    auto* session = static_cast<Session*>(userdata);
    // SDL event watches can also run on the thread pushing a synthetic event.
    if (QThread::currentThread() == session->thread() &&
        event->window.windowID == SDL_GetWindowID(session->m_Window) &&
        session->m_PerfStatsBar->isVisible() && !session->isStreamingWindowMinimized()) {
        session->updatePerfStatsBarGeometry();
    }
    return 1;
}
#endif

void Session::updatePerfStatsBarGeometry()
{
    if (m_PerfStatsBar == nullptr) {
        return;
    }

    const bool displayed = m_PerfStatsBarEnabled.load(std::memory_order_relaxed) &&
                           isStreamingWindowVisible() && isStreamingWindowFocused();
    m_PerfStatsBar->setDisplayed(displayed);
    if (displayed) {
        const QRect parentRect = qtOverlayButtonBounds();
        if (parentRect.isValid()) {
            m_PerfStatsBar->updateGeometry(parentRect.x(), parentRect.y(), parentRect.width(),
                                           parentRect.height());
        }
    }
}

bool Session::supportsSunshineCursorShortcut() const
{
    if (m_Computer == nullptr) {
        return false;
    }

    QString appVersion;
    {
        QReadLocker locker(&m_Computer->lock);
        appVersion = m_Computer->appVersion;
    }

    // Match common-c's Sunshine family detection without assuming that every
    // non-NVIDIA host implements Sunshine's keyboard shortcuts.
    const QVector<int> version = NvHTTP::parseQuad(appVersion);
    return version.size() >= 4 && version.at(3) < 0;
}

void Session::processQtOverlayEvents()
{
#ifdef Q_OS_DARWIN
    if (m_MacQtEventPumpInputGuard) {
        m_MacQtEventPumpInputGuard->beginEventProcessing();
    }
#endif
    QCoreApplication::processEvents(QEventLoop::AllEvents);
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
    syncWaylandSdlWindowState();
#endif
#ifdef Q_OS_DARWIN
    if (m_MacQtEventPumpInputGuard) {
        m_MacQtEventPumpInputGuard->finishEventProcessing();
    }
#endif
}

void Session::updateFileMappingMenuState()
{
    if (m_MenuPanel) {
        m_MenuPanel->updateFileMappingState(m_FileMappingState, m_FileMappingDetail);
    }
}

bool Session::openFileMappingMountPath()
{
    if (m_FileMappingMountPath.isEmpty()) {
        appendFileMappingDiagnostic(
                QStringLiteral("finder_reveal.skip"),
                QStringLiteral("empty_mount_path"),
                m_Computer ? m_Computer->uuid : QString(),
                m_FileMappingSessionId);
        return false;
    }

    const QString markerPath = QDir(m_FileMappingMountPath).filePath(QStringLiteral("README.txt"));
    appendFileMappingDiagnostic(
            QStringLiteral("finder_reveal.start"),
            QStringLiteral("mount_path=%1 marker=%2 marker_exists=%3")
                    .arg(m_FileMappingMountPath,
                         markerPath,
                         QFileInfo::exists(markerPath) ? QStringLiteral("true") : QStringLiteral("false")),
            m_Computer ? m_Computer->uuid : QString(),
            m_FileMappingSessionId);

#if defined(Q_OS_MACOS)
    if (QFileInfo::exists(markerPath) &&
            QProcess::startDetached(QStringLiteral("/usr/bin/open"),
                                    { QStringLiteral("-R"),
                                      markerPath })) {
        appendFileMappingDiagnostic(
            QStringLiteral("finder_reveal.open_r"),
            QStringLiteral("launched=true navigation_verified=false marker=%1").arg(markerPath),
            m_Computer ? m_Computer->uuid : QString(), m_FileMappingSessionId);
        return true;
    }
    if (QProcess::startDetached(QStringLiteral("/usr/bin/open"),
                                { m_FileMappingMountPath })) {
        appendFileMappingDiagnostic(
            QStringLiteral("finder_reveal.open_folder"),
            QStringLiteral("launched=true navigation_verified=false mount_path=%1")
                .arg(m_FileMappingMountPath),
            m_Computer ? m_Computer->uuid : QString(), m_FileMappingSessionId);
        return true;
    }
#elif defined(Q_OS_WIN32) || defined(Q_OS_WIN)
    const auto launchExplorer = [this](const QString& event, const QString& nativeArguments) {
        QProcess explorer;
        explorer.setProgram(QStringLiteral("explorer.exe"));
        explorer.setNativeArguments(nativeArguments);
        const bool launched = explorer.startDetached();
        appendFileMappingDiagnostic(
            event,
            QStringLiteral("launched=%1 navigation_verified=false program=explorer.exe "
                           "native_arguments=%2 error=%3")
                .arg(launched ? QStringLiteral("true") : QStringLiteral("false"), nativeArguments,
                     launched ? QString() : explorer.errorString()),
            m_Computer ? m_Computer->uuid : QString(), m_FileMappingSessionId);
        return launched;
    };

    // Explorer requires /select, outside the quoted path, unlike Qt's argv quoting.
    if (QFileInfo::exists(markerPath) &&
        launchExplorer(
            QStringLiteral("explorer_reveal.open_select"),
            QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(markerPath)))) {
        return true;
    }
    if (launchExplorer(
            QStringLiteral("explorer_reveal.open_folder"),
            QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(m_FileMappingMountPath)))) {
        return true;
    }
#endif

    const bool requestAccepted =
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_FileMappingMountPath));
    appendFileMappingDiagnostic(
        QStringLiteral("finder_reveal.desktop_services"),
        QStringLiteral("request_accepted=%1 navigation_verified=false mount_path=%2")
            .arg(requestAccepted ? QStringLiteral("true") : QStringLiteral("false"),
                 m_FileMappingMountPath),
        m_Computer ? m_Computer->uuid : QString(), m_FileMappingSessionId);
    return requestAccepted;
}

void Session::requestRuntimeBitrateChange(int bitrateKbps)
{
    if (!m_Computer) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Cannot change runtime bitrate: no m_Computer");
        return;
    }

    // Coalesce rapid slider commits. A worker applying earlier values picks
    // up the newest pending one via startRuntimeBitrateWorker() on finish,
    // so the synchronous HTTP request never runs on the stream loop.
    m_PendingRuntimeBitrateKbps.store(bitrateKbps, std::memory_order_release);
    if (m_RuntimeBitrateInFlight.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    startRuntimeBitrateWorker();
}

void Session::startRuntimeBitrateWorker()
{
    // Snapshot the connection under lock; the worker never touches Session
    // or NvComputer (same pattern as startRemoteUsb()).
    NvAddress address;
    uint16_t httpsPort;
    QString uuid;
    QSslCertificate certificate;
    {
        QReadLocker locker(&m_Computer->lock);
        address = m_Computer->activeAddress;
        httpsPort = m_Computer->activeHttpsPort;
        uuid = m_Computer->uuid;
        certificate = m_Computer->serverCert;
    }

    // Build clientname the same way as openConnection() does for /launch
    QString clientname = QHostInfo::localHostName();
    if (!uuid.isEmpty()) {
        QString pairname = NvComputer::getPairname(uuid);
        if (!pairname.isEmpty()) {
            clientname = pairname;
        }
    }

    auto bitrateToApply = std::make_shared<int>(
        m_PendingRuntimeBitrateKbps.exchange(0, std::memory_order_acq_rel));
    auto appliedBitrate = std::make_shared<std::atomic_int>(-1);

    auto worker = QThread::create([bitrateToApply, appliedBitrate, address, httpsPort,
                                   uuid, certificate, clientname] {
        try {
            NvHTTP http(address, httpsPort, certificate, true, nullptr, uuid);
            QString args = QString("bitrate=%1&clientname=%2")
                               .arg(*bitrateToApply)
                               .arg(clientname);
            QString response = http.openConnectionToString(
                http.m_BaseUrlHttps,
                "bitrate",
                args,
                5000,
                NvHTTP::NVLL_VERBOSE);
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Runtime bitrate change to %d kbps: %s",
                        *bitrateToApply,
                        response.toUtf8().constData());
            appliedBitrate->store(*bitrateToApply);
        }
        catch (const GfeHttpResponseException& e) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "Runtime bitrate change failed (HTTP): %s",
                         e.toQString().toUtf8().constData());
        }
        catch (const QtNetworkReplyException& e) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "Runtime bitrate change failed (Network): %s",
                         e.toQString().toUtf8().constData());
        }
        catch (...) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "Runtime bitrate change failed: unknown error");
        }
    });
    connect(worker, &QThread::finished, this, [this, appliedBitrate]() {
        const int applied = appliedBitrate->load();
        if (applied > 0) {
            m_AbrCurrentBitrateKbps->store(applied);
            showStreamingToast(tr("Bitrate: %1").arg(
                    OverlayMenuPanel::formatBitrateKbps(applied)));
        }
        // Commits that landed mid-flight are still pending; apply the
        // newest one before going idle.
        if (m_PendingRuntimeBitrateKbps.load(std::memory_order_acquire) != 0) {
            startRuntimeBitrateWorker();
        }
        else {
            m_RuntimeBitrateInFlight.store(false, std::memory_order_release);
        }
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

int Session::negotiatedBitrateKbps() const
{
    return m_ActiveVideoFormat == VIDEO_FORMAT_PYROWAVE && m_StreamConfig.pyrowaveBitrateKbps > 0
               ? m_StreamConfig.pyrowaveBitrateKbps
               : m_StreamConfig.bitrate;
}

void Session::startSunshineAbr(const ReconnectBudget* budget)
{
    m_SunshineAbrEnabled = false;

    if (!m_Preferences->enableSunshineAbr || !m_Computer) {
        return;
    }

    try {
        NvHTTP http(m_Computer);

        int hostMaxBitrate = 0;
        http.setReconnectBudget(budget);
        if (!http.getAbrCapabilities(&hostMaxBitrate)) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Host does not advertise Sunshine ABR support");
            return;
        }

        QJsonObject configResponse =
            http.configureAbr(true, 0, negotiatedBitrateKbps(), "balanced", 2000);
        if (!configResponse.value("success").toBool(false)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Sunshine ABR configure rejected by host");
            return;
        }

        int initialBitrate = configResponse.value("initialBitrate").toInt(negotiatedBitrateKbps());
        m_AbrCurrentBitrateKbps->store(initialBitrate);
        m_AbrFeedbackInFlight->store(false);

        const RTP_VIDEO_STATS* videoStats = LiGetRTPVideoStats();
        if (videoStats != nullptr) {
            memcpy(&m_LastAbrVideoStats, videoStats, sizeof(m_LastAbrVideoStats));
        }
        else {
            memset(&m_LastAbrVideoStats, 0, sizeof(m_LastAbrVideoStats));
        }

        m_LastAbrFeedbackTicks = SDL_GetTicks();
        m_SunshineAbrEnabled = true;

        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Sunshine ABR enabled: initial=%d Kbps, max=%d Kbps, hostMax=%d Kbps",
                    initialBitrate,
                    configResponse.value("maxBitrate").toInt(0),
                    hostMaxBitrate);
    }
    catch (const std::exception& e) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Sunshine ABR unavailable: %s",
                    e.what());
    }
    catch (...) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Sunshine ABR unavailable: unknown error");
    }
}

void Session::stopSunshineAbr()
{
    if (!m_SunshineAbrEnabled || !m_Computer) {
        m_SunshineAbrEnabled = false;
        return;
    }

    m_SunshineAbrEnabled = false;

    try {
        NvHTTP http(m_Computer);
        http.configureAbr(false, 0, 0, "balanced", 1000);
    }
    catch (const std::exception& e) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Sunshine ABR disable failed: %s",
                    e.what());
    }
    catch (...) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Sunshine ABR disable failed: unknown error");
    }
}

void Session::startFileMappingUxProbe()
{
    appendFileMappingDiagnostic(
            QStringLiteral("ux_probe.request"),
            QStringLiteral("current_state=%1").arg(fileMappingStateName(m_FileMappingState)),
            m_Computer ? m_Computer->uuid : QString(),
            m_FileMappingSessionId);

    m_FileMappingState = OverlayMenuPanel::FileMappingState::Checking;
    m_FileMappingDetail = tr("Checking");
    m_FileMappingToast = tr("Checking host file sharing...");
    m_FileMappingToastPending = false;
    updateFileMappingMenuState();

    if (m_Computer == nullptr) {
        m_FileMappingState = OverlayMenuPanel::FileMappingState::Unavailable;
        m_FileMappingDetail = tr("Unavailable");
        m_FileMappingToast = tr("Host file sharing is not available.");
        appendFileMappingDiagnostic(
                QStringLiteral("ux_probe.no_computer"),
                m_FileMappingToast,
                QString(),
                m_FileMappingSessionId);
        updateFileMappingMenuState();
        return;
    }

    NvComputer computerSnapshot;
    {
        QReadLocker locker(&m_Computer->lock);
        computerSnapshot = *m_Computer;
    }

    m_FileMappingProbeState = std::make_shared<FileMappingUx::ProbeState>();
    FileMappingUx::startCapabilityProbe(std::move(computerSnapshot),
                                        m_FileMappingProbeState,
                                        2500);
}

void Session::processFileMappingUxProbeResult()
{
    if (!m_FileMappingProbeState) {
        return;
    }

    bool available = false;
    bool error = false;
    QString detail;
    QString message;
    QString diagnosticsPath;
    {
        QMutexLocker locker(&m_FileMappingProbeState->lock);
        if (!m_FileMappingProbeState->pending) {
            return;
        }
        m_FileMappingProbeState->pending = false;
        available = m_FileMappingProbeState->available;
        error = m_FileMappingProbeState->error;
        detail = m_FileMappingProbeState->detail;
        message = m_FileMappingProbeState->message;
        diagnosticsPath = m_FileMappingProbeState->diagnosticsPath;
    }

    m_FileMappingState = available ? OverlayMenuPanel::FileMappingState::Available :
                         error ? OverlayMenuPanel::FileMappingState::Error :
                         OverlayMenuPanel::FileMappingState::Unavailable;
    m_FileMappingDetail = detail;
    m_FileMappingToast = message;
    m_FileMappingToastPending = available;
    updateFileMappingMenuState();

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "File mapping UX probe: state=%d detail=%s message=%s diagnostics=%s",
                static_cast<int>(m_FileMappingState),
                m_FileMappingDetail.toUtf8().constData(),
                m_FileMappingToast.toUtf8().constData(),
                diagnosticsPath.toUtf8().constData());

    if (m_FileMappingToastPending) {
        m_FileMappingToastPending = false;
        showStreamingToast(m_FileMappingToast, 2500);
    }
}

void Session::startFileMappingMount()
{
    appendFileMappingDiagnostic(
            QStringLiteral("mount.request"),
            QStringLiteral("current_state=%1 existing_task=%2 mount_path=%3")
                    .arg(fileMappingStateName(m_FileMappingState),
                         m_FileMappingMountState ? QStringLiteral("true") : QStringLiteral("false"),
                         m_FileMappingMountPath),
            m_Computer ? m_Computer->uuid : QString(),
            m_FileMappingSessionId);

    if (m_FileMappingMountState) {
        showStreamingToast(tr("Preparing host files..."), 2000);
        return;
    }

    if (!m_FileMappingMountPath.isEmpty()) {
        openFileMappingMountPath();
        showStreamingToast(tr("Opening host files..."), 2000);
        return;
    }

    m_FileMappingState = OverlayMenuPanel::FileMappingState::Mounting;
    m_FileMappingDetail = tr("Preparing");
    m_FileMappingToast = tr("Preparing host files...");
    m_FileMappingToastPending = false;
    updateFileMappingMenuState();
    showStreamingToast(m_FileMappingToast, 2000);

    if (m_Computer == nullptr) {
        m_FileMappingState = OverlayMenuPanel::FileMappingState::Unavailable;
        m_FileMappingDetail = tr("Unavailable");
        m_FileMappingToast = tr("Host file sharing is not available.");
        appendFileMappingDiagnostic(
                QStringLiteral("mount.no_computer"),
                m_FileMappingToast,
                QString(),
                m_FileMappingSessionId);
        updateFileMappingMenuState();
        return;
    }

    NvComputer computerSnapshot;
    {
        QReadLocker locker(&m_Computer->lock);
        computerSnapshot = *m_Computer;
    }

    m_FileMappingMountState = std::make_shared<FileMappingUx::MountState>();
    FileMappingUx::startMount(std::move(computerSnapshot),
                              m_FileMappingSessionId,
                              m_FileMappingMountState,
                              8000);
}

void Session::processFileMappingMountResult()
{
    if (!m_FileMappingMountState) {
        return;
    }

    bool ok = false;
    QString detail;
    QString message;
    QString displayPath;
    QString diagnosticsPath;
    {
        QMutexLocker locker(&m_FileMappingMountState->lock);
        if (!m_FileMappingMountState->pending) {
            return;
        }
        m_FileMappingMountState->pending = false;
        ok = m_FileMappingMountState->ok;
        detail = m_FileMappingMountState->detail;
        message = m_FileMappingMountState->message;
        displayPath = m_FileMappingMountState->displayPath;
        diagnosticsPath = m_FileMappingMountState->diagnosticsPath;
    }
    m_FileMappingMountState.reset();

    appendFileMappingDiagnostic(
            QStringLiteral("mount.result"),
            QStringLiteral("ok=%1 detail=%2 message=%3 display_path=%4 diagnostics=%5")
                    .arg(ok ? QStringLiteral("true") : QStringLiteral("false"),
                         detail,
                         message,
                         displayPath,
                         diagnosticsPath),
            m_Computer ? m_Computer->uuid : QString(),
            m_FileMappingSessionId);

    if (ok && !displayPath.isEmpty()) {
        m_FileMappingMountPath = displayPath;
        m_FileMappingState = OverlayMenuPanel::FileMappingState::Open;
        m_FileMappingDetail = detail.isEmpty() ? tr("Open") : detail;
        m_FileMappingToast = message.isEmpty() ? tr("Host files are ready.") : message;
        updateFileMappingMenuState();
        const bool opened = openFileMappingMountPath();
        showStreamingToast(opened
                           ? m_FileMappingToast
                           : tr("Host files are ready, but the folder did not open. Check %1.").arg(m_FileMappingMountPath),
                           3000);
    }
    else {
        m_FileMappingMountPath.clear();
        m_FileMappingState = OverlayMenuPanel::FileMappingState::Error;
        m_FileMappingDetail = detail.isEmpty() ? tr("Error") : detail;
        m_FileMappingToast = message.isEmpty() ? tr("Host files could not be opened.") : message;
        updateFileMappingMenuState();
        showStreamingToast(m_FileMappingToast, 4500);
    }
}

void Session::cleanupFileMappingMount()
{
    appendFileMappingDiagnostic(
            QStringLiteral("mount.cleanup"),
            QStringLiteral("mount_path=%1").arg(m_FileMappingMountPath),
            m_Computer ? m_Computer->uuid : QString(),
            m_FileMappingSessionId);
    m_FileMappingMountState.reset();
    const QString mountPath = m_FileMappingMountPath;
    m_FileMappingMountPath.clear();
    if (!mountPath.isEmpty()) {
        const bool generatedMirrorPath = isMoonlightGeneratedFileMappingMirrorPath(mountPath);
#if defined(Q_OS_MACOS)
        if (generatedMirrorPath) {
            QProcess::execute(QStringLiteral("/sbin/umount"), { mountPath });
        }
#endif
        if (generatedMirrorPath) {
            const bool removed = QDir(mountPath).removeRecursively();
            appendFileMappingDiagnostic(
                    removed ? QStringLiteral("mount.cleanup.delete")
                            : QStringLiteral("mount.cleanup.delete_failed"),
                    QStringLiteral("mount_path=%1").arg(mountPath),
                    m_Computer ? m_Computer->uuid : QString(),
                    m_FileMappingSessionId);
        }
        else {
            appendFileMappingDiagnostic(
                    QStringLiteral("mount.cleanup.skip_delete"),
                    QStringLiteral("mount_path=%1 reason=outside_moonlight_mirror").arg(mountPath),
                    m_Computer ? m_Computer->uuid : QString(),
                    m_FileMappingSessionId);
        }
    }
}

void Session::startFileMappingSmokeProbe()
{
    if (qEnvironmentVariableIntValue("MOONLIGHT_FILE_MAPPING_SMOKE") == 0) {
        return;
    }

    if (m_Computer == nullptr) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "File mapping smoke skipped: no active computer");
        return;
    }

    const QString mappingId = QString::fromLocal8Bit(qgetenv("MOONLIGHT_FILE_MAPPING_SMOKE_MAPPING")).trimmed();
    const QString path = QString::fromLocal8Bit(qgetenv("MOONLIGHT_FILE_MAPPING_SMOKE_PATH")).trimmed();
    if (mappingId.isEmpty() || path.isEmpty()) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "File mapping smoke skipped: set MOONLIGHT_FILE_MAPPING_SMOKE_MAPPING and MOONLIGHT_FILE_MAPPING_SMOKE_PATH");
        return;
    }

    const int timeoutMs = readBoundedEnvInt("MOONLIGHT_FILE_MAPPING_SMOKE_TIMEOUT_MS", 5000, 1000, 60000);
    const int offset = readBoundedEnvInt("MOONLIGHT_FILE_MAPPING_SMOKE_OFFSET", 0, 0, 1024 * 1024 * 1024);
    const int length = readBoundedEnvInt("MOONLIGHT_FILE_MAPPING_SMOKE_LENGTH", 4096, 1, 1024 * 1024);

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Starting file mapping smoke probe: mapping=%s path=%s",
                mappingId.toUtf8().constData(),
                path.toUtf8().constData());

    NvComputer computerSnapshot;
    {
        QReadLocker locker(&m_Computer->lock);
        computerSnapshot = *m_Computer;
    }

    QThreadPool::globalInstance()->start(new FileMappingSmokeTask(std::move(computerSnapshot),
                                                                  mappingId,
                                                                  path,
                                                                  static_cast<quint64>(offset),
                                                                  static_cast<quint32>(length),
                                                                  timeoutMs));
}

void Session::sendSunshineAbrFeedback()
{
    if (!m_SunshineAbrEnabled || !m_Computer) {
        return;
    }

    if (m_AbrFeedbackInFlight->exchange(true)) {
        return;
    }

    const RTP_VIDEO_STATS* videoStats = LiGetRTPVideoStats();
    if (videoStats == nullptr) {
        m_AbrFeedbackInFlight->store(false);
        return;
    }

    const uint32_t deltaVideo = videoStats->packetCountVideo - m_LastAbrVideoStats.packetCountVideo;
    const uint32_t deltaFec = videoStats->packetCountFec - m_LastAbrVideoStats.packetCountFec;
    const uint32_t deltaFecFailed = videoStats->packetCountFecFailed - m_LastAbrVideoStats.packetCountFecFailed;
    const uint32_t deltaOos = videoStats->packetCountOOS - m_LastAbrVideoStats.packetCountOOS;
    const uint32_t deltaInvalid = videoStats->packetCountInvalid - m_LastAbrVideoStats.packetCountInvalid;
    const uint32_t deltaFecInvalid = videoStats->packetCountFecInvalid - m_LastAbrVideoStats.packetCountFecInvalid;
    memcpy(&m_LastAbrVideoStats, videoStats, sizeof(m_LastAbrVideoStats));

    const uint64_t packetCount = static_cast<uint64_t>(deltaVideo) + deltaFec;
    const uint64_t lossIndicators = static_cast<uint64_t>(deltaFecFailed) + deltaOos + deltaInvalid + deltaFecInvalid;
    const double packetLoss = packetCount > 0 ? qMin(100.0, (static_cast<double>(lossIndicators) * 100.0) / packetCount) : 0.0;
    const int droppedFrames = static_cast<int>(deltaFecFailed + deltaOos + deltaInvalid);

    uint32_t rtt = 0;
    uint32_t rttVariance = 0;
    LiGetEstimatedRttInfo(&rtt, &rttVariance);

    QThreadPool::globalInstance()->start(new AbrFeedbackTask(m_Computer->activeAddress,
                                                             m_Computer->activeHttpsPort,
                                                             m_Computer->serverCert,
                                                             m_Computer->uuid,
                                                             packetLoss,
                                                             rtt,
                                                             m_ActiveVideoFrameRate,
                                                             droppedFrames,
                                                             m_AbrFeedbackInFlight,
                                                             m_AbrCurrentBitrateKbps));
}

void Session::notifyMouseEmulationMode(bool enabled)
{
    m_MouseEmulationRefCount += enabled ? 1 : -1;
    SDL_assert(m_MouseEmulationRefCount >= 0);

    // We re-use the status update overlay for mouse mode notification
    if (m_MouseEmulationRefCount > 0) {
        m_OverlayManager.updateOverlayText(
            Overlay::OverlayStatusUpdate,
            QStringLiteral("Gamepad mouse mode active\nLong press %1 to deactivate")
                .arg(gamepadStartButtonName(m_InputHandler->getGamepadUiStyle()))
                .toUtf8()
                .constData());
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, true);
    }
    else {
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, false);
    }
}

void Session::updateDualSenseHapticsControllerTarget()
{
    if (m_DualSenseHapticsRenderer != nullptr) {
        SDL_JoystickID instanceId = -1;
        const auto controller =
            m_InputHandler != nullptr
                ? m_InputHandler->getDualSenseHapticsControllerNumber(&instanceId)
                : -1;
        m_DualSenseHapticsRenderer->setControllerTarget(controller, instanceId);
    }
}

void Session::handleSdlUserEvent(const SDL_UserEvent& event)
{
    static_assert(sizeof(DualSenseOutputReport) == 47, "SDL DualSense effect payload layout");
    switch (event.code) {
    case SDL_CODE_FRAME_READY:
        if (m_VideoDecoder != nullptr) {
            m_VideoDecoder->renderFrameOnMainThread();
        }
        break;
    case SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER:
        m_FlushingWindowEventsRef--;
        break;
    case SDL_CODE_GAMECONTROLLER_RUMBLE:
        if (m_DualSenseHapticsRenderer != nullptr &&
            m_DualSenseHapticsRenderer->hasControl((uint16_t)(uintptr_t)event.data1))
            break;
        m_InputHandler->rumble((uint16_t)(uintptr_t)event.data1,
                               (uint16_t)((uintptr_t)event.data2 >> 16),
                               (uint16_t)((uintptr_t)event.data2 & 0xFFFF));
        break;
    case SDL_CODE_GAMECONTROLLER_RUMBLE_TRIGGERS:
        m_InputHandler->rumbleTriggers((uint16_t)(uintptr_t)event.data1,
                                       (uint16_t)((uintptr_t)event.data2 >> 16),
                                       (uint16_t)((uintptr_t)event.data2 & 0xFFFF));
        break;
    case SDL_CODE_GAMECONTROLLER_SET_MOTION_EVENT_STATE:
        m_InputHandler->setMotionEventState((uint16_t)(uintptr_t)event.data1,
                                            (uint8_t)((uintptr_t)event.data2 >> 16),
                                            (uint16_t)((uintptr_t)event.data2 & 0xFFFF));
        break;
    case SDL_CODE_GAMECONTROLLER_SET_CONTROLLER_LED: {
        DualSenseOutputReport report{};
        report.validFlag1 = 4;
        report.lightbarRed = (uint8_t)((uintptr_t)event.data2 >> 16);
        report.lightbarGreen = (uint8_t)((uintptr_t)event.data2 >> 8);
        report.lightbarBlue = (uint8_t)((uintptr_t)event.data2);
        if (m_DualSenseHapticsRenderer != nullptr &&
            m_DualSenseHapticsRenderer->submitEffect((uint16_t)(uintptr_t)event.data1, &report,
                                                     sizeof(report)))
            break;
        m_InputHandler->setControllerLED((uint16_t)(uintptr_t)event.data1,
                                         (uint8_t)((uintptr_t)event.data2 >> 16),
                                         (uint8_t)((uintptr_t)event.data2 >> 8),
                                         (uint8_t)((uintptr_t)event.data2));
        break;
    }
    case SDL_CODE_GAMECONTROLLER_SET_ADAPTIVE_TRIGGERS:
        if (m_DualSenseHapticsRenderer != nullptr &&
            m_DualSenseHapticsRenderer->submitEffect((uint16_t)(uintptr_t)event.data1, event.data2,
                                                     sizeof(DualSenseOutputReport))) {
            SDL_free(event.data2);
            break;
        }
        m_InputHandler->setAdaptiveTriggers((uint16_t)(uintptr_t)event.data1,
                                            (DualSenseOutputReport *)event.data2);
        break;
    case SDL_CODE_FLUSH_TOUCHPAD_FRAME:
        m_InputHandler->flushPendingTouchpadFrameEvent();
        break;
    case SDL_CODE_FLUSH_CURSOR_VISIBILITY:
        if (m_InputHandler != nullptr) {
            m_InputHandler->flushPendingRemoteCursorHide();
        }
        break;
    case SDL_CODE_CURSOR_UPDATE:
    {
        std::shared_ptr<RemoteCursorUpdate> cursorUpdate;
        {
            std::lock_guard<std::mutex> lock(m_CursorUpdateMutex);
            cursorUpdate.swap(m_PendingCursorUpdate);
            m_CursorUpdateEventQueued = false;
        }
        if (cursorUpdate != nullptr && m_InputHandler != nullptr) {
            m_InputHandler->updateRemoteCursor(*cursorUpdate);
        }
        break;
    }
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
    case SDL_CODE_PROCESS_QT_OVERLAY_EVENTS:
        // The actual Qt processing happens after SDL dispatch below.
        // Keeping this event side-effect free also coalesces bursts of
        // native button messages without re-entering Qt from platform code.
        break;
#endif
    default:
        SDL_assert(false);
    }
}

class AsyncConnectionStartThread : public QThread
{
public:
    AsyncConnectionStartThread(Session* session, const ReconnectBudget* budget = nullptr)
        : QThread(nullptr), m_Session(session), m_Budget(budget)
    {
        setObjectName("Async Conn Start");

        // Capture the saved targets before the worker starts. The overlay can
        // change settings on the session thread while a connection is in progress.
        const auto* preferences = session->m_Preferences;
        session->m_StreamConfig.bitrate = preferences->bitrateForCodec(false);
        session->m_StreamConfig.pyrowaveBitrateKbps =
            preferences->pyrowaveRequested() ? preferences->bitrateForCodec(true) : 0;
    }

    void run() override
    {
        m_Session->m_AsyncConnectionSuccess = m_Session->startConnectionAsync(m_Budget);
    }

    Session* m_Session;
    const ReconnectBudget* m_Budget;
};

bool Session::tryReconnect()
{
    ReconnectBudget budget(60000);
    // Drop any forwarded USB device so the reconnect starts from a clean state.
    teardownUsbTunnel();

    // Release any locally tracked pressed keys before tearing down the dead connection.
    // If the old control stream is still partly alive, this gives the host one last
    // chance to clear stuck key state before reconnecting.
    if (m_InputHandler != nullptr) {
        m_InputHandler->raiseAllKeys(false, true);
    }

    // The decoder can only be used between LiStartConnection() and
    // LiStopConnection(), so tear it down before stopping the dead connection.
    SDL_LockMutex(m_DecoderLock);
    delete m_VideoDecoder;
    m_VideoDecoder = nullptr;
    SDL_UnlockMutex(m_DecoderLock);

    // Stop ABR feedback (startConnectionAsync() restarts it) and the dead connection
    stopSunshineAbr();
    stopControllerRumbleAtConnectionBoundary(m_InputHandler);
    if (m_DualSenseHapticsRenderer != nullptr) {
        m_DualSenseHapticsRenderer->setControllerTarget(-1);
    }
    LiStopConnection();
    stopControllerRumbleAtConnectionBoundary(m_InputHandler);
    if (m_DualSenseHapticsRenderer != nullptr) {
        m_DualSenseHapticsRenderer->reset();
    }

    int backoffMs = 1000;

    // Suppress connection error dialogs during silent retries
    m_ReconnectState = ReconnectState::Attempt;

    bool reconnected = false;
    bool cancelled = false;

    // Returns true if the user wants to cancel the reconnect (close/quit/Esc)
    auto isCancelEvent = [this](const SDL_Event& ev) -> bool {
        if (ev.type == SDL_QUIT) {
            return true;
        }
        if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE) {
            return true;
        }
        if (ev.type == SDL_KEYDOWN) {
            const auto combo = m_InputHandler
                                   ? m_InputHandler->matchSpecialKeyCombo(ev.key, m_Shortcuts)
                                   : SdlInputHandler::KeyComboMax;
            const auto action = StreamShortcuts::reconnectAction(
                ev.key, combo, SdlInputHandler::KeyComboQuit, SdlInputHandler::KeyComboQuitAndExit);
            if (action == StreamShortcuts::ReconnectAction::Exit)
                m_ShouldExit = true;
            return action != StreamShortcuts::ReconnectAction::Ignore;
        }
        return false;
    };

    auto handleReconnectEvent = [this, &isCancelEvent](SDL_Event& ev) -> bool {
        if (ev.type == SDL_DROPFILE || ev.type == SDL_DROPTEXT) {
            SDL_free(ev.drop.file);
            return false;
        }
        // A key pressed during the outage must not send a lone up to the new connection.
        if (ev.type == SDL_KEYUP || ev.type == SDL_KEYDOWN) {
            if (m_ConsumedKeys.consume(ev.key))
                return false;
            if (ev.type == SDL_KEYDOWN && !ev.key.repeat)
                m_ConsumedKeys.remember(ev.key);
        }
        if (isCancelEvent(ev)) {
            return true;
        }

        if (ev.type == SDL_USEREVENT) {
            handleSdlUserEvent(ev.user);
            return false;
        }

        if (m_InputHandler != nullptr &&
            (ev.type == SDL_CONTROLLERDEVICEADDED ||
             ev.type == SDL_CONTROLLERDEVICEREMOVED)) {
            m_InputHandler->handleControllerDeviceEvent(&ev.cdevice, false);
            updateDualSenseHapticsControllerTarget();
        }
        return false;
    };

    auto processReconnectQtEvents = [this]() {
        if (m_Toast) {
            m_Toast->beginEventProcessing();
        }
        processQtOverlayEvents();
    };

    while (!cancelled && !budget.stopped()) {
        // Update the on-screen indicator (re-shown each attempt so it stays up)
        const auto remainingMs = budget.remainingMs();
        showStreamingToast(tr("Connection interrupted. Reconnecting... (%1s)")
                               .arg((remainingMs + 999) / 1000),
                           2500);

        // Run the connection start on a worker thread and pump events while we wait
        m_AsyncConnectionSuccess = false;
        m_HasReceivedVideo = false;
        updateDualSenseHapticsControllerTarget();
        m_ReconnectState = ReconnectState::Attempt;
        AsyncConnectionStartThread thread(this, &budget);
        thread.start();

        while (thread.isRunning()) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (handleReconnectEvent(ev)) {
                    cancelled = true;
                    budget.cancel();
                }
            }
            if (budget.stopped()) {
                // Abort the in-progress connection attempt
                LiInterruptConnection();
            }
            processReconnectQtEvents();
            SDL_Delay(10);
        }
        thread.wait();

        auto expected = ReconnectState::Attempt;
        if (!budget.stopped() && m_AsyncConnectionSuccess &&
            m_ReconnectState.compare_exchange_strong(expected, ReconnectState::Inactive)) {
            reconnected = true;
            if (m_ClipboardHelper != nullptr) {
                m_ClipboardHelper->updateHostContext();
            }
            if (m_InputHandler != nullptr) {
                m_InputHandler->notifyHostOfConnectedGamepads();
                // LiSendKeyboardEvent2() only confirms local queueing. Keep the
                // forwarded-key ledger so another immediate disconnect can retry
                // releases that have not reached the host yet.
                m_InputHandler->raiseAllKeys(true, true);
            }
            break;
        }

        // Failed: clean up the partial attempt and back off before retrying
        stopControllerRumbleAtConnectionBoundary(m_InputHandler);
        if (m_DualSenseHapticsRenderer != nullptr) {
            m_DualSenseHapticsRenderer->setControllerTarget(-1);
        }
        LiStopConnection();
        stopControllerRumbleAtConnectionBoundary(m_InputHandler);
        if (m_DualSenseHapticsRenderer != nullptr) {
            m_DualSenseHapticsRenderer->reset();
        }

        QDeadlineTimer backoff(backoffMs);
        while (!backoff.hasExpired() && !budget.stopped()) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (handleReconnectEvent(ev)) {
                    cancelled = true;
                    break;
                }
            }
            if (cancelled) {
                break;
            }
            processReconnectQtEvents();
            SDL_Delay(10);
        }

        // Exponential backoff, capped at 8 seconds
        backoffMs = (backoffMs * 2 > 8000) ? 8000 : backoffMs * 2;
    }

    if (reconnected) {
        // moonlight-common-c has already called drSetup() with the new video
        // format. Recreate the decoder through the normal reset path.
        SDL_Event resetEvent = {};
        resetEvent.type = SDL_RENDER_DEVICE_RESET;
        pushEventOrWarn(resetEvent);

        // Streaming is healthy again, so a subsequent SDL_QUIT is expected
        // to mean a real termination rather than another reconnect.
        m_UnexpectedTermination = false;

        // startConnectionAsync() may have requested a mic toggle for the
        // initial-launch path. The mic capture is client-side and was never
        // torn down, so don't toggle it off on reconnect.
        m_PendingMicToggle = false;

        showStreamingToast(tr("Reconnected"), 1500);
        return true;
    }

    m_ReconnectState = ReconnectState::Inactive;
    m_UnexpectedTermination = true; // The host is unreachable; don't issue /cancel on teardown.
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Reconnect ended: %s",
                cancelled ? "user cancelled" : "deadline expired");
    if (!cancelled && !m_ShouldExit) {
        displayTerminationError(m_LastTerminationErrorCode);
    }

    return false;
}

namespace {

struct HostConnectionInfoSnapshot
{
    NvAddress address;
    uint16_t httpsPort = 0;
    QSslCertificate serverCert;
    QString uuid;
    bool useTrueUid = false;
    bool usesEasyTier = false;
    QString appVersion;
    QString gfeVersion;
    int currentGameId = 0;
    int serverCodecModeSupport = 0;
    HostPhysicalDisplayMode physicalDisplayMode = HostPhysicalDisplayMode::FollowHost;
};

struct PreparedServerInformation
{
    QByteArray address;
    QByteArray appVersion;
    QByteArray gfeVersion;
    QByteArray rtspSessionUrl;
    SERVER_INFORMATION info;
};

std::unique_ptr<NvComputer> verifyStreamHost(const NvComputer* computer,
                                             const NvAddress& directEndpoint,
                                             const ReconnectBudget* budget)
{
    const bool direct = !directEndpoint.isNull();
    const auto candidates =
        direct ? QVector<NvAddress>{ directEndpoint } : computer->connectionOrder(!budget);
    QNetworkAccessManager manager;
    for (const auto& endpoint : candidates) {
        if (budget && budget->stopped())
            return {};
        auto response = computer->queryEndpoint(&manager, endpoint, direct, budget);
        if (response && response->pairState == NvComputer::PS_PAIRED &&
            !response->serverCert.isNull())
            return response;
    }
    return {};
}

HostConnectionInfoSnapshot captureHostConnectionInfoSnapshot(NvComputer* computer)
{
    HostConnectionInfoSnapshot snapshot;

    QReadLocker lock(&computer->lock);
    snapshot.address = computer->activeAddress;
    snapshot.httpsPort = computer->activeHttpsPort;
    snapshot.serverCert = computer->serverCert;
    snapshot.uuid = computer->uuid;
    snapshot.useTrueUid = !computer->isNvidiaServerSoftware;
    snapshot.usesEasyTier =
        !computer->easyTierAddress.isNull() && computer->activeAddress == computer->easyTierAddress;
    snapshot.appVersion = computer->appVersion;
    snapshot.gfeVersion = computer->gfeVersion;
    snapshot.currentGameId = computer->currentGameId;
    snapshot.serverCodecModeSupport = computer->serverCodecModeSupport;
    snapshot.physicalDisplayMode = computer->physicalDisplayMode;

    return snapshot;
}

void updateHostConnectionInfoFromServerInfo(const QString& serverInfo,
                                            NvComputer* computer,
                                            HostConnectionInfoSnapshot* snapshot,
                                            bool resumingSession)
{
    QString refreshedCodecSupport = NvHTTP::getXmlString(serverInfo, "ServerCodecModeSupport");
    QString refreshedAppVersion = NvHTTP::getXmlString(serverInfo, "appversion");
    QString refreshedGfeVersion = NvHTTP::getXmlString(serverInfo, "GfeVersion");

    if (!refreshedCodecSupport.isEmpty()) {
        int refreshedServerCodecModeSupport = refreshedCodecSupport.toInt();

        if (refreshedServerCodecModeSupport != snapshot->serverCodecModeSupport) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Host codec mode support changed after %s: %d -> %d",
                        resumingSession ? "resume" : "launch",
                        snapshot->serverCodecModeSupport,
                        refreshedServerCodecModeSupport);
        }

        snapshot->serverCodecModeSupport = refreshedServerCodecModeSupport;
    }

    if (!refreshedAppVersion.isEmpty()) {
        snapshot->appVersion = refreshedAppVersion;
    }

    if (!refreshedGfeVersion.isEmpty()) {
        snapshot->gfeVersion = refreshedGfeVersion;
    }

    snapshot->currentGameId = NvHTTP::getCurrentGame(serverInfo);

    QWriteLocker lock(&computer->lock);
    computer->serverCodecModeSupport = snapshot->serverCodecModeSupport;
    computer->currentGameId = snapshot->currentGameId;

    if (!snapshot->appVersion.isEmpty()) {
        computer->appVersion = snapshot->appVersion;
    }

    if (!snapshot->gfeVersion.isEmpty()) {
        computer->gfeVersion = snapshot->gfeVersion;
    }
}

void prepareServerInformation(const HostConnectionInfoSnapshot& snapshot,
                              const QString& rtspSessionUrl,
                              PreparedServerInformation* prepared)
{
    LiInitializeServerInformation(&prepared->info);

    prepared->address = snapshot.address.address().toUtf8();
    prepared->appVersion = snapshot.appVersion.toUtf8();
    prepared->info.address = prepared->address.constData();
    qInfo() << "RTSP and media destination" << prepared->address;
    prepared->info.serverInfoAppVersion = prepared->appVersion.constData();
    prepared->info.serverCodecModeSupport = snapshot.serverCodecModeSupport;

    if (!snapshot.gfeVersion.isEmpty()) {
        prepared->gfeVersion = snapshot.gfeVersion.toUtf8();
        prepared->info.serverInfoGfeVersion = prepared->gfeVersion.constData();
    }

    if (!rtspSessionUrl.isEmpty()) {
        prepared->rtspSessionUrl = rtspSessionUrl.toUtf8();
        prepared->info.rtspSessionUrl = prepared->rtspSessionUrl.constData();
    }
}

} // namespace

// Called in a non-main thread
bool Session::startConnectionAsync(const ReconnectBudget* budget)
{
    bool enableGameOptimizations;
    if (m_Computer->isNvidiaServerSoftware) {
        // GFE will set all settings to 720p60 if it doesn't recognize
        // the chosen resolution. Avoid that by disabling SOPS when it
        // is not streaming a supported resolution.
        enableGameOptimizations = false;
        for (const NvDisplayMode &mode : std::as_const(m_Computer->displayModes)) {
            if (mode.width == m_StreamConfig.width &&
                    mode.height == m_StreamConfig.height) {
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Found host supported resolution: %dx%d",
                            mode.width, mode.height);
                enableGameOptimizations = m_Preferences->gameOptimizations;
                break;
            }
        }
    } else {
        // Always send SOPS to Sunshine because we may repurpose the
        // option to control whether the display mode is adjusted
        enableGameOptimizations = m_Preferences->gameOptimizations;
    }

    NvAddress directEndpoint;
#ifdef HAVE_EASYTIER
    if (!m_Computer->easyTierAddress.isNull()) {
        const EasyTier::Host host{ m_Computer->uuid, m_Computer->serverCert };
        // A monitor route is only a polling lease. Capture an independent
        // lease for this connection attempt before the monitor can stop
        // polling and release its route.
        auto route = EasyTier::current(host);
        if (!route)
            route = EasyTier::acquire(host);
        if (!route) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "EasyTier route disappeared before starting the stream");
            if (!budget)
                emit displayLaunchError(tr("The remote direct connection is no longer available."));
            return false;
        }

        m_DirectRoute = route;
        directEndpoint = route->endpoint;
    }
#endif
    // The UI can create Session before it finishes quitting a previous game.
    // Decide launch vs resume only from a fresh, authenticated response.
    auto verified = verifyStreamHost(m_Computer, directEndpoint, budget);
    if (!verified) {
        if (!budget)
            emit displayLaunchError(tr("Unable to verify a paired connection to this PC."));
        return false;
    }
    if (verified->currentGameId && verified->currentGameId != m_App.id) {
        if (!budget)
            emit displayLaunchError(tr(
                "Another application is running on the host. Quit it before starting this one."));
        return false;
    }
    m_Computer->update(*verified, true);
    auto hostConnectionInfo = captureHostConnectionInfoSnapshot(m_Computer);
    qInfo() << "Stream control HTTPS" << hostConnectionInfo.address.toString() << "HTTPS port"
            << hostConnectionInfo.httpsPort;
    const bool resumingSession = hostConnectionInfo.currentGameId != 0;

    QString rtspSessionUrl;

    // Resolve the HDR brightness profile for Foundation Sunshine. SDR white
    // is independent from the mastering-luminance tuple: the host needs it
    // even when peak/min/full-frame brightness uses host defaults or a manual
    // profile.
    float maxBrightness = 0, minBrightness = 0, maxAverageBrightness = 0;
    float detectedMaxBrightness = 0, detectedMinBrightness = 0;
    float detectedMaxAverageBrightness = 0, sdrWhiteBrightness = 0;
#ifdef Q_OS_WIN32
    if (m_StreamConfig.hdrMode != 0) {
        queryDisplayHdrBrightness(m_ClientDisplayName,
                                  detectedMaxBrightness,
                                  detectedMinBrightness,
                                  detectedMaxAverageBrightness,
                                  sdrWhiteBrightness);
    }
#endif
    switch (m_Preferences->hdrBrightnessMode) {
    case StreamingPreferences::HBM_MANUAL:
        maxBrightness = static_cast<float>(m_Preferences->hdrMaxBrightness);
        minBrightness = static_cast<float>(m_Preferences->hdrMinBrightness);
        maxAverageBrightness = static_cast<float>(m_Preferences->hdrMaxAverageBrightness);

        if (maxBrightness <= 0 || minBrightness < 0 ||
                maxAverageBrightness <= 0 || minBrightness > maxAverageBrightness ||
                maxAverageBrightness > maxBrightness) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Ignoring invalid manual HDR brightness profile: max=%.3f, min=%.6f, maxAverage=%.3f",
                        maxBrightness, minBrightness, maxAverageBrightness);
            maxBrightness = minBrightness = maxAverageBrightness = 0;
        }
        break;
    case StreamingPreferences::HBM_AUTO:
#ifdef Q_OS_WIN32
        maxBrightness = detectedMaxBrightness;
        minBrightness = detectedMinBrightness;
        maxAverageBrightness = detectedMaxAverageBrightness;
#endif
        break;
    case StreamingPreferences::HBM_HOST_DEFAULT:
    default:
        break;
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Video bitrate: %d kbps", m_StreamConfig.bitrate);

    try {
        NvHTTP http(hostConnectionInfo.address, hostConnectionInfo.httpsPort,
                    hostConnectionInfo.serverCert, hostConnectionInfo.useTrueUid, nullptr,
                    hostConnectionInfo.uuid);
        http.setReconnectBudget(budget);
        const QSize videoSize(m_StreamConfig.width, m_StreamConfig.height);
        const QSize unscaledResolution =
            m_BaseStreamResolution != videoSize ? m_BaseStreamResolution : QSize();
        RemoteStreamConfig remoteStreamConfig(
            m_Preferences->remoteResolution, m_Preferences->remoteResolutionWidth,
            m_Preferences->remoteResolutionHeight, m_Preferences->remoteFps,
            m_Preferences->remoteFpsRate, unscaledResolution.width(), unscaledResolution.height(),
            maxBrightness, minBrightness, maxAverageBrightness, sdrWhiteBrightness);
        m_LastClientSdrWhiteNits = sdrWhiteBrightness;
        http.startApp(resumingSession ? "resume" : "launch", !hostConnectionInfo.useTrueUid,
                      m_App.id, &m_StreamConfig, enableGameOptimizations,
                      m_Preferences->playAudioOnHost, m_InputHandler->getAttachedGamepadMask(),
                      !m_Preferences->multiController, rtspSessionUrl,
                      m_Preferences->screenCombinationMode, m_LaunchUseVdd, m_LaunchDisplayName,
                      remoteStreamConfig, hostConnectionInfo.physicalDisplayMode);

        try {
            updateHostConnectionInfoFromServerInfo(http.getServerInfo(NvHTTP::NVLL_NONE, true),
                                                   m_Computer,
                                                   &hostConnectionInfo,
                                                   resumingSession);
        } catch (const GfeHttpResponseException& e) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Failed to refresh server info after %s: %s",
                        resumingSession ? "resume" : "launch",
                        qPrintable(e.toQString()));
        } catch (const QtNetworkReplyException& e) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Failed to refresh server info after %s: %s",
                        resumingSession ? "resume" : "launch",
                        qPrintable(e.toQString()));
        }
    } catch (const GfeHttpResponseException& e) {
        if (!budget) {
            emit displayLaunchError(tr("Host returned error: %1").arg(e.toQString()));
        }
        return false;
    } catch (const QtNetworkReplyException& e) {
        if (!budget) {
            emit displayLaunchError(e.toQString());
        }
        return false;
    }

    PreparedServerInformation preparedHostInfo;
    if (budget && budget->stopped()) {
        return false;
    }
#ifdef HAVE_EASYTIER
    if (hostConnectionInfo.usesEasyTier) {
        const bool current = m_DirectRoute &&
                             m_DirectRoute->endpoint == hostConnectionInfo.address &&
                             m_DirectRoute->running();
        rtspSessionUrl = current ? m_DirectRoute->localRtspUrl(rtspSessionUrl) : QString();
        if (rtspSessionUrl.isEmpty()) {
            if (!budget)
                emit displayLaunchError(tr("The remote direct connection is no longer available."));
            return false;
        }
    }
#endif
    prepareServerInformation(hostConnectionInfo, rtspSessionUrl, &preparedHostInfo);

    if (m_Preferences->packetSize != 0) {
        // Override default packet size and remote streaming detection
        // NB: Using STREAM_CFG_AUTO will cap our packet size at 1024 for remote hosts.
        m_StreamConfig.streamingRemotely = STREAM_CFG_LOCAL;
        m_StreamConfig.packetSize = m_Preferences->packetSize;
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Using custom packet size: %d bytes",
                    m_Preferences->packetSize);
    }
    else {
        if (hostConnectionInfo.usesEasyTier) {
            m_StreamConfig.streamingRemotely = STREAM_CFG_REMOTE;
            m_StreamConfig.packetSize = 1024;
        } else {
            // Use 1392 byte video packets by default
            m_StreamConfig.packetSize = 1392;

            // getActiveAddressReachability() does network I/O, so we only attempt to check
            // reachability if we've already contacted the PC successfully.
            switch (m_Computer->getActiveAddressReachability()) {
            case NvComputer::RI_LAN:
                // This address is on-link, so treat it as a local address
                // even if it's not in RFC 1918 space or it's an IPv6 address.
                m_StreamConfig.streamingRemotely = STREAM_CFG_LOCAL;
                break;
            case NvComputer::RI_VPN:
                // It looks like our route to this PC is over a VPN, so cap at 1024 bytes.
                // Treat it as remote even if the target address is in RFC 1918 address space.
                m_StreamConfig.streamingRemotely = STREAM_CFG_REMOTE;
                m_StreamConfig.packetSize = 1024;
                break;
            default:
                // If we don't have reachability info, let moonlight-common-c decide.
                m_StreamConfig.streamingRemotely = STREAM_CFG_AUTO;
                break;
            }
        }
    }

    // A reconnect reuses callbacks that moonlight-common-c already filled in
    prepareVideoCallbacksForConnection(&m_VideoCallbacks);

    if (budget && budget->stopped()) {
        return false;
    }
    int err = LiStartConnection(&preparedHostInfo.info, &m_StreamConfig, &k_ConnCallbacks,
                                &m_VideoCallbacks, &m_AudioCallbacks,
                                NULL, 0, NULL, 0);
    if (err != 0) {
        // We already displayed an error dialog in the stage failure
        // listener.
        return false;
    }

    if (m_InputHandler != nullptr) {
        const int cursorResult =
            LiSetCursorMode(m_InputHandler->getLocalCursorMode());
        if (cursorResult != LI_CURSOR_MODE_OK &&
            cursorResult != LI_CURSOR_MODE_ERR_UNSUPPORTED) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Failed to set initial local cursor mode: %d",
                        cursorResult);
        }
    }

    emit connectionStarted();
#ifdef HAVE_EASYTIER
    if (m_DirectRoute && budget == nullptr) {
        // The toast window lives on the UI thread; this runs on the connection
        // thread. Say once per launch which path the stream is taking.
        QMetaObject::invokeMethod(
            this,
            [this] {
                showStreamingToast(tr("Streaming over the remote direct connection."), 3000);
            },
            Qt::QueuedConnection);
    }
#endif
    m_AbrCurrentBitrateKbps->store(negotiatedBitrateKbps());
    startSunshineAbr(budget);
    startFileMappingUxProbe();
    startFileMappingSmokeProbe();
    if (m_Preferences->enableMicrophone) {
        // Use the deferred mic toggle mechanism instead of QueuedConnection to avoid
        // heap corruption when creating QAudioSource within nested event loops (processEvents).
        m_PendingMicToggle = true;
    }
    return true;
}

void Session::flushWindowEvents()
{
    // Pump events to ensure all pending OS events are posted
    SDL_PumpEvents();

    // Insert a barrier to discard any additional window events.
    // We don't use SDL_FlushEvent() here because it could cause
    // important events to be lost.
    m_FlushingWindowEventsRef++;

    // This event will cause us to set m_FlushingWindowEvents back to false.
    SDL_Event flushEvent = {};
    flushEvent.type = SDL_USEREVENT;
    flushEvent.user.code = SDL_CODE_FLUSH_WINDOW_EVENT_BARRIER;
    pushEventOrWarn(flushEvent);
}

void Session::setShouldExit(bool quitHostApp)
{
    // If the caller has explicitly asked us to quit the host app,
    // override whatever the preferences say and do it. If the
    // caller doesn't override to force quit, let the preferences
    // dictate what we do.
    if (quitHostApp) {
        m_Preferences->quitAppAfter = true;
    }

    m_ShouldExit = true;
}

void Session::start()
{
    // Startup warnings can leave a gap after initialize(). Another instance
    // may have changed this host's password while they were displayed.
    if (!m_StreamLock->authorized()) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        emit displayLaunchError(tr("The stream lock changed. Start the stream again."));
        emit sessionFinished(0);
        emit readyForDeletion();
        return;
    }

    // Wait for any old session to finish cleanup
    s_ActiveSessionSemaphore.acquire();

    // We're now active
    s_ActiveSession = this;

#ifndef STEAM_LINK
    // Construct the clipboard sync helper process before the control receive
    // thread can possibly invoke clClipboardData(). Host frames are queued by
    // ClipboardHelperClient and flushed from the SDL loop.
    if (m_ClipboardHelper == nullptr) {
        m_ClipboardHelper = new ClipboardHelperClient(m_Computer, this);
        m_ClipboardHelper->start();
    }
#endif

    bool enablePhysicalDualSenseHaptics = false;
    k_ConnCallbacks.ds5HapticsPcm = nullptr;
    k_ConnCallbacks.ds5HapticsIrV2 = nullptr;
    LiSetDs5HapticsStateCallback(nullptr);
    LiSetDs5OutputExtensionCallback(nullptr);
    LiSetDs5PadAudioOffer(LI_DS5_PAD_AUDIO_OFF);
    if (m_Preferences->dualSenseHapticsMode == StreamingPreferences::DSHM_PHYSICAL) {
#ifdef HAVE_PHYSICAL_DS5_HAPTICS
        enablePhysicalDualSenseHaptics = true;
        k_ConnCallbacks.ds5HapticsPcm = Session::clDs5HapticsPcm;
#if SDL_VERSION_ATLEAST(2, 0, 16)
        LiSetDs5HapticsStateCallback(Session::clDs5HapticsState);
        LiSetDs5OutputExtensionCallback(Session::clDs5OutputExtension);
        LiSetDs5PadAudioOffer(LI_DS5_PAD_AUDIO_PCM);
#endif
        DualSenseHapticsRenderer::setBluetoothGain(m_Preferences->dualSenseBtHapticsGain / 100.0f);
        if (m_DualSenseHapticsRenderer == nullptr) {
            m_DualSenseHapticsRenderer =
                new DualSenseHapticsRenderer(DualSenseHapticsRenderer::Mode::Physical);
        }
#else
        emitLaunchWarning(tr("Physical DualSense haptics is only available on Windows in this build."));
#endif
    }
    else {
#ifdef Q_OS_MACOS
        if (m_DualSenseHapticsRenderer == nullptr) {
            m_DualSenseHapticsRenderer =
                new DualSenseHapticsRenderer(DualSenseHapticsRenderer::Mode::Emulated);
        }
#endif
        k_ConnCallbacks.ds5HapticsIrV2 = Session::clDs5HapticsIrV2;
    }

    // Initialize the gamepad code with the effective (post-preflight) capability.
    // NB: m_InputHandler must be initialized before starting the connection.
    m_InputHandler = new SdlInputHandler(*m_Preferences, m_StreamConfig.width,
                                         m_StreamConfig.height, enablePhysicalDualSenseHaptics);
    m_InputHandler->setMouseModeShortcutHintShown(m_MouseModeLaunchHintShown ||
                                                  m_Preferences->mouseModeShortcutHintShown);
    updateDualSenseHapticsControllerTarget();

    // Kick off the async connection thread then return to the caller to pump the event loop
    auto thread = new AsyncConnectionStartThread(this);
    QObject::connect(thread, &QThread::finished, this, &Session::exec);
    QObject::connect(thread, &QThread::finished, thread, &QThread::deleteLater);
    thread->start();
}

void Session::interrupt()
{
    // Stop any connection in progress
    LiInterruptConnection();

    // Inject a quit event to our SDL event loop
    SDL_Event event;
    event.type = SDL_QUIT;
    event.quit.timestamp = SDL_GetTicks();
    pushEventOrWarn(event);
}

#ifdef Q_OS_WIN32
float Session::queryDisplaySdrWhiteNits(const QString& displayName, bool logFailures)
{
    if (displayName.isEmpty()) {
        return 0.0f;
    }

    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    LONG status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,
                                               &pathCount, &modeCount);
    if (status != ERROR_SUCCESS) {
        if (!logFailures) {
            return 0.0f;
        }
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "GetDisplayConfigBufferSizes() failed for SDR white query: %ld",
                    status);
        return 0.0f;
    }

    // The topology can change between sizing and querying. Retry once with
    // fresh buffer sizes if Windows reports an insufficient buffer.
    for (int attempt = 0; attempt < 2; attempt++) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        UINT32 queriedPathCount = pathCount;
        UINT32 queriedModeCount = modeCount;
        status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,
                                    &queriedPathCount, paths.data(),
                                    &queriedModeCount, modes.data(), nullptr);
        if (status == ERROR_INSUFFICIENT_BUFFER) {
            status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,
                                                  &pathCount, &modeCount);
            if (status == ERROR_SUCCESS) {
                continue;
            }
        }
        if (status != ERROR_SUCCESS) {
            if (!logFailures) {
                return 0.0f;
            }
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "QueryDisplayConfig() failed for SDR white query: %ld",
                        status);
            return 0.0f;
        }

        paths.resize(queriedPathCount);
        for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName = {};
            sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            sourceName.header.size = sizeof(sourceName);
            sourceName.header.adapterId = path.sourceInfo.adapterId;
            sourceName.header.id = path.sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&sourceName.header) != ERROR_SUCCESS ||
                    displayName.compare(QString::fromWCharArray(sourceName.viewGdiDeviceName),
                                        Qt::CaseInsensitive) != 0) {
                continue;
            }

            DISPLAYCONFIG_SDR_WHITE_LEVEL whiteLevel = {};
            whiteLevel.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            whiteLevel.header.size = sizeof(whiteLevel);
            whiteLevel.header.adapterId = path.targetInfo.adapterId;
            whiteLevel.header.id = path.targetInfo.id;
            status = DisplayConfigGetDeviceInfo(&whiteLevel.header);
            if (status != ERROR_SUCCESS) {
                if (!logFailures) {
                    return 0.0f;
                }
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "DisplayConfigGetDeviceInfo(SDR_WHITE_LEVEL) failed for %s: %ld",
                            qPrintable(displayName), status);
                return 0.0f;
            }

            // Windows stores this as a fixed-point multiplier where 1000 is
            // the standard 80-nit SDR white level.
            const float nits = static_cast<float>(whiteLevel.SDRWhiteLevel) * 80.0f / 1000.0f;
            if (nits < 50.0f || nits > 1000.0f) {
                if (!logFailures) {
                    return 0.0f;
                }
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Ignoring out-of-range SDR white level for %s: %.1f nits",
                            qPrintable(displayName), nits);
                return 0.0f;
            }
            return nits;
        }

        if (logFailures) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Unable to map display %s to an active DisplayConfig path",
                        qPrintable(displayName));
        }
        return 0.0f;
    }

    return 0.0f;
}

void Session::queryDisplayHdrBrightness(const QString& preferredDisplayName,
                                        float& maxNits, float& minNits,
                                        float& maxFullNits, float& sdrWhiteNits)
{
    using Microsoft::WRL::ComPtr;

    maxNits = 0;
    minNits = 0;
    maxFullNits = 0;
    sdrWhiteNits = 0;

    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory))) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Failed to create DXGI factory for brightness query");
        return;
    }

    struct DisplayBrightness {
        QString name;
        float maxNits = 0;
        float minNits = 0;
        float maxFullNits = 0;
        bool hdr = false;

        bool isValid() const { return !name.isEmpty(); }
    } preferred, firstHdr, firstDisplay;

    // Prefer the display that owns the launch UI. If it cannot be matched,
    // retain the previous behavior of selecting the first HDR display.
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT adapterIdx = 0; SUCCEEDED(factory->EnumAdapters1(adapterIdx, &adapter)); adapterIdx++) {
        ComPtr<IDXGIOutput> output;
        for (UINT outputIdx = 0; SUCCEEDED(adapter->EnumOutputs(outputIdx, &output)); outputIdx++) {
            ComPtr<IDXGIOutput6> output6;
            if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), (void**)&output6))) {
                DXGI_OUTPUT_DESC1 desc1;
                if (SUCCEEDED(output6->GetDesc1(&desc1))) {
                    DisplayBrightness candidate;
                    candidate.name = QString::fromWCharArray(desc1.DeviceName);
                    candidate.maxNits = desc1.MaxLuminance;
                    candidate.minNits = desc1.MinLuminance;
                    candidate.maxFullNits = desc1.MaxFullFrameLuminance;
                    candidate.hdr = desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;

                    if (!firstDisplay.isValid()) {
                        firstDisplay = candidate;
                    }
                    if (candidate.hdr && !firstHdr.isValid()) {
                        firstHdr = candidate;
                    }
                    if (!preferredDisplayName.isEmpty() &&
                            candidate.name.compare(preferredDisplayName,
                                                   Qt::CaseInsensitive) == 0) {
                        preferred = candidate;
                    }
                }
            }
            output.Reset();
        }
        adapter.Reset();
    }

    const DisplayBrightness selected = preferred.isValid() ? preferred :
                                       (firstHdr.isValid() ? firstHdr : firstDisplay);
    if (selected.isValid()) {
        maxNits = selected.maxNits;
        minNits = selected.minNits;
        maxFullNits = selected.maxFullNits;
        sdrWhiteNits = queryDisplaySdrWhiteNits(selected.name);
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Client display brightness (%s): max=%.1f nits, min=%.4f nits, maxFull=%.1f nits, SDR white=%.1f nits (HDR: %s)",
                    qPrintable(selected.name), maxNits, minNits, maxFullNits,
                    sdrWhiteNits, selected.hdr ? "yes" : "no");
    } else {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "No display brightness information available");
    }
}
#endif

// 加载页退场淡幕的时长上限，比 StreamSegue.qml 里那条 340ms 动画留一点余量。
// 两边要一起改。
static const int k_StreamEnterVeilMs = 380;

// 等全屏切换完成的兜底超时。macOS 的全屏动画约 0.5~0.7s，取个宽松上限；
// 万一平台不发 SIZE_CHANGED，也不能让界面窗口一直留着。
static const Uint32 k_FullScreenEntryTimeoutMs = 1200;

void Session::exec()
{

    // If the connection failed, clean up and abort the connection.
    if (!m_AsyncConnectionSuccess) {
        if (m_ClipboardHelper != nullptr) {
            stopClipboardHelper();
        }
        if (m_DualSenseHapticsRenderer != nullptr) {
            m_DualSenseHapticsRenderer->setControllerTarget(-1);
        }
        stopControllerRumbleAtConnectionBoundary(m_InputHandler);
        delete m_InputHandler;
        m_InputHandler = nullptr;
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        QThreadPool::globalInstance()->start(new DeferredSessionCleanupTask(this));
        // Release the forwarded USB device with the stream, not with the Session.
        teardownUsbTunnel();
        return;
    }

    if (m_ClipboardHelper != nullptr) {
        m_ClipboardHelper->updateHostContext();
    }

    // Pump the Qt event loop one last time before we create our SDL window
    // This is sometimes necessary for the QML code to process any signals
    // we've emitted from the async connection thread.
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    QCoreApplication::sendPostedEvents();

    int x, y, width, height;
    getWindowDimensions(x, y, width, height);

    // 全屏会话：让串流窗口从 Qt 界面窗口所在的位置和尺寸起步。
    //
    // getWindowDimensions() 给的是「屏幕居中 + 串流分辨率」，那是退出全屏之后
    // 该有的窗口大小，但拿它当全屏动画的起点就不对了 —— 系统会从一个和刚才那个
    // 界面窗口毫无关系的矩形开始放大，看起来像凭空弹出一个空窗口再被撑大。
    // 用界面窗口自己的 frame 起步，动画读起来就是「刚才那个窗口变成了全屏」。
    //
    // 这里只改初始创建；运行中用快捷键退出全屏时走的是 toggleFullscreen()
    // 里的那次 getWindowDimensions()，恢复的仍然是串流分辨率大小。
    if (m_IsFullScreen && m_QtWindow != nullptr) {
        const QRect creationGeometry = qtWindowCreationGeometryForSdl(m_QtWindow);
        if (creationGeometry.isValid()) {
            x = creationGeometry.x();
            y = creationGeometry.y();
            width = creationGeometry.width();
            height = creationGeometry.height();
        }
    }

    // 让加载页的退场动画真正跑完，再去创建串流窗口。
    //
    // connectionStarted 和 exec() 是同一批投递到主线程的信号，所以那个 340ms 的
    // 淡幕动画实际上拿不到任何主循环时间 —— 幕从来没黑下来过，SDL 窗口就直接盖在
    // 加载页上，观感是硬切。这里主动把主循环喂满一段时间让它跑完。
    //
    // 必须在这儿做完：exec() 往下就进 SDL 事件循环了，那之后 Qt 的定时器和队列信号
    // 只在串流覆盖层可见时才会被 pump，QML 侧再也等不到机会。
    if (m_QtWindow != nullptr) {
        QElapsedTimer veilTimer;
        veilTimer.start();
        while (veilTimer.elapsed() < k_StreamEnterVeilMs) {
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            SDL_Delay(4);
        }
    }

#ifdef STEAM_LINK
    // We need a little delay before creating the window or we will trigger some kind
    // of graphics driver bug on Steam Link that causes a jagged overlay to appear in
    // the top right corner randomly.
    SDL_Delay(500);
#endif

    // Request at least 8 bits per color for GL
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);

    // Disable depth and stencil buffers
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

    // We always want a resizable window with High DPI enabled
    Uint32 defaultWindowFlags = SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE;

    // If we're starting in windowed mode and the Moonlight GUI is maximized or
    // minimized, match that with the streaming window.
    if (!m_IsFullScreen && m_QtWindow != nullptr) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
        // Qt 5.10+ can propagate multiple states together
        if (m_QtWindow->windowStates() & Qt::WindowMaximized) {
            defaultWindowFlags |= SDL_WINDOW_MAXIMIZED;
        }
        if (m_QtWindow->windowStates() & Qt::WindowMinimized) {
            defaultWindowFlags |= SDL_WINDOW_MINIMIZED;
        }
#else
        // Qt 5.9 only supports a single state at a time
        if (m_QtWindow->windowState() == Qt::WindowMaximized) {
            defaultWindowFlags |= SDL_WINDOW_MAXIMIZED;
        }
        else if (m_QtWindow->windowState() == Qt::WindowMinimized) {
            defaultWindowFlags |= SDL_WINDOW_MINIMIZED;
        }
#endif
    }

    // We use only the computer name on macOS to match Apple conventions where the
    // app name is featured in the menu bar and the document name is in the title bar.
#ifdef Q_OS_DARWIN
    const QString windowTitle = m_Computer->name;
#else
    const QString windowTitle = m_Computer->name + " - Moonlight";
#endif
    const std::string windowName = windowTitle.toStdString();

    bool attemptedQtWaylandWindow = false;
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
    if (WaylandQtSdlBridge::isNativeWayland() &&
        strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
        attemptedQtWaylandWindow = true;
        const Qt::WindowStates initialStates =
            m_QtWindow != nullptr ? m_QtWindow->windowStates() : Qt::WindowNoState;
        m_WaylandStreamWindow = WaylandQtSdlBridge::createStreamWindow(
            windowTitle, QRect(x, y, width, height),
            m_QtWindow != nullptr ? m_QtWindow->screen() : nullptr, initialStates, m_IsFullScreen);
        m_Window =
            WaylandQtSdlBridge::wrapStreamWindow(m_WaylandStreamWindow, m_WaylandPreferVulkan);
    } else
#endif
    {
        m_Window = SDL_CreateWindow(windowName.c_str(), x, y, width, height,
                                    defaultWindowFlags | StreamUtils::getPlatformWindowFlags());
        if (!m_Window) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "SDL_CreateWindow() failed with platform flags: %s", SDL_GetError());

            m_Window =
                SDL_CreateWindow(windowName.c_str(), x, y, width, height, defaultWindowFlags);
        }
    }

    if (!m_Window) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s failed: %s",
                     attemptedQtWaylandWindow ? "Wrapping the Qt Wayland stream surface"
                                              : "SDL_CreateWindow()",
                     SDL_GetError());

        delete m_WaylandStreamWindow;
        m_WaylandStreamWindow = nullptr;
        if (m_ClipboardHelper != nullptr) {
            stopClipboardHelper();
        }
        if (m_DualSenseHapticsRenderer != nullptr) {
            m_DualSenseHapticsRenderer->setControllerTarget(-1);
        }
        stopControllerRumbleAtConnectionBoundary(m_InputHandler);
        delete m_InputHandler;
        m_InputHandler = nullptr;
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        QThreadPool::globalInstance()->start(new DeferredSessionCleanupTask(this));
        return;
    }

    m_InputHandler->setWindow(m_Window, false);
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
    syncWaylandSdlWindowState();
#endif

    QSvgRenderer svgIconRenderer(QString(":/res/moonlight.svg"));
    QImage svgImage(ICON_SIZE, ICON_SIZE, QImage::Format_RGBA8888);
    svgImage.fill(0);

    QPainter svgPainter(&svgImage);
    svgIconRenderer.render(&svgPainter);
    SDL_Surface* iconSurface = SDL_CreateRGBSurfaceWithFormatFrom((void*)svgImage.constBits(),
                                                                  svgImage.width(),
                                                                  svgImage.height(),
                                                                  32,
                                                                  4 * svgImage.width(),
                                                                  SDL_PIXELFORMAT_RGBA32);
#ifndef Q_OS_DARWIN
    // Other platforms seem to preserve our Qt icon when creating a new window.
    if (iconSurface != nullptr) {
        // This must be called before entering full-screen mode on Windows
        // or our icon will not persist when toggling to windowed mode
        SDL_SetWindowIcon(m_Window, iconSurface);
    }
#endif

    // Update the window display mode based on our current monitor
    // for if/when we enter full-screen mode.
    updateOptimalWindowDisplayMode();

    // Enter full screen if requested
    const bool awaitingFullScreenEntry =
        m_IsFullScreen && m_WaylandStreamWindow == nullptr && setSdlWindowFullscreen(true);

    // 串流窗口就位之后才隐藏界面窗口。
    //
    // 以前这件事在 QML 的退场动画末尾做（hideForStreaming），时机太早：macOS 上
    // 全屏窗口会切进一个新的 Space，界面窗口一旦提前藏掉，旧 Space 在整个切换动画
    // 期间露出来的就是桌面。留着它（上面盖着那层已经全黑的幕）观感是连续的。
    //
    // 但也不能在这儿就藏：SDL_SetWindowFullscreen() 在 macOS 上是异步的，它在 Cocoa
    // 的 toggleFullScreen: 动画一开始就返回，那会儿旧 Space 还在往外滑。所以这里只
    // 登记一个截止时间，真正的隐藏交给事件循环 —— 收到 SIZE_CHANGED（Cocoa 在全屏
    // 切换结束后才发）就藏，收不到就等超时兜底。
    //
    // 由 C++ 来做是因为 QML 等不到通知：往下就进 SDL 事件循环了，那之后 Qt 的队列
    // 信号和定时器只在串流覆盖层可见时才会被 pump。
    Uint32 qtWindowHideDeadline = 0;
    if (m_QtWindow != nullptr) {
        if (awaitingFullScreenEntry) {
            qtWindowHideDeadline = SDL_GetTicks() + k_FullScreenEntryTimeoutMs;
        }
        else {
            // 没有全屏切换要等：窗口化会话，或者上面那次请求失败了。
            // 失败也照样藏 —— 界面窗口在串流期间没有任何作用，留着它只会把一张
            // 停在加载页的窗口压在串流窗口后面。
            m_QtWindow->setVisible(false);
        }
    }

    bool needsFirstEnterCapture = false;
    bool needsPostDecoderCreationCapture = false;
#ifdef HAVE_PYROWAVE
    int lastReportedPyrowaveFormat = 0;
#endif

    // Avoid capturing the mouse initially for windowed relative mode.
    // We still capture in windowed absolute mode because it doesn't
    // constrain the motion of the cursor. This allows the user to
    // easily reposition or resize the window.
    if (m_IsFullScreen || StreamingPreferences::isAbsoluteMouseMode(m_Preferences->mouseMode)) {
        // HACK: For Wayland, we wait until we get the first SDL_WINDOWEVENT_ENTER
        // event where it seems to work consistently on GNOME. For other platforms,
        // especially where SDL may call SDL_RecreateWindow(), we must only capture
        // after the decoder is created.
        if (strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
            // Native Wayland: Capture on SDL_WINDOWEVENT_ENTER
            needsFirstEnterCapture = true;
        }
        else {
            // X11/XWayland: Capture after decoder creation
            needsPostDecoderCreationCapture = true;
        }
    }

    // Disable the screen saver if requested
    if (m_Preferences->keepAwake) {
        SDL_DisableScreenSaver();
    }

    // Hide Qt's fake mouse cursor on EGLFS systems
    if (QGuiApplication::platformName() == "eglfs") {
        QGuiApplication::setOverrideCursor(QCursor(Qt::BlankCursor));
    }

    // Set timer resolution to 1 ms on Windows for greater
    // sleep precision and more accurate callback timing.
    SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, "1");

    int currentDisplayIndex =
        m_WaylandStreamWindow != nullptr ? -1 : SDL_GetWindowDisplayIndex(m_Window);

    // Now that we're about to stream, any SDL_QUIT event is expected
    // unless it comes from the connection termination callback where
    // (m_UnexpectedTermination is set back to true).
    m_UnexpectedTermination = false;

    // Start rich presence to indicate we're in game
    RichPresenceManager presence(*m_Preferences, m_App.name);

    // Toggle the stats overlay if requested by the user
    // applyPerfStatsPreferences() updates both the themed stats bar and the
    // legacy fallback overlay from the same runtime preference.

    // Initialize mouse state for menu
    m_WasCapturedBeforeMenu = false;

    // Create Qt-based overlay menu panel (rendered by OS compositor, not D3D11)
    const OverlayWindowMode overlayWindowMode = m_WaylandStreamWindow != nullptr
                                                    ? OverlayWindowMode::WaylandSubsurface
                                                    : OverlayWindowMode::Detached;
    m_MenuPanel = new OverlayMenuPanel(m_WaylandStreamWindow, overlayWindowMode,
                                       WMUtils::isRunningDesktopEnvironment(), m_Shortcuts.text);
    SystemVolume::attach(m_MenuPanel);
    m_MenuPanel->setPlaybackVolume(m_PlaybackVolume.load(std::memory_order_relaxed));
    m_MenuPanel->updateStatsCompactState(m_Preferences->perfStatsCompact);
    connect(m_MenuPanel, &OverlayMenuPanel::playbackVolumeChanged, this,
            [this](int volume) { m_PlaybackVolume.store(volume, std::memory_order_relaxed); });
    m_MenuButton = nullptr;
    m_Toast = new OverlayToast(m_WaylandStreamWindow, overlayWindowMode);
    const bool supportsSeparateStatsWindow =
        QGuiApplication::platformName() != QStringLiteral("eglfs");
    m_PerfStatsBarRequested.store(m_Preferences->showPerformanceOverlay, std::memory_order_relaxed);
    m_PerfStatsBarHasSample = false;
    if (supportsSeparateStatsWindow) {
        m_PerfStatsBar = new OverlayStatsBar(m_WaylandStreamWindow, overlayWindowMode);
#ifdef Q_OS_WIN32
        SDL_AddEventWatch(watchStatsBarMove, this);
#endif
        // 统计条一旦拿到结构化采样，旧文字覆盖层就不再显示，避免两条叠在一起
        connect(m_PerfStatsBar, &OverlayStatsBar::sampleReceived, this, [this]() {
            m_PerfStatsBarHasSample = true;
            applyPerfStatsPreferences();
        });
    } else {
        // EGLFS is a single-window platform plugin. Keep the legacy renderer
        // overlay rather than creating an unsupported second QWindow.
        m_OverlayManager.setOverlayState(Overlay::OverlayDebug,
                                         m_Preferences->showPerformanceOverlay);
    }
    applyPerfStatsPreferences();
    for (const auto& toast : std::exchange(m_PendingStreamingToasts, {})) {
        showStreamingToast(toast.first, toast.second);
    }
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
    // Developer-only harness: Session supplies integration callbacks while
    // the test class owns the panel, picker, replay scheduler, and cleanup.
    m_StylusReplayTest = std::make_unique<StylusReplayTest>(
            m_Window,
            [this](const QString& message, int durationMs) {
                showStreamingToast(message, durationMs);
            },
            [this]() {
                restoreCaptureAfterStylusReplayPanel();
            });
#endif
    m_MenuPanel->setActionCallback([this](OverlayMenuPanel::MenuAction action) {
        dispatchQtMenuAction(action);
    });
    m_MenuPanel->setRemoteUsbDeviceCallback([this](const QString& deviceId) {
        startRemoteUsb(deviceId);
    });
    m_MenuPanel->setRemoteUsbReleaseCallback([this] {
        stopRemoteUsb();
    });
    m_MenuPanel->setBitrateChangeCallback([this](int bitrateKbps) {
        m_Preferences->setBitrateForCodec(m_ActiveVideoFormat == VIDEO_FORMAT_PYROWAVE,
                                          bitrateKbps);
        m_Preferences->save();
        // Applied asynchronously; the toast confirms the value the host
        // actually accepted (see startRuntimeBitrateWorker()).
        requestRuntimeBitrateChange(bitrateKbps);
    });
    updateRemoteUsbMenuState();
    m_MenuPanel->setCloseCallback([this]() {
        m_Preferences->savePlaybackVolume(m_PlaybackVolume.load(std::memory_order_relaxed));
        // Record close timestamp for edge-trigger debounce
        m_MenuCloseTicks = SDL_GetTicks();

        // Restore mouse capture after menu closes
        // Note: for actions that change window state (fullscreen, minimize),
        // we defer capture restoration to after the action completes.
        // See dispatchQtMenuAction() for those cases.
        if (m_WasCapturedBeforeMenu && !m_DeferCaptureRestore) {
            if (isStreamingWindowVisible()) {
                m_InputHandler->setCaptureActive(true);
            }
            m_WasCapturedBeforeMenu = false;
        }

        syncQtOverlayWindowsWithSdlWindowState();

        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Qt overlay menu closed, capture %s",
                    m_DeferCaptureRestore ? "deferred" : "restored");
    });

    // Keep a hidden button ready so placement can switch during a stream
    // without creating a window from inside an input callback.
#ifdef Q_OS_DARWIN
    m_MacQtEventPumpInputGuard =
            std::make_unique<MacQtEventPumpInputGuard>(m_Window);
#endif
    m_MenuButton = new OverlayMenuButton(m_WaylandStreamWindow, overlayWindowMode);
#ifdef Q_OS_DARWIN
    if (m_MacNotchSpace) {
        m_MacNotchSpace->setOverlayWindows(m_MenuButton, m_MenuPanel, m_Toast, m_PerfStatsBar);
    }
#endif
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
    m_MenuButton->setEventWakeCallback([]() {
        SDL_Event wakeEvent = {};
        wakeEvent.type = SDL_USEREVENT;
        wakeEvent.user.code = SDL_CODE_PROCESS_QT_OVERLAY_EVENTS;
        pushEventOrWarn(wakeEvent);
    });
#endif
    m_MenuButton->setClickCallback([this](const QPoint& globalPosition,
                                          bool closeWhenPointerOutside) {
        showQtOverlayMenu(globalPosition, closeWhenPointerOutside);
    });

    // The first renderer determines whether the video is stretched. Place the
    // button once input and rendering agree on the visible video region.

    // Switch to async logging mode when we enter the SDL loop
    StreamUtils::enterAsyncLoggingMode();

    // Hijack this thread to be the SDL main thread. Pump Qt periodically only
    // while transient streaming UI is active; clipboard sync runs in a helper
    // process with its own Qt event loop and is serviced via pipe polling below.
    constexpr Uint32 QT_UI_EVENT_PUMP_INTERVAL_MS = 10;
    Uint32 lastQtEventPumpTicks = 0;
    auto qtUiNeedsEventProcessing = [this]() {
        // The floating button remains visible for the entire stream. Treating
        // visibility as active Qt work forces this SDL loop to wake and drain
        // all Qt events every 10 ms even while the button is idle, which can
        // delay input and video processing.
        // Remote USB 转发的 queued 工作投递在本线程（helper spawn 的
        // worker-finished lambda、tunnel 状态通知、helper stderr 排水），
        // 而本循环已取代 app.exec()、只在返回 true 时泵事件：转发存续期间
        // 必须保持泵转，否则 helper 无法启动、日志会写满 stderr 管道把
        // moonlight-usbd 卡死、tunnel 的 forwarding/finished 通知也收不到。
        // 隧道的数据面跑在自己的 IO 线程（usbforwardingtunnel.cpp），不依赖
        // 本泵——1000Hz 鼠标的 URB 洪流不再与输入处理争抢本线程。
        // Qt owns the native Wayland toplevel and must continuously process
        // configure, input, and close events for the surface imported by SDL.
        return m_WaylandStreamWindow != nullptr ||
               m_PerfSampleQueued.load(std::memory_order_acquire) ||
               // 统计条的 update() 是异步重绘，要等 paintOverlay 跑完才不需要再泵。
               (m_PerfStatsBar && m_PerfStatsBar->needsEventProcessing()) ||
               (m_MenuPanel && m_MenuPanel->needsEventProcessing()) ||
               (m_MenuButton && m_MenuButton->needsEventProcessing()) ||
               (m_Toast && m_Toast->needsEventProcessing()) || m_UsbCapabilityPending ||
               m_UsbLocalServer != nullptr || m_UsbTunnel != nullptr ||
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
               (m_StylusReplayTest && m_StylusReplayTest->isPanelVisible());
#else
               false;
#endif
    };
    auto processQtEventsDuringStream = [this, &lastQtEventPumpTicks,
                                        &qtUiNeedsEventProcessing](bool force = false) {
        if (!qtUiNeedsEventProcessing()) {
            return;
        }

        const Uint32 now = SDL_GetTicks();
        if (!force && now - lastQtEventPumpTicks < QT_UI_EVENT_PUMP_INTERVAL_MS) {
            return;
        }
        lastQtEventPumpTicks = now;
        if (m_MenuButton) {
            // Clear before processing so an update requested from inside a Qt
            // handler remains pending and schedules a second pass.
            m_MenuButton->beginEventProcessing();
        }
        if (m_Toast) {
            m_Toast->beginEventProcessing();
        }
        processQtOverlayEvents();
        if (m_MenuButton) {
            m_MenuButton->finishEventProcessing();
        }
    };

#ifdef Q_OS_WIN
    StreamFileDrop batch;
    quint32 dropGeneration = 0;
    QJsonObject dropStatus;
    bool dropBusy = false;
    const auto dropCommand = [this](QJsonObject cmd) {
        return m_ClipboardHelper && m_ClipboardHelper->sendDropCommand(
                                        QJsonDocument(cmd).toJson(QJsonDocument::Compact));
    };
    const auto dropText = [this](QString reason) {
        if (reason == "unauthorized" || reason == "disabled")
            return tr("Allow this device in the host's inbox settings.");
        if (reason == "panel_offline")
            return tr("Open Foundation Panel on the host.");
        if (reason == "busy")
            return tr("Another transfer is in progress.");
        if (reason == "directory")
            return tr("Compress folders before sending.");
        if (reason == "changed")
            return tr("File changed. Drop it again.");
        if (reason == "unknown")
            return tr("Save unconfirmed. Check the host inbox first.");
        if (reason == "disk_full")
            return tr("Not enough space in the host inbox.");
        if (reason == "unsupported")
            return tr("Host does not support file drops.");
        if (reason == "clipboard_sync_disabled")
            return tr("Enable clipboard and file sync.");
        if (reason == "queued")
            return tr("Queued");
        if (reason == "receiving")
            return tr("Receiving");
        if (reason == "committing")
            return tr("Confirming save");
        if (reason == "saved")
            return tr("Saved");
        if (reason == "cancelled")
            return tr("Cancelled");
        if (reason == "failed")
            return tr("Failed");
        if (reason == "skipped")
            return tr("Skipped");
        if (reason == "limit")
            return tr("File count or size exceeds the host limit.");
        if (reason == "not_local")
            return tr("Choose a file on a local drive.");
        if (reason == "link")
            return tr("Links and offline files cannot be sent.");
        if (reason == "gone")
            return tr("The source is missing or unreadable.");
        if (reason == "invalid_name")
            return tr("This filename is not supported.");
        if (reason == "write_failed")
            return tr("The host could not save this file.");
        if (reason == "unsafe_directory")
            return tr("Check the host inbox folder.");
        if (reason == "transfer_failed")
            return tr("File transfer failed.");
        if (reason == "expired")
            return tr("The transfer session expired.");
        if (reason == "no_session")
            return tr("A unique active stream is required.");
        if (reason == "rejected")
            return tr("The host rejected the transfer.");
        if (reason == "invalid_manifest")
            return tr("The host rejected the file list.");
        if (reason == "conflict")
            return tr("The transfer request conflicts with an existing one.");
        return reason.isEmpty() ? QString() : tr("File transfer failed.");
    };
    // The stream loop normally polls the helper. Keep that work on this same
    // thread while the Qt dialog runs its own event loop.
    const auto inboxDialog = [this](const QString& text, const QString& cancel,
                                    const QString& accept, bool retry) {
        QMessageBox box;
        box.setWindowTitle(QStringLiteral("Foundation Inbox"));
        box.setTextFormat(Qt::PlainText);
        box.setText(text);
        box.setWindowFlag(Qt::WindowStaysOnTopHint);
        auto* close = box.addButton(cancel, QMessageBox::RejectRole);
        auto* next = box.addButton(accept, QMessageBox::AcceptRole);
        auto* again =
            retry ? box.addButton(tr("Retry this file"), QMessageBox::ActionRole) : nullptr;
        box.setEscapeButton(close);
        box.setDefaultButton(close);
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &box, [this, &box] {
            if (m_ConnectionInterrupted || !m_ClipboardHelper) {
                box.reject();
                return;
            }
            m_ClipboardHelper->processPendingMessages();
        });
        poll.start(50);
        box.exec();
        return box.clickedButton() == next ? 1 : (again && box.clickedButton() == again ? 2 : 0);
    };
    auto processClipboardHelperMessages = [&]() {
        if (!m_ClipboardHelper)
            return;
        m_ClipboardHelper->processPendingMessages();
        const auto generation = m_ClipboardHelper->readyGeneration();
        if (generation != dropGeneration) {
            batch = {};
            if (dropBusy)
                showStreamingToast(dropText("unknown"), 5000);
            dropBusy = false;
            dropStatus = {};
            dropGeneration = generation;
            if (generation)
                dropCommand({ { "op", "probe" } });
        }
        const auto data = m_ClipboardHelper->takeDropStatus();
        if (data.isEmpty())
            return;
        dropStatus = QJsonDocument::fromJson(data).object();
        const auto state = dropStatus.value("state").toString();
        const bool requested = dropBusy;
        dropBusy = state == "checking" || state == "sending" || state == "cancelling";
        int saved = 0;
        double bytes = 0, total = 0;
        const auto items = dropStatus.value("items").toArray();
        for (const auto item : items) {
            const auto row = item.toObject();
            saved += row.value("state") == "saved";
            bytes += row.value("bytesWritten").toDouble();
            if (row.value("state") != "skipped")
                total += row.value("size").toDouble();
        }
        QString text;
        if (state == "ready")
            text = tr("Drop files here to send to %1 · Inbox").arg(m_Computer->name);
        else if (state == "sending")
            text = tr("%1 · Inbox   %2/%3   %4 / %5 MiB   Ctrl+Alt+F9 Cancel")
                       .arg(m_Computer->name)
                       .arg(saved)
                       .arg(items.size())
                       .arg(bytes / 1048576, 0, 'f', 1)
                       .arg(total / 1048576, 0, 'f', 1);
        else if (state == "done")
            text = tr("Saved %1 of %2 · Ctrl+Alt+F8 Details").arg(saved).arg(items.size());
        else if (state == "checking")
            text = tr("Checking files…");
        else if (state == "cancelling")
            text = tr("Confirming saved files…");
        else if (state == "cancelled")
            text = tr("Transfer cancelled");
        else
            text = dropText(dropStatus.value("reason").toString());
        if (!text.isEmpty() && (state != "unavailable" || requested))
            showStreamingToast(text, dropBusy ? 1400 : 5000);
    };
#else
    auto processClipboardHelperMessages = [this]() {
        if (m_ClipboardHelper != nullptr) {
            m_ClipboardHelper->processPendingMessages();
        }
    };
#endif

    constexpr Uint32 ABR_FEEDBACK_INTERVAL_MS = 3000;
    auto processSunshineAbrFeedback = [this]() {
        if (!m_SunshineAbrEnabled) {
            return;
        }

        const Uint32 now = SDL_GetTicks();
        if (now - m_LastAbrFeedbackTicks >= ABR_FEEDBACK_INTERVAL_MS) {
            m_LastAbrFeedbackTicks = now;
            sendSunshineAbrFeedback();
        }
    };

#ifdef Q_OS_WIN32
    constexpr Uint32 SDR_WHITE_CHECK_INTERVAL_MS = 1000;
    Uint32 lastSdrWhiteCheckTicks = 0;
    auto processClientSdrWhiteUpdate = [this, &lastSdrWhiteCheckTicks]() {
        if (m_StreamConfig.hdrMode == 0 ||
                (LiGetHostFeatureFlags() & LI_FF_DYNAMIC_SDR_WHITE) == 0) {
            return;
        }

        const Uint32 now = SDL_GetTicks();
        if (now - lastSdrWhiteCheckTicks < SDR_WHITE_CHECK_INTERVAL_MS) {
            return;
        }
        lastSdrWhiteCheckTicks = now;

        const int displayIndex = SDL_GetWindowDisplayIndex(m_Window);
        QScreen* clientScreen = qtScreenForSdlDisplay(
            displayIndex, SdlDisplayMatchPolicy::ExactOnly);
        if (clientScreen == nullptr || clientScreen->name().isEmpty()) {
            return;
        }

        // SDL exposes a friendly monitor name on Windows, while DisplayConfig
        // source paths use the GDI device name (for example, \\.\DISPLAY1).
        // QScreen::name() is the latter, so resolve the SDL display first.
        const float nits = queryDisplaySdrWhiteNits(clientScreen->name(), false);
        if (nits < 50.0f || qAbs(nits - m_LastClientSdrWhiteNits) < 0.5f) {
            return;
        }

        const int result = LiSendClientSdrWhiteNits(nits);
        if (result == LI_DYNAMIC_SDR_WHITE_OK) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Updated host client SDR white level: %.1f nits", nits);
            m_LastClientSdrWhiteNits = nits;
        }
        else if (result != LI_DYNAMIC_SDR_WHITE_ERR_UNSUPPORTED) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Failed to update host client SDR white level: %d", result);
        }
    };
#endif

    // 见上面 qtWindowHideDeadline 处的注释：串流窗口真的落定了（或者等超时了）
    // 再把界面窗口藏掉。
    auto hideGuiWindowWhenSettled = [&](bool settled) {
        if (qtWindowHideDeadline == 0 || m_QtWindow == nullptr) {
            return;
        }
        if (settled || SDL_TICKS_PASSED(SDL_GetTicks(), qtWindowHideDeadline)) {
            m_QtWindow->setVisible(false);
            qtWindowHideDeadline = 0;
        }
    };

    QSet<SDL_Keycode> menuKeysDown;
    SDL_Event event;
    for (;;) {
        hideGuiWindowWhenSettled(false);
        processSunshineAbrFeedback();
#ifdef Q_OS_WIN32
        processClientSdrWhiteUpdate();
#endif
        processFileMappingUxProbeResult();
        processFileMappingMountResult();
        processClipboardHelperMessages();
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
        if (m_StylusReplayTest) {
            m_StylusReplayTest->process();
        }
#endif

#if SDL_VERSION_ATLEAST(2, 0, 18) && !defined(STEAM_LINK)
        // SDL 2.0.18 has a proper wait event implementation that uses platform
        // support to block on events rather than polling on Windows, macOS, X11,
        // and Wayland. It will fall back to 1 ms polling if a joystick is
        // connected, so we don't use it for STEAM_LINK to ensure we only poll
        // every 10 ms.
        //
        // NB: This behavior was introduced in SDL 2.0.16, but had a few critical
        // issues that could cause indefinite timeouts, delayed joystick detection,
        // and other problems.
        int waitTimeoutMs = (m_ClipboardHelper != nullptr && m_ClipboardHelper->isRunning()) ? 100 : 1000;
        if (qtUiNeedsEventProcessing()) {
            waitTimeoutMs = qMin(waitTimeoutMs, static_cast<int>(QT_UI_EVENT_PUMP_INTERVAL_MS));
        }
        if (const int toastDelayMs = m_Toast ? m_Toast->nextEventDelayMs() : -1;
                toastDelayMs >= 0) {
            // Avoid relying on platform-specific zero-timeout behavior. Once
            // due, a 1 ms wake is sufficient and prevents a busy loop if the
            // native dispatcher needs one more turn to deliver the update.
            waitTimeoutMs = qMin(waitTimeoutMs, qMax(toastDelayMs, 1));
        }
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
        if (const int replayDelayMs = m_StylusReplayTest ?
                    m_StylusReplayTest->nextDelayMs() : -1;
                replayDelayMs >= 0) {
            waitTimeoutMs = qMin(waitTimeoutMs, replayDelayMs);
        }
#endif
        if (!SDL_WaitEventTimeout(&event, waitTimeoutMs)) {
            presence.runCallbacks();
            processClipboardHelperMessages();
            processFileMappingUxProbeResult();
            processFileMappingMountResult();
            processQtEventsDuringStream(true);
            processSunshineAbrFeedback();
            continue;
        }
#else
        // We explicitly use SDL_PollEvent() and SDL_Delay() because
        // SDL_WaitEvent() has an internal SDL_Delay(10) inside which
        // blocks this thread too long for high polling rate mice and high
        // refresh rate displays.
        if (!SDL_PollEvent(&event)) {
#ifndef STEAM_LINK
            SDL_Delay(1);
#else
            // Waking every 1 ms to process input is too much for the low performance
            // ARM core in the Steam Link, so we will wait 10 ms instead.
            SDL_Delay(10);
#endif
            presence.runCallbacks();
            processClipboardHelperMessages();
            processFileMappingUxProbeResult();
            processFileMappingMountResult();
            processQtEventsDuringStream();
            processSunshineAbrFeedback();
            continue;
        }
#endif
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
        // Developer-only replay isolation state, evaluated once per SDL event.
        const bool filterLocalMouseForStylusReplay = m_StylusReplayTest &&
                m_StylusReplayTest->shouldFilterLocalMouseInput();
#endif
        switch (event.type) {
#ifdef Q_OS_WIN
        case SDL_DROPBEGIN:
        case SDL_DROPFILE:
        case SDL_DROPTEXT:
        case SDL_DROPCOMPLETE: {
            const auto type = event.type == SDL_DROPBEGIN  ? StreamFileDrop::Begin
                              : event.type == SDL_DROPFILE ? StreamFileDrop::File
                              : event.type == SDL_DROPTEXT ? StreamFileDrop::Text
                                                           : StreamFileDrop::Complete;
            const auto path =
                event.type == SDL_DROPFILE ? QString::fromUtf8(event.drop.file) : QString();
            if (event.type == SDL_DROPFILE || event.type == SDL_DROPTEXT)
                SDL_free(event.drop.file);
            const auto paths = batch.take(type, event.drop.windowID, SDL_GetWindowID(m_Window),
                                          dropGeneration, path);
            if (!paths.isEmpty()) {
                if (paths.size() > 100)
                    showStreamingToast(tr("Send at most 100 files at a time."), 4000);
                else if (dropBusy)
                    showStreamingToast(dropText("busy"), 3000);
                else if (dropGeneration && dropCommand({ { "op", "send" }, { "paths", paths } }))
                    dropBusy = true;
                else
                    showStreamingToast(dropText("clipboard_sync_disabled"), 4000);
            }
            break;
        }
#endif
        case SDL_QUIT:
#ifdef Q_OS_WIN
            batch = {};
            if (dropBusy && !m_ConnectionInterrupted) {
                if (inboxDialog(tr("A file transfer is in progress. Saved files will be kept."),
                                tr("Stay"), tr("Exit and cancel remaining files"), false) != 1 &&
                    !m_ConnectionInterrupted) {
                    m_ShouldExit = false;
                    break;
                }
            }
            if (dropBusy)
                dropCommand({ { "op", "cancel" } });
            dropBusy = false;
            dropGeneration = 0;
#endif
            // If the connection was interrupted by a transient network problem
            // (rather than a user-initiated quit), try to silently reconnect
            // before tearing the session down.
            if (m_ConnectionInterrupted && !m_ShouldExit) {
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
                // A replay timeline belongs to one protocol connection. Do not
                // resume overdue samples against a newly established session.
                if (m_StylusReplayTest) {
                    m_StylusReplayTest->stop(false);
                }
#endif
                m_ConnectionInterrupted = false;
                if (tryReconnect()) {
                    // Streaming resumed; keep running the event loop
                    continue;
                }
            }
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Quit event received");
            goto DispatchDeferredCleanup;

        case SDL_USEREVENT:
            handleSdlUserEvent(event.user);
            break;

        case SDL_WINDOWEVENT:
            // Early handling of some events
            switch (event.window.event) {
            case SDL_WINDOWEVENT_FOCUS_LOST:
                if (m_Preferences->muteOnFocusLoss) {
                    setAudioMuted(true);
                }
                m_InputHandler->notifyFocusLost();
                // Close overlay menu when main window loses focus
                if (m_MenuPanel && m_MenuPanel->isMenuVisible()) {
                    m_MenuPanel->closeMenu();
                }
                syncQtOverlayWindowsWithSdlWindowState();
                break;
            case SDL_WINDOWEVENT_FOCUS_GAINED:
                if (m_Preferences->muteOnFocusLoss) {
                    setAudioMuted(false);
                }
                m_InputHandler->notifyFocusGained();
                syncQtOverlayWindowsWithSdlWindowState();
                break;
            case SDL_WINDOWEVENT_LEAVE:
                m_InputHandler->notifyMouseLeave();
                break;
            case SDL_WINDOWEVENT_HIDDEN:
            case SDL_WINDOWEVENT_MINIMIZED:
            case SDL_WINDOWEVENT_RESTORED:
            case SDL_WINDOWEVENT_SHOWN:
            case SDL_WINDOWEVENT_MOVED:
            case SDL_WINDOWEVENT_SIZE_CHANGED:
                // Cocoa 在全屏切换结束之后才发这个事件，拿它当「窗口已落定」的信号
                hideGuiWindowWhenSettled(true);
                syncQtOverlayWindowsWithSdlWindowState();
                // 远端光标的尺寸是按窗口的 backing 比例算的（见 getRemoteCursorScale()），
                // 换屏、改分辨率、改缩放都会让它失效。挂在这一组事件上而不是只挂
                // DISPLAY_CHANGED：同一块屏上改系统缩放只会发 SIZE_CHANGED。
                // 比例没变时这个调用会直接返回，挂宽一点不亏。
                m_InputHandler->refreshRemoteCursorScale();
                break;
            }

            presence.runCallbacks();

            // Capture the mouse on SDL_WINDOWEVENT_ENTER if needed
            if (needsFirstEnterCapture && event.window.event == SDL_WINDOWEVENT_ENTER) {
                m_InputHandler->setCaptureActive(true);
                needsFirstEnterCapture = false;
            }

            // We want to recreate the decoder for resizes (full-screen toggles) and the initial shown event.
            // We use SDL_WINDOWEVENT_SIZE_CHANGED rather than SDL_WINDOWEVENT_RESIZED because the latter doesn't
            // seem to fire when switching from windowed to full-screen on X11.
            if (event.window.event != SDL_WINDOWEVENT_SIZE_CHANGED &&
                (event.window.event != SDL_WINDOWEVENT_SHOWN || m_VideoDecoder != nullptr)) {
                // Check that the window display hasn't changed. If it has, we want
                // to recreate the decoder to allow it to adapt to the new display.
                // This will allow Pacer to pull the new display refresh rate.
#if SDL_VERSION_ATLEAST(2, 0, 18)
                // On SDL 2.0.18+, there's an event for this specific situation
                if (event.window.event != SDL_WINDOWEVENT_DISPLAY_CHANGED) {
                    break;
                }
#else
                // Prior to SDL 2.0.18, we must check the display index for each window event
                if (SDL_GetWindowDisplayIndex(m_Window) == currentDisplayIndex) {
                    break;
                }
#endif
            }
#ifdef Q_OS_WIN32
            // We can get a resize event after being minimized. Recreating the renderer at that time can cause
            // us to start drawing on the screen even while our window is minimized. Minimizing on Windows also
            // moves the window to -32000, -32000 which can cause a false window display index change. Avoid
            // that whole mess by never recreating the decoder if we're minimized.
            else if (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED) {
                break;
            }
#endif

            if (m_FlushingWindowEventsRef > 0) {
                // Ignore window events for renderer reset if flushing
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Dropping window event during flush: %d (%d %d)",
                            event.window.event,
                            event.window.data1,
                            event.window.data2);
                break;
            }

            // Allow the renderer to handle the state change without being recreated
            if (m_VideoDecoder) {
                bool forceRecreation = false;

                WINDOW_STATE_CHANGE_INFO windowChangeInfo = {};
                windowChangeInfo.window = m_Window;

                if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                    windowChangeInfo.stateChangeFlags |= WINDOW_STATE_CHANGE_SIZE;

                    windowChangeInfo.width = event.window.data1;
                    windowChangeInfo.height = event.window.data2;
                }

                int newDisplayIndex = currentDisplayIndex;
                if (m_WaylandStreamWindow == nullptr) {
                    newDisplayIndex = SDL_GetWindowDisplayIndex(m_Window);
                }
                if (m_WaylandStreamWindow == nullptr && newDisplayIndex != currentDisplayIndex) {
                    windowChangeInfo.stateChangeFlags |= WINDOW_STATE_CHANGE_DISPLAY;

                    windowChangeInfo.displayIndex = newDisplayIndex;

                    // If the refresh rates have changed, we will need to go through the full
                    // decoder recreation path to ensure Pacer is switched to the new display
                    // and that we apply any V-Sync disablement rules that may be needed for
                    // this display.
                    SDL_DisplayMode oldMode, newMode;
                    if (SDL_GetCurrentDisplayMode(currentDisplayIndex, &oldMode) < 0 ||
                            SDL_GetCurrentDisplayMode(newDisplayIndex, &newMode) < 0 ||
                            oldMode.refresh_rate != newMode.refresh_rate) {
                        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                    "Forcing renderer recreation due to refresh rate change between displays");
                        forceRecreation = true;
                    }
                }

                if (!forceRecreation && m_VideoDecoder->notifyWindowChanged(&windowChangeInfo)) {
                    if (windowChangeInfo.stateChangeFlags & WINDOW_STATE_CHANGE_SIZE) {
                        m_InputHandler->updatePointerRegionLock();
                    }

                    // Update the window display mode based on our current monitor
                    // NB: Avoid a useless modeset by only doing this if it changed.
                    if (newDisplayIndex != currentDisplayIndex) {
                        currentDisplayIndex = newDisplayIndex;
                        updateOptimalWindowDisplayMode();
                    }

                    break;
                }
            }

            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Recreating renderer for window event: %d (%d %d)",
                        event.window.event,
                        event.window.data1,
                        event.window.data2);

            // Fall through
        case SDL_RENDER_DEVICE_RESET:

            if (event.type != SDL_WINDOWEVENT) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Recreating renderer by internal request: %d",
                            event.type);
            }

            SDL_LockMutex(m_DecoderLock);

            // Destroy the old decoder
            delete m_VideoDecoder;

            // Insert a barrier to discard any additional window events
            // that could cause the renderer to be and recreated again.
            // We don't use SDL_FlushEvent() here because it could cause
            // important events to be lost.
            flushWindowEvents();

            // Update the window display mode based on our current monitor
            // NB: Avoid a useless modeset by only doing this if it changed.
            if (m_WaylandStreamWindow == nullptr &&
                currentDisplayIndex != SDL_GetWindowDisplayIndex(m_Window)) {
                currentDisplayIndex = SDL_GetWindowDisplayIndex(m_Window);
                updateOptimalWindowDisplayMode();
            }

            // Now that the old decoder is dead, flush any events it may
            // have queued to reset itself (if this reset was the result
            // of device loss or an internal error).
            SDL_PumpEvents();
            SDL_FlushEvent(SDL_RENDER_DEVICE_RESET);

            {
                // If the stream exceeds the display refresh rate (plus some slack),
                // forcefully disable V-sync to allow the stream to render faster
                // than the display.
                int displayHz = StreamUtils::getDisplayRefreshRate(m_Window);
                bool enableVsync = m_Preferences->enableVsync;
                if (displayHz + 5 < m_StreamConfig.fps) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                                "Disabling V-sync because refresh rate limit exceeded");
                    enableVsync = false;
                }

                // Choose a new decoder (hopefully the same one, but possibly
                // not if a GPU was removed or something).
                if (!chooseDecoder(
                        m_Preferences->videoDecoderSelection, m_Preferences->rendererSelection,
                        m_Window, m_ActiveVideoFormat, m_ActiveVideoWidth, m_ActiveVideoHeight,
                        m_ActiveVideoFrameRate, enableVsync,
                        enableVsync && m_Preferences->framePacing, m_Preferences->videoEnhancement,
                        m_Preferences->ignoreAspectRatio, false, s_ActiveSession->m_VideoDecoder,
                        m_StreamConfig.hdrMode,
                        (m_VideoCallbacks.capabilities & CAPABILITY_PULL_RENDERER) != 0)) {
                    SDL_UnlockMutex(m_DecoderLock);
                    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                                 "Failed to recreate decoder after reset");
                    emit displayLaunchError(tr("Unable to initialize video decoder. Please check your streaming settings and try again."));
                    goto DispatchDeferredCleanup;
                }

                // SDL_CreateRenderer() may recreate the platform window while
                // retaining the SDL_Window object. Refresh native input hooks
                // after renderer creation so they follow the replacement window.
                m_InputHandler->setWindow(m_Window, m_VideoDecoder->isVideoStretched());
#ifdef Q_OS_DARWIN
                if (m_MacQtEventPumpInputGuard) {
                    m_MacQtEventPumpInputGuard->setStreamingWindow(m_Window);
                }
#endif

                // As of SDL 2.0.12, SDL_RecreateWindow() doesn't carry over mouse capture
                // or mouse hiding state to the new window. By capturing after the decoder
                // is set up, this ensures the window re-creation is already done.
                if (needsPostDecoderCreationCapture) {
                    m_InputHandler->setCaptureActive(true);
                    needsPostDecoderCreationCapture = false;
                }
            }

            // Request an IDR frame to complete the reset
            LiRequestIdrFrame();

            // Set HDR mode. We may miss the callback if we're in the middle
            // of recreating our decoder at the time the HDR transition happens.
            m_VideoDecoder->setHdrMode(LiGetCurrentHostDisplayHdrMode());

            // After a window resize, we need to reset the pointer lock region
            m_InputHandler->updatePointerRegionLock();

            SDL_UnlockMutex(m_DecoderLock);
            syncQtOverlayWindowsWithSdlWindowState();
#ifdef HAVE_PYROWAVE
            // The negotiated format can change after reconnecting. Report it
            // only after the decoder is ready and only when it changes.
            if ((m_StreamConfig.supportedVideoFormats & VIDEO_FORMAT_PYROWAVE) &&
                m_ActiveVideoFormat != lastReportedPyrowaveFormat) {
                lastReportedPyrowaveFormat = m_ActiveVideoFormat;
                if (m_ActiveVideoFormat == VIDEO_FORMAT_PYROWAVE) {
                    showStreamingToast(tr("Using PyroWave video"), 3000);
                } else {
                    const QString codec =
                        (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_AV1)    ? QStringLiteral("AV1")
                        : (m_ActiveVideoFormat & VIDEO_FORMAT_MASK_H265) ? QStringLiteral("HEVC")
                                                                         : QStringLiteral("H.264");
                    showStreamingToast(
                        tr("PyroWave negotiation failed. Using %1 video.").arg(codec), 4500);
                }
            }
#endif
            break;

        case SDL_KEYUP:
        case SDL_KEYDOWN: {
            presence.runCallbacks();
            if (m_ConsumedKeys.consume(event.key)) {
                break;
            }
            const SDL_Keycode key = event.key.keysym.sym;
#ifdef Q_OS_WIN
            if (event.type == SDL_KEYDOWN && !event.key.repeat &&
                (event.key.keysym.mod & KMOD_CTRL) && (event.key.keysym.mod & KMOD_ALT) &&
                !(event.key.keysym.mod & (KMOD_SHIFT | KMOD_GUI | KMOD_MODE)) &&
                (key == SDLK_F8 || (key == SDLK_F9 && dropBusy)) &&
                m_InputHandler->matchSpecialKeyCombo(event.key, m_Shortcuts) ==
                    SdlInputHandler::KeyComboMax) {
                m_ConsumedKeys.remember(event.key);
                if (key == SDLK_F9) {
                    dropCommand({ { "op", "cancel" } });
                    break;
                }
                const auto rows = dropStatus.value("items").toArray();
                if (rows.isEmpty()) {
                    const auto reason = dropStatus.value("reason").toString();
                    showStreamingToast(reason.isEmpty()
                                           ? tr("Drop files into this window to send to the host "
                                                "inbox. Release pointer capture first.")
                                           : dropText(reason),
                                       5000);
                    dropCommand({ { "op", "probe" } });
                    break;
                }
                for (int i = 0; i < rows.size(); ++i) {
                    const auto row = rows.at(i).toObject();
                    const auto description =
                        tr("%1/%2 · %3\n%4 %5")
                            .arg(i + 1)
                            .arg(rows.size())
                            .arg(row.value("finalName").toString(row.value("name").toString()))
                            .arg(dropText(row.value("state").toString()),
                                 row.value("state") == "unknown"
                                     ? QString()
                                     : dropText(row.value("error").toString()));
                    const bool retry = !dropBusy && row.value("retryable").toBool();
                    const auto choice =
                        inboxDialog(description, tr("Close details"), tr("Next file"), retry);
                    if (!m_ClipboardHelper ||
                        dropGeneration != m_ClipboardHelper->readyGeneration())
                        break;
                    if (choice == 2 && retry)
                        dropBusy = dropCommand({ { "op", "retry" }, { "row", i } });
                    if (choice != 1)
                        break;
                }
                break;
            }
#endif
            if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                // A focus change can discard the release of an earlier press.
                menuKeysDown.remove(key);
            }
            if (event.type == SDL_KEYUP && menuKeysDown.remove(key)) {
                break;
            }
            if (event.type == SDL_KEYDOWN && event.key.repeat && menuKeysDown.contains(key) &&
                !m_MenuPanel->isMenuVisible()) {
                break;
            }
            const bool menuVisible =
                m_MenuPanel && (m_MenuPanel->isMenuVisible() || m_MenuPanel->isClosing());

            // Keyboard navigation belongs to the overlay while it is open.
            // Consume both halves of each key so a release cannot reach the
            // remote application after the menu closes.
            if (menuVisible && event.type == SDL_KEYDOWN &&
                (!event.key.repeat || menuKeysDown.contains(key))) {
                const bool navigationKey = key == SDLK_UP || key == SDLK_DOWN || key == SDLK_LEFT ||
                                           key == SDLK_RIGHT || key == SDLK_RETURN ||
                                           key == SDLK_KP_ENTER || key == SDLK_ESCAPE ||
                                           key == SDLK_BACKSPACE;
                if (navigationKey) {
                    menuKeysDown.insert(key);
                    const bool repeatable =
                        key == SDLK_UP || key == SDLK_DOWN || key == SDLK_LEFT || key == SDLK_RIGHT;
                    if (m_MenuPanel->isMenuVisible() && (event.key.repeat == 0 || repeatable)) {
                        switch (key) {
                        case SDLK_UP:
                            m_MenuPanel->gamepadMoveUp();
                            break;
                        case SDLK_DOWN:
                            m_MenuPanel->gamepadMoveDown();
                            break;
                        case SDLK_LEFT:
                            m_MenuPanel->gamepadAdjustSlider(-1);
                            break;
                        case SDLK_RIGHT:
                            m_MenuPanel->gamepadAdjustSlider(1);
                            break;
                        case SDLK_RETURN:
                        case SDLK_KP_ENTER:
                            m_MenuPanel->gamepadSelect();
                            break;
                        case SDLK_ESCAPE:
                        case SDLK_BACKSPACE:
                            m_MenuPanel->gamepadBack();
                            break;
                        default:
                            break;
                        }
                    }
                    break;
                }
            }

            const auto oldMode = m_InputHandler->getMouseMode();
            const bool oldLock = m_InputHandler->isPointerRegionLockEnabled();
            const auto combo = m_InputHandler->matchSpecialKeyCombo(event.key, m_Shortcuts);
            if (combo == SdlInputHandler::KeyComboMax) {
                m_InputHandler->handleKeyEvent(&event.key);
            } else {
                m_ConsumedKeys.remember(event.key);
                if (combo == SdlInputHandler::KeyComboOverlayMenu) {
                    toggleQtOverlayMenu();
                } else {
                    m_InputHandler->performSpecialKeyCombo(combo);
                }
            }
            if (menuVisible && (oldMode != m_InputHandler->getMouseMode() ||
                                oldLock != m_InputHandler->isPointerRegionLockEnabled()))
                updateMouseMenuState();
            break;
        }
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
        {
            presence.runCallbacks();

#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
            // Developer-only replay isolation. The .dat format contains only
            // pen samples; this option suppresses concurrent local SDL mouse
            // input so it cannot alter the remote result under test.
            if (filterLocalMouseForStylusReplay) {
                break;
            }
#endif

            // Dismiss on release so the entire outside click stays local;
            // neither a press nor an unmatched release reaches the host.
            if (m_MenuPanel && (m_MenuPanel->isMenuVisible() || m_MenuPanel->isClosing())) {
                if (event.type == SDL_MOUSEBUTTONUP) {
                    const QPoint pointerPosition =
                        m_WaylandStreamWindow != nullptr
                            ? qtOverlayPositionForSdlPoint(event.button.x, event.button.y)
                            : QCursor::pos();
                    m_MenuPanel->dismissOnOutsideClick(pointerPosition);
                }
                break;
            }

            // Gamescope can route pointer input for an override-redirect Qt
            // button to the SDL stream window. Forward button events so the
            // fixed overlay control remains usable even when Qt receives no
            // mouse events for its X11 surface.
            if (m_MenuButton && event.button.button == SDL_BUTTON_LEFT &&
                m_WaylandStreamWindow == nullptr &&
                m_Preferences->overlayMenuPosition == StreamingPreferences::OMP_BUTTON) {
                const QPoint pointerPosition =
                    qtOverlayPositionForSdlPoint(event.button.x, event.button.y);
                const bool handled =
                    event.type == SDL_MOUSEBUTTONDOWN
                        ? m_MenuButton->handleExternalMousePress(pointerPosition)
                        : m_MenuButton->handleExternalMouseRelease(pointerPosition);
                if (handled) {
                    break;
                }
            }

            m_InputHandler->handleMouseButtonEvent(&event.button);
            break;
        }
        case SDL_MOUSEMOTION:
        {
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
            if (filterLocalMouseForStylusReplay) {
                break;
            }
#endif
            const bool qtWaylandOverlay = m_WaylandStreamWindow != nullptr;
            const QPoint overlayPointerPosition =
                qtWaylandOverlay ? qtOverlayPositionForSdlPoint(event.motion.x, event.motion.y)
                                 : QPoint();

            if (m_MenuButton && !qtWaylandOverlay &&
                m_Preferences->overlayMenuPosition == StreamingPreferences::OMP_BUTTON &&
                m_MenuButton->handleExternalMouseMove(
                    qtOverlayPositionForSdlPoint(event.motion.x, event.motion.y),
                    (event.motion.state & SDL_BUTTON_LMASK) != 0)) {
                break;
            }

            if (m_MenuPanel && m_MenuPanel->isMenuVisible()) {
                if (qtWaylandOverlay) {
                    m_MenuPanel->dismissOnOutsidePointerMove(overlayPointerPosition);
                }
                break;
            }

            // Qt overlay menu: edge detection with debounce (500ms cooldown after close)
            // Disabled and button modes do not perform per-motion edge checks.
            // Relative motion carries captured game input rather than a stable
            // pointer location, so it must never be interpreted as an edge hit.
            if (m_MenuPanel && (!qtWaylandOverlay || !SDL_GetRelativeMouseMode()) &&
                !m_MenuPanel->isMenuVisible() && !m_MenuPanel->isClosing() &&
                m_Preferences->overlayMenuPosition != StreamingPreferences::OMP_DISABLED &&
                m_Preferences->overlayMenuPosition != StreamingPreferences::OMP_BUTTON) {
                Uint32 elapsed = SDL_GetTicks() - m_MenuCloseTicks;
                if (elapsed > 500) {
                    bool atEdge = false;
                    if (qtWaylandOverlay) {
                        const QRect parentRect = qtOverlayParentGeometry();
                        switch (m_Preferences->overlayMenuPosition) {
                        case StreamingPreferences::OMP_LEFT_EDGE:
                            atEdge = overlayPointerPosition.x() <= parentRect.left() + 5;
                            break;
                        case StreamingPreferences::OMP_TOP_EDGE:
                            atEdge = overlayPointerPosition.y() <= parentRect.top() + 5;
                            break;
                        case StreamingPreferences::OMP_DISABLED:
                        case StreamingPreferences::OMP_BUTTON:
                            break;
                        case StreamingPreferences::OMP_RIGHT_EDGE:
                        default:
                            atEdge = overlayPointerPosition.x() >= parentRect.right() - 5;
                            break;
                        }
                    } else {
                        int windowWidth = 0;
                        SDL_GetWindowSize(m_Window, &windowWidth, nullptr);
                        switch (m_Preferences->overlayMenuPosition) {
                        case StreamingPreferences::OMP_LEFT_EDGE:
                            atEdge = event.motion.x <= 5;
                            break;
                        case StreamingPreferences::OMP_TOP_EDGE:
                            atEdge = event.motion.y <= 5;
                            break;
                        case StreamingPreferences::OMP_DISABLED:
                        case StreamingPreferences::OMP_BUTTON:
                            break;
                        case StreamingPreferences::OMP_RIGHT_EDGE:
                        default:
                            atEdge = event.motion.x >= windowWidth - 5;
                            break;
                        }
                    }
                    if (atEdge) {
                        showQtOverlayMenu(qtWaylandOverlay ? overlayPointerPosition
                                                           : QCursor::pos());
                        break;
                    }
                }
            }

            m_InputHandler->handleMouseMotionEvent(&event.motion);
            break;
        }
        case SDL_MOUSEWHEEL:
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
            if (filterLocalMouseForStylusReplay) {
                break;
            }
#endif
            m_InputHandler->handleMouseWheelEvent(&event.wheel);
            break;
        case SDL_CONTROLLERAXISMOTION:
            // When menu is visible, consume axis events to prevent game input
            if (m_MenuPanel && m_MenuPanel->isMenuVisible()) {
                break;
            }
            m_InputHandler->handleControllerAxisEvent(&event.caxis);
            break;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP:
            presence.runCallbacks();
            // When Qt overlay menu is visible, handle gamepad navigation
            if (m_MenuPanel && m_MenuPanel->isMenuVisible()) {
                if (event.cbutton.state == SDL_PRESSED) {
                    switch (event.cbutton.button) {
                    case SDL_CONTROLLER_BUTTON_DPAD_UP:
                        m_MenuPanel->gamepadMoveUp();
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                        m_MenuPanel->gamepadMoveDown();
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                        m_MenuPanel->gamepadAdjustSlider(-1);
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                        m_MenuPanel->gamepadAdjustSlider(1);
                        break;
                    case SDL_CONTROLLER_BUTTON_A:
                        m_MenuPanel->gamepadSelect();
                        break;
                    case SDL_CONTROLLER_BUTTON_B:
                    case SDL_CONTROLLER_BUTTON_START:
                        m_MenuPanel->gamepadBack();
                        break;
                    default:
                        break;
                    }
                }
                break;
            }
            m_InputHandler->handleControllerButtonEvent(&event.cbutton);
            break;
#if SDL_VERSION_ATLEAST(2, 0, 14)
        case SDL_CONTROLLERSENSORUPDATE:
            m_InputHandler->handleControllerSensorEvent(&event.csensor);
            break;
        case SDL_CONTROLLERTOUCHPADDOWN:
        case SDL_CONTROLLERTOUCHPADUP:
        case SDL_CONTROLLERTOUCHPADMOTION:
            m_InputHandler->handleControllerTouchpadEvent(&event.ctouchpad);
            break;
#endif
#if SDL_VERSION_ATLEAST(2, 24, 0)
        case SDL_JOYBATTERYUPDATED:
            m_InputHandler->handleJoystickBatteryEvent(&event.jbattery);
            break;
#endif
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_CONTROLLERDEVICEREMOVED:
            m_InputHandler->handleControllerDeviceEvent(&event.cdevice);
            updateDualSenseHapticsControllerTarget();
            break;
        case SDL_JOYDEVICEADDED:
            m_InputHandler->handleJoystickArrivalEvent(&event.jdevice);
            break;
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION:
        case SDL_FINGERUP:
            if (m_MenuButton && m_WaylandStreamWindow == nullptr &&
                m_Preferences->overlayMenuPosition == StreamingPreferences::OMP_BUTTON) {
                const QRect parentRect = qtOverlayParentGeometry();
                const QPoint pointerPosition(
                    parentRect.x() + qRound(event.tfinger.x * parentRect.width()),
                    parentRect.y() + qRound(event.tfinger.y * parentRect.height()));
                bool handled = false;
                if (event.type == SDL_FINGERDOWN) {
                    handled = m_MenuButton->handleExternalTouchPress(event.tfinger.fingerId,
                                                                     pointerPosition);
                } else if (event.type == SDL_FINGERMOTION) {
                    handled = m_MenuButton->handleExternalTouchMove(event.tfinger.fingerId,
                                                                    pointerPosition);
                } else {
                    handled = m_MenuButton->handleExternalTouchRelease(event.tfinger.fingerId,
                                                                       pointerPosition);
                }
                if (handled) {
                    break;
                }
            }
            m_InputHandler->handleTouchFingerEvent(&event.tfinger);
            break;
        case SDL_DISPLAYEVENT:
            switch (event.display.event) {
            case SDL_DISPLAYEVENT_CONNECTED:
            case SDL_DISPLAYEVENT_DISCONNECTED:
                m_InputHandler->updatePointerRegionLock();
                break;
            }
            break;
        }

        processClipboardHelperMessages();
        processFileMappingUxProbeResult();
        processFileMappingMountResult();
        processQtEventsDuringStream();
#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
        if (m_StylusReplayTest) {
            m_StylusReplayTest->process();
        }
#endif

        // Deferred microphone toggle — runs outside processEvents() to avoid
        // heap corruption when creating QAudioSource within nested event loops
        if (m_PendingMicToggle) {
            m_PendingMicToggle = false;
            if (m_MicStream) {
                stopMicrophone();
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Microphone stopped via overlay menu");
            } else {
                startMicrophone();
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Microphone %s via overlay menu",
                            m_MicStream ? "started" : "failed to start");
            }
            // Update the toggle state in menu
            if (m_MenuPanel) {
                m_MenuPanel->updateMicrophoneState(m_MicStream != nullptr);
            }
        }
    }

DispatchDeferredCleanup:
    m_Preferences->savePlaybackVolume(m_PlaybackVolume.load(std::memory_order_relaxed));
    // Switch back to synchronous logging mode
    StreamUtils::exitAsyncLoggingMode();

    if (m_ClipboardHelper != nullptr) {
        m_ClipboardHelper->processPendingMessages();
        stopClipboardHelper();
    }

#ifdef MOONLIGHT_ENABLE_FUNCTION_TESTS
    m_WasCapturedBeforeStylusReplayPanel = false;
    m_StylusReplayTest.reset();
#endif

    cleanupFileMappingMount();

    // Destroy the Qt overlay menu panel
    if (m_MenuPanel) {
        m_MenuPanel->closeMenu();
        delete m_MenuPanel;
        m_MenuPanel = nullptr;
    }

    // Destroy the Qt overlay menu button
    if (m_MenuButton) {
        m_MenuButton->hideButton();
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || \
        defined(HAVE_LINUX_DISPLAY_EVENT_MONITOR)
        m_MenuButton->setEventWakeCallback({});
#endif
        delete m_MenuButton;
        m_MenuButton = nullptr;
    }

    // Destroy the Qt overlay toast
    if (m_Toast) {
        m_Toast->dismissImmediately();
        delete m_Toast;
        m_Toast = nullptr;
    }
    // Destroy the Qt performance stats bar
    if (m_PerfStatsBar) {
#ifdef Q_OS_WIN32
        SDL_DelEventWatch(watchStatsBarMove, this);
#endif
        m_PerfStatsBarEnabled.store(false, std::memory_order_relaxed);
        m_PerfStatsBar->hide();
        delete m_PerfStatsBar;
        m_PerfStatsBar = nullptr;
    }
#ifdef Q_OS_DARWIN
    m_MacQtEventPumpInputGuard.reset();
#endif

    // Uncapture the mouse and hide the window immediately,
    // so we can return to the Qt GUI ASAP.
    m_InputHandler->setCaptureActive(false);
    SDL_EnableScreenSaver();
    SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, "0");
    if (QGuiApplication::platformName() == "eglfs") {
        QGuiApplication::restoreOverrideCursor();
    }

    // Raise any keys that are still down
    m_InputHandler->raiseAllKeys(true, true, true);

    // Destroy the input handler now. This must be destroyed
    // before allowwing the UI to continue execution or it could
    // interfere with SDLGamepadKeyNavigation.
    if (m_DualSenseHapticsRenderer != nullptr) {
        m_DualSenseHapticsRenderer->setControllerTarget(-1);
    }
    stopControllerRumbleAtConnectionBoundary(m_InputHandler);
    delete m_InputHandler;
    m_InputHandler = nullptr;

    // Destroy the decoder, since this must be done on the main thread
    // NB: This must happen before LiStopConnection() for pull-based
    // decoders.
    stopSunshineAbr();
    SDL_LockMutex(m_DecoderLock);
    delete m_VideoDecoder;
    m_VideoDecoder = nullptr;
    SDL_UnlockMutex(m_DecoderLock);

    // Propagate state changes from the SDL window back to the Qt window
    //
    // NB: We're making a conscious decision not to propagate the maximized
    // or normal state of the window here. The thinking is that users may
    // routinely maximize the streaming window simply to view the stream
    // in a larger window, but they don't necessarily want the UI in such
    // a large window.
    const bool keepGuiMinimized = !m_IsFullScreen && isStreamingWindowMinimized();
    if (!m_IsFullScreen && m_QtWindow != nullptr && m_Window != nullptr) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
        if (keepGuiMinimized) {
            m_QtWindow->setWindowStates(m_QtWindow->windowStates() | Qt::WindowMinimized);
        } else if (m_QtWindow->windowStates() & Qt::WindowMinimized) {
            m_QtWindow->setWindowStates(m_QtWindow->windowStates() & ~Qt::WindowMinimized);
        }
#else
        if (keepGuiMinimized) {
            m_QtWindow->setWindowState(Qt::WindowMinimized);
        } else if (m_QtWindow->windowState() & Qt::WindowMinimized) {
            m_QtWindow->setWindowState(Qt::WindowNoState);
        }
#endif
    }

    // This must be called after the decoder is deleted, because
    // the renderer may want to interact with the window
#ifdef Q_OS_DARWIN
    m_MacNotchSpace.reset();
#endif
#ifdef HAS_QT_SDL_WAYLAND_BRIDGE
    WaylandQtSdlBridge::exposeGuiBeforeSdlTeardown(m_QtWindow, m_WaylandStreamWindow,
                                                   keepGuiMinimized);
    WaylandQtSdlBridge::forgetStreamWindow(m_Window);
#endif
    SDL_DestroyWindow(m_Window);
    m_Window = nullptr;

    // SDL only borrowed this wl_surface. Destroy the SDL wrapper first, then
    // release the Qt toplevel and its child overlay surfaces.
    delete m_WaylandStreamWindow;
    m_WaylandStreamWindow = nullptr;

    if (iconSurface != nullptr) {
        SDL_FreeSurface(iconSurface);
    }

    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    // Release the forwarded USB device with the stream.
    teardownUsbTunnel();

    // Cleanup can take a while, so dispatch it to a worker thread.
    // When it is complete, it will release our s_ActiveSessionSemaphore
    // reference.
    QThreadPool::globalInstance()->start(new DeferredSessionCleanupTask(this));
}

#ifndef STEAM_LINK
void Session::startMicrophone()
{
    if (!m_MicStream) {
        m_MicStream = new MicStream(this);
        if (!m_MicStream->start()) {
            delete m_MicStream;
            m_MicStream = nullptr;
        }
    }
}

void Session::stopMicrophone()
{
    if (m_MicStream) {
        m_MicStream->stop();
        delete m_MicStream;
        m_MicStream = nullptr;
    }
}
#else
void Session::startMicrophone()
{
    // Microphone not supported on Steam Link
}

void Session::stopMicrophone()
{
    // Microphone not supported on Steam Link
}
#endif
