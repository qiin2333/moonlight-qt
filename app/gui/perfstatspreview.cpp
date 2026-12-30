#include "perfstatspreview.h"

#include "settings/streamingpreferences.h"
#include "streaming/video/perfstatscatalog.h"

#include <QGuiApplication>
#include <QPoint>
#include <QQuickWindow>
#include <QRect>
#include <QScreen>

PerfStatsPreview::PerfStatsPreview(QObject* parent) : QObject(parent)
{
    m_Timer.setInterval(1500);
    connect(&m_Timer, &QTimer::timeout, this, &PerfStatsPreview::pushSample);
}

void PerfStatsPreview::start(QQuickWindow* host, const QString& language)
{
    if (host == nullptr) {
        emit failed();
        return;
    }

    // EGLFS is single-window. A second native QWindow can qFatal inside Qt,
    // which cannot be caught by the constructor's C++ exception handler.
    if (QGuiApplication::platformName() == QStringLiteral("eglfs")) {
        emit failed();
        return;
    }

    if (m_Bar != nullptr && m_Host == host) {
        setLanguage(language);
        return;
    }

    stop();

    m_Language = language.isEmpty() ? PerfStatsCatalog::appLanguage() : language;
    m_Host = host;
    // Wayland 上顶层窗口不能自定位，必须作为主窗口的子表面；其余平台用独立置顶工具窗。
    m_Mode = QGuiApplication::platformName() == QStringLiteral("wayland")
                 ? OverlayWindowMode::WaylandSubsurface
                 : OverlayWindowMode::Detached;

    OverlayStatsBar* bar = nullptr;
    try {
        // 与串流时一致：独立置顶窗口不设父窗口。Windows 上带父窗口的 Tool 窗口
        // 会把 setGeometry 的坐标当成相对父窗口客户区，统计条会整体偏移；
        // 只有 Wayland 子表面必须挂在主窗口下。
        QWindow* parentWindow = m_Mode == OverlayWindowMode::WaylandSubsurface ? host : nullptr;
        bar = new OverlayStatsBar(parentWindow, m_Mode);
    } catch (...) {
        bar = nullptr;
    }
    if (bar == nullptr) {
        m_Host = nullptr;
        emit failed();
        return;
    }
    m_Bar = bar;

    connect(host, &QWindow::screenChanged, this, &PerfStatsPreview::updateGeometry);
    connect(host, &QWindow::widthChanged, this, &PerfStatsPreview::updateGeometry);
    connect(host, &QWindow::heightChanged, this, &PerfStatsPreview::updateGeometry);
    connect(host, &QWindow::xChanged, this, &PerfStatsPreview::updateGeometry);
    connect(host, &QWindow::yChanged, this, &PerfStatsPreview::updateGeometry);
    connect(host, &QObject::destroyed, this, &PerfStatsPreview::stop);
    // 与串流时一样：宿主最小化或切到别的程序时不显示。独立置顶窗口没有父窗口，
    // 系统不会自动收起它，得自己跟着宿主的状态走。
    connect(host, &QWindow::windowStateChanged, this, &PerfStatsPreview::updateVisibility);
    connect(host, &QWindow::activeChanged, this, &PerfStatsPreview::updateVisibility);
    // 宿主关闭或收进托盘只是 hide()：visibleChanged 在 close() 内同步发出，
    // 必须赶在 Qt 判断“是否还有可见窗口”之前把统计条收起来，否则这个无父窗口的
    // 置顶窗口会让进程既不退出，预览也一直留在屏幕上。
    connect(host, &QWindow::visibleChanged, this, &PerfStatsPreview::updateVisibility);

    // 设置页里的任何改动都即时反映到屏幕上的统计条
    StreamingPreferences* prefs = StreamingPreferences::get();
    m_Prefs = prefs;
    connect(prefs, &StreamingPreferences::perfStatsCompactChanged, this,
            &PerfStatsPreview::applyConfig);
    connect(prefs, &StreamingPreferences::perfStatsAnchorChanged, this,
            &PerfStatsPreview::applyConfig);
    connect(prefs, &StreamingPreferences::perfStatsLayoutChanged, this,
            &PerfStatsPreview::applyConfig);
    connect(prefs, &StreamingPreferences::perfStatsOrderChanged, this,
            &PerfStatsPreview::applyConfig);
    connect(prefs, &StreamingPreferences::perfStatsHiddenChanged, this,
            &PerfStatsPreview::applyConfig);
    connect(prefs, &StreamingPreferences::perfStatsNamesChanged, this,
            &PerfStatsPreview::applyConfig);
    connect(prefs, &StreamingPreferences::videoEnhancementChanged, this,
            &PerfStatsPreview::pushSample);

    applyConfig();
    updateGeometry();
    m_Bar->setDisplayed(true);
    pushSample();
    updateVisibility();
    m_Timer.start();

    emit activeChanged();
}

void PerfStatsPreview::stop()
{
    if (m_Bar == nullptr) {
        m_Host = nullptr;
        return;
    }

    m_Timer.stop();
    if (m_Host != nullptr) {
        disconnect(m_Host, nullptr, this, nullptr);
    }
    // stop() 也可能在退出阶段由宿主销毁触发；只断开仍存在的偏好对象，
    // 不要在这里重新构造单例。
    if (m_Prefs != nullptr) {
        disconnect(m_Prefs, nullptr, this, nullptr);
    }
    m_Prefs = nullptr;
    // 队列里可能还排着一次采样重绘，先把显示状态清掉，它就不会把窗口再 show 出来
    m_Bar->setDisplayed(false);
    m_Bar->hide();
    m_Bar->deleteLater();
    m_Bar = nullptr;
    m_Host = nullptr;
    emit activeChanged();
}

void PerfStatsPreview::setLanguage(const QString& language)
{
    const QString normalized = PerfStatsCatalog::normalizeLanguage(language);
    if (m_Language == normalized) {
        return;
    }
    m_Language = normalized;
    applyConfig();
}

void PerfStatsPreview::updateVisibility()
{
    if (m_Bar == nullptr || m_Host == nullptr) {
        return;
    }
    m_Bar->setDisplayed(m_Host->isVisible() && m_Host->windowState() != Qt::WindowMinimized &&
                        m_Host->isActive());
}

void PerfStatsPreview::applyConfig()
{
    if (m_Bar == nullptr || m_Prefs == nullptr) {
        return;
    }

    StreamingPreferences* prefs = m_Prefs;

    PerfStatsBarConfig config;
    config.enabled = true;
    config.compact = prefs->perfStatsCompact;
    config.language = m_Language;
    config.anchor = prefs->perfStatsAnchor;
    config.layout = prefs->perfStatsLayout;
    config.order = PerfStatsCatalog::resolveOrder(prefs->perfStatsOrder);
    config.hidden = PerfStatsCatalog::resolveHidden(prefs->perfStatsHidden);
    config.overrides = PerfStatsCatalog::parseOverrides(prefs->perfStatsNames);
    m_Bar->setConfig(config);
}

void PerfStatsPreview::updateGeometry()
{
    if (m_Bar == nullptr || m_Host == nullptr) {
        return;
    }

    QRect rect;
    if (OverlayWindowPolicy::usesParentCoordinates(m_Mode)) {
        // 子表面：相对主窗口内容区
        rect = QRect(0, 0, m_Host->width(), m_Host->height());
    } else {
        // 独立窗口：按整块屏幕定位，和串流时统计条落在全屏画面上的位置一致，
        // 不跟着主窗口的大小走。用可用区域避开 macOS 菜单栏和任务栏，
        // 否则顶部贴边会被菜单栏盖住。
        const QScreen* screen = m_Host->screen();
        rect = screen != nullptr ? screen->availableGeometry()
                                 : QGuiApplication::primaryScreen()->availableGeometry();
    }
    m_Bar->updateGeometry(rect.x(), rect.y(), rect.width(), rect.height());
}

void PerfStatsPreview::pushSample()
{
    if (m_Bar == nullptr || m_Prefs == nullptr) {
        return;
    }

    // 两组示例数值交替，看起来和串流时一样在跳动。格式由 OverlayStatsBar 负责。
    m_Tick = (m_Tick + 1) % 2;
    PerfStatsSample sample;
    sample.hasVideo = true;
    sample.videoWidth = 2560;
    sample.videoHeight = 1440;
    sample.totalFps = 60;
    sample.codec = QStringLiteral("HEVC 10-bit HDR");
    sample.enhancement = m_Prefs->videoEnhancement;
    sample.receivedFps = 60.0;
    sample.decodedFps = 59.9;
    sample.renderedFps = m_Tick == 0 ? 59.8 : 59.9;
    sample.processingStatsValid = true;
    sample.decodeMsValid = true;
    sample.renderMsValid = true;
    sample.networkStatsValid = true;
    sample.rttValid = true;
    sample.rtt = 4;
    sample.rttVariance = 1;
    sample.lossPct = 0;
    sample.bandwidthValid = true;
    sample.bandwidthMbps = m_Tick == 0 ? 28.64 : 28.71;
    sample.decodeMs = m_Tick == 0 ? 1.82 : 1.84;
    sample.renderMs = m_Tick == 0 ? 1.46 : 1.47;
    sample.encodeValid = true;
    sample.encodeMs = m_Tick == 0 ? 3.62 : 3.63;
    m_Bar->pushSample(sample);
}
