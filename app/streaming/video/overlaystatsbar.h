#pragma once

#include "overlayrasterwindow.h"
#include "overlaywindowpolicy.h"
#include "perfstatssample.h"

#include <QFont>
#include <QJsonObject>
#include <QMutex>
#include <QRect>
#include <QStringList>

class StreamingPreferences;

// 统计条窗口的样式配置。字段顺序、显隐、名称覆盖都来自用户偏好；
// anchor 是六处固定位置，layout 是水平/垂直排列。
struct PerfStatsBarConfig
{
    static PerfStatsBarConfig fromPreferences(const StreamingPreferences& prefs,
                                              const QString& language);

    bool compact = false;
    QString language = QStringLiteral("en");
    QString anchor = QStringLiteral("tc");
    QString layout = QStringLiteral("horizontal");
    QStringList order;
    QStringList hidden;
    QJsonObject overrides;
};

// 串流和设置预览共用同一份物理像素布局。
class OverlayStatsBar : public OverlayRasterWindow
{
    Q_OBJECT
public:
    OverlayStatsBar(QWindow* parent, OverlayWindowMode windowMode);

    // 解码线程调用：暂存最新采样并排队一次主线程重绘。
    void pushSample(const PerfStatsSample& sample);

    // SDL 主循环查询：已请求但尚未真正绘制的重绘。为 true 时循环要继续泵 Qt 事件，
    // 否则 update() 排队的重绘要等下一个 SDL 事件才会被处理。
    bool needsEventProcessing() const { return m_RepaintPending; }

    // 主线程调用。
    void setConfig(const PerfStatsBarConfig& config);
    void updateGeometry(int parentX, int parentY, int parentW, int parentH);
    void setDisplayed(bool displayed);

signals:
    // 首个采样到达后发一次。Session 用它关掉旧文字覆盖层，避免两条叠在一起。
    void sampleReceived();

protected:
    void paintOverlay(QPainter& painter) override;
    void hideEvent(QHideEvent* event) override;

private slots:
    void applyPendingSample();

private:
    friend class StatsBarTest;
    struct Field
    {
        QString id;
        QString label;
        QString value;
        QString unit;
        QString group;
        QColor color;
        bool showIcon = false;
        int labelRows = 1; // 0 表示标题已由上一行绘制
        int valueWidth = 0;
        int unitWidth = 0;
        int labelWidth = 0;
        int width = 0;
        QRect rect;
    };

    QList<Field> buildFields() const;
    QSize layoutFields(int availableWidth);
    QString labelFor(const QString& id) const;
    QString resolveAnchor() const;
    void relayout();

    PerfStatsBarConfig m_Config;
    PerfStatsSample m_Sample;      // 解码线程写入
    PerfStatsSample m_PaintSample; // 主线程绘制用的副本
    QMutex m_SampleMutex;
    QList<Field> m_Fields;
    QList<QLine> m_Dividers;
    qreal m_ContentScale = 1;
    bool m_HasSample = false;
    bool m_Displayed = false;
    bool m_RepaintPending = false; // 仅主线程：update() 已排队，paintOverlay 尚未执行

    int m_ParentX = 0, m_ParentY = 0, m_ParentW = 0, m_ParentH = 0;
    QPoint m_AnchorOffset;
    QFont m_ValueFont;
    QFont m_SecondaryFont; // 标签和单位
};
