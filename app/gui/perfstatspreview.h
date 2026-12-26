#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QJSEngine>
#include <QQmlEngine>

#include "streaming/video/overlaystatsbar.h"

class QQuickWindow;
class StreamingPreferences;

// 设置页「预览」按钮背后的实现：复用串流时的 OverlayStatsBar，按当前偏好把统计条
// 真实绘制在主窗口上方。只在设置页打开期间存在，离开页面由 QML 调 stop()。
//
// 所有平台都允许启动。eglfs / linuxfb 这类没有窗口系统的平台会把软件渲染的顶层窗口
// 合成进全屏主窗口（Qt 官方行为，只有再开 OpenGL 窗口才会终止程序），所以预览在
// 那里同样能显示。启动失败只发 failed()，不会让程序退出。
class PerfStatsPreview : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)

public:
    static QObject* create(QQmlEngine* engine, QJSEngine* jsEngine)
    {
        Q_UNUSED(engine)
        Q_UNUSED(jsEngine)
        return new PerfStatsPreview();
    }

    // isNull() instead of a nullptr comparison: QQuickWindow is only forward
    // declared here, and Qt 5 (Steam Link) needs the complete type for the
    // implicit QPointer conversion used by operator!=.
    bool active() const { return m_Bar != nullptr && !m_Host.isNull(); }

    // host 是主窗口；language 是预览使用的语言（名称页正在编辑的语言）。
    // 失败时发 failed()。
    Q_INVOKABLE void start(QQuickWindow* host, const QString& language);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void setLanguage(const QString& language);

signals:
    void activeChanged();
    void failed();

private:
    explicit PerfStatsPreview(QObject* parent = nullptr);

    void applyConfig();
    void updateGeometry();
    void updateVisibility();
    void pushSample();

    QPointer<QQuickWindow> m_Host;
    QPointer<OverlayStatsBar> m_Bar;
    QPointer<StreamingPreferences> m_Prefs;
    OverlayWindowMode m_Mode = OverlayWindowMode::Detached;
    QString m_Language;
    QTimer m_Timer;
    int m_Tick = 0;
};
