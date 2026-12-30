#include "overlaystatsbar.h"
#include "perfstatscatalog.h"

#include <QDateTime>
#include <QFontMetrics>
#include <QHideEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmapCache>
#include <QScreen>
#include <QSvgRenderer>
#include <QThread>
#include <QtMath>

namespace {
constexpr int kPadding = 13;
constexpr int kGap = 14;
constexpr int kRow = 27;
constexpr int kIcon = 18;
constexpr int kMoon = 22;
const QColor textColor("#F3F7FC"), muted("#BCCADB"), mint("#80EED2");
const QColor warning("#F2C14E"), critical("#FF877B");

const QHash<QString, QByteArray> paths = {
    { "renderFps", "M3 4h18v13H3z M8 21h8 M12 17v4 M10 8l4 2.5-4 2.5z" },
    { "rtt", "M2 13h5l3-9 4 16 3-7h5" },
    { "loss", "M7 17H3V4h18v13h-4 M12 9v12 M8 17l4 4 4-4" },
    { "bitrate", "M3 19a10 10 0 1 1 18 0 M12 16l5-6 M11 16a1 1 0 1 0 2 0a1 1 0 1 0-2 0" },
    { "rx", "M12 3v12 M7 10l5 5 5-5 M3 15v5h18v-5" },
    { "decodeFps",
      "M5 5h14v14H5z M9 9h6v6H9z M9 2v3 M15 2v3 M9 19v3 M15 19v3 M2 9h3 M2 15h3 M19 9h3 M19 15h3" },
    { "hostMs", "M12 5a8 8 0 1 0 .01 0 M9 2h6 M12 17V9 M9 12l3-3 3 3" },
    { "decodeMs", "M12 5a8 8 0 1 0 .01 0 M9 2h6 M12 9v8 M9 14l3 3 3-3" },
    { "renderMs", "M12 5a8 8 0 1 0 .01 0 M9 2h6 M10 10l5 3-5 3z" },
};

// 仅限制绘制用的副本，不改动用户保存的名称。避免超长配置进入字体排版。
QString displayLabel(const QString& raw)
{
    QString text = raw.left(256);
    if (!text.isEmpty() && text.at(text.size() - 1).isHighSurrogate())
        text.chop(1);
    return text.simplified();
}

bool startsWithSymbol(const QString& text)
{
    if (text.isEmpty())
        return false;
    const auto first = text.toUcs4().first();
    return QChar::category(first) == QChar::Symbol_Other ||
           QChar::category(first) == QChar::Symbol_Math ||
           (text.size() > 1 && text.at(1).unicode() == 0xfe0f);
}

void drawIcon(QPainter& painter, const QString& id, const QColor& color, QPoint point)
{
    const QString key = QStringLiteral("perfstat/") + id + color.name();
    QPixmap image;
    if (!QPixmapCache::find(key, &image)) {
        const QByteArray svg =
            QByteArrayLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
                              "<path fill='none' stroke-linecap='round' stroke-linejoin='round' "
                              "stroke-width='1.8' stroke='") +
            color.name().toLatin1() + "' d='" + paths.value(id) + "'/></svg>";
        QSvgRenderer renderer(svg);
        image = QPixmap(kIcon, kIcon);
        image.fill(Qt::transparent);
        QPainter iconPainter(&image);
        renderer.render(&iconPainter);
        iconPainter.end();
        QPixmapCache::insert(key, image);
    }
    painter.drawPixmap(point, image);
}

// 与 Android MoonPhaseUtils 一致，按当地时间划分八个月相。
void drawMoon(QPainter& painter, const QRect& rect)
{
    const QDateTime epoch(QDate(2000, 1, 6), QTime(18, 14));
    const double cycles = epoch.secsTo(QDateTime::currentDateTime()) / (86400.0 * 29.530588853);
    const int phase = qRound(cycles * 8) & 7;
    painter.save();
    painter.translate(rect.center() + QPoint(0, 1));
    painter.setPen(QPen(QColor("#8091A5"), 0.8));
    painter.setBrush(QColor("#465266"));
    painter.drawEllipse(QPointF(), 10, 10);
    QPainterPath face;
    face.addEllipse(QPointF(), 10, 10);
    painter.setClipPath(face);
    if (phase != 0) {
        if (phase > 4)
            painter.scale(-1, 1);
        const int age = qMin(phase, 8 - phase);
        QPainterPath light;
        light.addRect(0, -10, 10, 20);
        QPainterPath shadow;
        shadow.addEllipse(QPointF(), 7, 10);
        if (age == 1)
            light = light.subtracted(shadow);
        if (age == 3)
            light = light.united(shadow);
        painter.fillPath(age == 4 ? face : light, QColor("#FFEBB3"));
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(35, 34, 40, 36));
    painter.drawEllipse(QPointF(-4, -2), 2.5, 2.5);
    painter.drawEllipse(QPointF(4, 3), 2, 2);
    painter.drawEllipse(QPointF(2, -5), 1.3, 1.3);
    painter.restore();
}

// Android 的 RTT、解码阈值。这里的 loss 是缺失帧占比，FPS 基准为窗口内总帧率。
int severity(const QString& id, const PerfStatsSample& s)
{
    if (id == "rtt" && s.rttValid)
        return s.rtt >= 80 ? 2 : s.rtt >= 40;
    if (id == "loss")
        return s.lossPct >= 5 ? 2 : s.lossPct >= 1;
    if (id == "decodeMs")
        return s.decodeMs >= 15 ? 2 : s.decodeMs * s.totalFps > 1000;
    if ((id == "renderFps" || id == "decodeFps") && s.totalFps > 0) {
        const double fps = id == "renderFps" ? s.renderedFps : s.decodedFps;
        return fps < s.totalFps * 0.8 ? 2 : fps < s.totalFps * 0.95;
    }
    return -1; // 无可用的健康度指标，不推断串流状态。
}
} // namespace

PerfStatsBarConfig PerfStatsBarConfig::fromPreferences(const StreamingPreferences& prefs,
                                                       const QString& language)
{
    PerfStatsBarConfig config;
    config.compact = prefs.perfStatsCompact;
    config.language = language;
    config.anchor = prefs.perfStatsAnchor;
    config.layout = prefs.perfStatsLayout;
    config.order = PerfStatsCatalog::resolveOrder(prefs.perfStatsOrder);
    config.hidden = PerfStatsCatalog::parseIdList(prefs.perfStatsHidden);
    config.overrides = PerfStatsCatalog::parseOverrides(prefs.perfStatsNames);
    return config;
}

OverlayStatsBar::OverlayStatsBar(QWindow* parent, OverlayWindowMode windowMode)
    : OverlayRasterWindow(parent, windowMode)
{
    setFlags(OverlayWindowPolicy::flags(windowMode, true));

    QSurfaceFormat fmt;
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);

    m_ValueFont = QGuiApplication::font();
    m_ValueFont.setPixelSize(16);
    m_ValueFont.setWeight(QFont::Normal);
    m_SecondaryFont = m_ValueFont;
    m_SecondaryFont.setPixelSize(14);
    m_ValueFont.setWeight(QFont::DemiBold);
    connect(this, &QWindow::screenChanged, this, &OverlayStatsBar::relayout);
}

void OverlayStatsBar::pushSample(const PerfStatsSample& sample)
{
    {
        QMutexLocker locker(&m_SampleMutex);
        m_Sample = sample;
    }
    // Session already dispatches decoder samples to the Qt thread. Apply them
    // directly there so the SDL loop does not need a second queued wake after
    // it has drained the Session event. Preview updates are also on this thread.
    if (QThread::currentThread() == thread()) {
        applyPendingSample();
    } else {
        QMetaObject::invokeMethod(this, "applyPendingSample", Qt::QueuedConnection);
    }
}

void OverlayStatsBar::applyPendingSample()
{
    {
        // 解码线程在写 m_Sample，主线程只读副本
        QMutexLocker locker(&m_SampleMutex);
        m_PaintSample = m_Sample;
    }
    const bool firstSample = !m_HasSample;
    m_HasSample = true;
    if (firstSample) {
        emit sampleReceived();
    }
    if (!m_Displayed) {
        return;
    }
    relayout();
    if (!isVisible()) {
        show();
        raise();
    }
}

void OverlayStatsBar::setConfig(const PerfStatsBarConfig& config)
{
    m_Config = config;
    relayout();
}

void OverlayStatsBar::updateGeometry(int parentX, int parentY, int parentW, int parentH)
{
    // A pure translation preserves the anchor and all text metrics.
    if (isVisible() && parentW == m_ParentW && parentH == m_ParentH) {
        m_ParentX = parentX;
        m_ParentY = parentY;
        const QPoint target = QPoint(parentX, parentY) + m_AnchorOffset;
        if (position() != target) {
            setPosition(target);
        }
        return;
    }

    m_ParentX = parentX;
    m_ParentY = parentY;
    m_ParentW = parentW;
    m_ParentH = parentH;
    relayout();
}

void OverlayStatsBar::setDisplayed(bool displayed)
{
    if (m_Displayed == displayed) {
        return;
    }
    m_Displayed = displayed;
    if (displayed) {
        if (!m_HasSample) {
            // 首个采样到达前不显示空壳，避免开流时闪一个只有月相的空框。
            return;
        }
        relayout();
        show();
        raise();
    } else {
        hide();
    }
}

QString OverlayStatsBar::labelFor(const QString& id) const
{
    return PerfStatsCatalog::resolveLabel(id, m_Config.language, m_Config.compact,
                                          m_Config.overrides);
}

QString OverlayStatsBar::resolveAnchor() const
{
    const QStringList valid = { QStringLiteral("tl"), QStringLiteral("tc"), QStringLiteral("tr"),
                                QStringLiteral("bl"), QStringLiteral("bc"), QStringLiteral("br") };
    return valid.contains(m_Config.anchor) ? m_Config.anchor : QStringLiteral("tc");
}

// 字段序列按用户顺序与显隐过滤，数值条件沿用现有覆盖层的现状逻辑：
// 规格与编解码格式要求解码器就绪；解码/渲染帧率要求有处理统计，解码/渲染
// 耗时各自要求有有效采样（PyroWave surface 模式量到的是 GPU 提交，不算解码
// 耗时）；网络组要有网络统计；视频增强只在增强启用时出现；主机处理耗时要有主机
// 延迟采样；RTT 无数据显示 N/A。
QList<OverlayStatsBar::Field> OverlayStatsBar::buildFields() const
{
    QList<Field> fields;
    int worst = -1;
    QString issue;
    const bool vertical = m_Config.layout == "vertical";

    const QStringList order =
        !m_Config.order.isEmpty() ? m_Config.order : PerfStatsCatalog::defaultOrder();

    for (const QString& id : order) {
        if (m_Config.hidden.contains(id)) {
            continue;
        }

        Field field;
        field.id = id;
        // 竖排优先尊重用户选定的短标题（包括空串），否则回退到已配置的全名。
        bool custom = false;
        QString raw = PerfStatsCatalog::resolveLabel(id, m_Config.language, m_Config.compact,
                                                     m_Config.overrides, &custom);
        const bool metric = paths.contains(id);
        if (m_Config.compact && !custom && ((vertical && metric) || id == "enhance"))
            raw = PerfStatsCatalog::resolveLabel(id, m_Config.language, false, m_Config.overrides,
                                                 &custom);
        const QString label = displayLabel(raw);
        const bool iconOnly = !vertical && m_Config.compact && (id == "rtt" || id == "bitrate");
        field.showIcon = metric && (vertical || iconOnly) &&
                         (!custom || (!label.isEmpty() && !startsWithSymbol(label)));
        if (custom || (metric && !iconOnly))
            field.label = label;

        if (id == QLatin1String("rx")) {
            if (!m_PaintSample.hasVideo)
                continue;
            field.value = QString::number(m_PaintSample.receivedFps, 'f', 1);
            field.unit = QStringLiteral("FPS");
        } else if (id == QLatin1String("rtt")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.networkStatsValid)
                continue;
            if (!m_PaintSample.rttValid) {
                field.value = QStringLiteral("N/A");
            } else {
                field.value = QString::number(m_PaintSample.rtt);
                field.unit = m_Config.compact
                                 ? QStringLiteral("ms")
                                 : QStringLiteral("± %1 ms").arg(m_PaintSample.rttVariance);
            }
        } else if (id == QLatin1String("loss")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.networkStatsValid)
                continue;
            field.value = QString::number(m_PaintSample.lossPct, 'f', 2);
            field.unit = QStringLiteral("%");
        } else if (id == QLatin1String("bitrate")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.networkStatsValid)
                continue;
            if (!m_PaintSample.bandwidthValid) {
                field.value = QStringLiteral("N/A");
            } else {
                field.value = QString::number(m_PaintSample.bandwidthMbps, 'f', 2);
                field.unit = QStringLiteral("Mbps");
            }
        } else if (id == QLatin1String("decodeFps")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.processingStatsValid)
                continue;
            field.value = QString::number(m_PaintSample.decodedFps, 'f', 1);
            field.unit = QStringLiteral("FPS");
        } else if (id == QLatin1String("renderFps")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.processingStatsValid)
                continue;
            field.value = QString::number(m_PaintSample.renderedFps, 'f', 1);
            field.unit = QStringLiteral("FPS");
        } else if (id == QLatin1String("spec")) {
            if (!m_PaintSample.hasVideo)
                continue;
            field.value = QStringLiteral("%1×%2 @ %3")
                              .arg(m_PaintSample.videoWidth)
                              .arg(m_PaintSample.videoHeight)
                              .arg(m_PaintSample.totalFps, 0, 'f', 0);
        } else if (id == QLatin1String("codec")) {
            if (!m_PaintSample.hasVideo)
                continue;
            field.value = m_PaintSample.codec;
        } else if (id == QLatin1String("enhance")) {
            // 现状逻辑：增强关闭时整个字段不出现，而不是显示"关闭"。
            if (!m_PaintSample.enhancement)
                continue;
            field.value = !label.isEmpty()
                              ? label
                              : PerfStatsCatalog::resolveLabel(id, m_Config.language, false, {});
            field.label.clear();
        } else if (id == QLatin1String("decodeMs")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.decodeMsValid)
                continue;
            field.value = QString::number(m_PaintSample.decodeMs, 'f', 2);
            field.unit = QStringLiteral("ms");
        } else if (id == QLatin1String("renderMs")) {
            if (!m_PaintSample.hasVideo || !m_PaintSample.renderMsValid)
                continue;
            field.value = QString::number(m_PaintSample.renderMs, 'f', 2);
            field.unit = QStringLiteral("ms");
        } else if (id == QLatin1String("hostMs")) {
            if (!m_PaintSample.encodeValid)
                continue;
            field.value = QString::number(m_PaintSample.encodeMs, 'f', 2);
            field.unit = QStringLiteral("ms");
        } else {
            continue;
        }

        if (!metric) {
            field.group = "meta";
            field.color = id == "enhance" ? mint : textColor;
        } else {
            field.group = field.unit == "FPS" ? "frames" : id.endsWith("Ms") ? "times" : "network";
            if (field.unit == "FPS" && field.label.contains("FPS", Qt::CaseInsensitive))
                field.unit.clear();
            const int level = severity(id, m_PaintSample);
            field.color = level == 2          ? critical
                          : level == 1        ? warning
                          : id == "renderFps" ? mint
                                              : textColor;
            if (level > worst ||
                (level == worst && level > 0 && (id == "decodeMs" || id == "loss"))) {
                worst = level;
                issue = id;
            }
        }
        fields.append(field);
    }

    Field moon;
    moon.id = "moon";
    moon.group = "meta";
    fields.prepend(moon);
    if (worst > 0 || (vertical && worst == 0)) {
        Field state;
        state.id = "status";
        state.group = "meta";
        state.color = worst == 2 ? critical : worst == 1 ? warning : mint;
        const bool zh = m_Config.language.startsWith("zh");
        if (worst == 0)
            state.value = zh ? QStringLiteral("流畅") : QStringLiteral("Smooth");
        else if (issue == "decodeMs")
            state.value = zh ? QStringLiteral("解码过慢") : QStringLiteral("Slow decode");
        else if (issue == "loss")
            state.value = zh ? QStringLiteral("网络丢帧") : QStringLiteral("Frame loss");
        else if (issue == "rtt")
            state.value = zh ? QStringLiteral("高延迟") : QStringLiteral("High RTT");
        else
            state.value = zh ? QStringLiteral("帧率下降") : QStringLiteral("FPS drop");
        fields.insert(fields.at(1).id == "spec" ? 2 : 1, state);
    }
    return fields;
}

QSize OverlayStatsBar::layoutFields(int availableWidth)
{
    const bool vertical = m_Config.layout == "vertical";
    const QFontMetrics value(m_ValueFont), small(m_SecondaryFont);
    const int limit = qMax(1, availableWidth - 2 * kPadding);
    m_Dividers.clear();
    int columnWidth = 0;
    if (vertical) {
        for (const Field& f : m_Fields)
            columnWidth = qMax(columnWidth, small.horizontalAdvance(f.unit));
    }

    const auto labelLimit = [limit](int fixed) {
        return qBound(0, limit - fixed - 10, 144);
    };
    // 先测量不含单位和标题的宽度。FPS 可能随长标题一起被截断，
    // 必须在排版第一行之前将恢复的单位计入整列宽度。
    for (Field& f : m_Fields) {
        const bool metric = paths.contains(f.id);
        const int iconWidth = f.showIcon ? kIcon + 5 : 0;
        f.valueWidth = (metric ? value : small).horizontalAdvance(f.value);
        int number = f.valueWidth + 2;
        if (metric) {
            // 为常见数值预留固定列宽，避免每次采样时整个条左右跳动。
            const QString digits = f.id == "rtt" ? "88" : f.group == "frames" ? "88.8" : "88.88";
            number = qMax(number, value.horizontalAdvance(digits));
        }
        // 先为值和单位留出空间，再省略标题。规格和编码格式也必须保留值。
        if (f.id == "enhance" && number > 144) {
            f.value = small.elidedText(f.value, Qt::ElideRight, 142);
            f.valueWidth = small.horizontalAdvance(f.value);
            number = f.valueWidth + 2;
        }
        f.width = number + (metric ? iconWidth + 5 : 0);
        f.labelWidth = small.horizontalAdvance(f.label);
        if (f.group == "frames" && f.unit.isEmpty()) {
            const int available = labelLimit(f.width + columnWidth);
            if (f.labelWidth > available && !small.elidedText(f.label, Qt::ElideRight, available)
                                                 .contains("FPS", Qt::CaseInsensitive)) {
                if (vertical)
                    columnWidth = qMax(columnWidth, small.horizontalAdvance(QStringLiteral("FPS")));
                else
                    f.unit = QStringLiteral("FPS");
            }
        }
    }

    // 只合并相邻同类字段，避免分组打乱用户保存的顺序。
    struct Block
    {
        QString group;
        QList<Field*> cells;
        int width = 0;
    };
    QList<Block> blocks;
    int fullWidth = 0;
    int widest = 0;
    for (Field& f : m_Fields) {
        const bool metric = paths.contains(f.id);
        f.unitWidth = vertical ? columnWidth : small.horizontalAdvance(f.unit);
        const int fixed = f.width + (metric ? f.unitWidth : 0);
        // 窄窗口下首个规格标题也要给月相留位。
        const bool besideMoon = !metric && blocks.size() == 1 && blocks.first().cells.size() == 1;
        const int available = labelLimit(fixed + (besideMoon ? kMoon + kGap : 0));
        if (f.labelWidth > available) {
            f.label = small.elidedText(f.label, Qt::ElideRight, available);
            // 其他行撑宽单位列后，以最终可见的标题判断是否需要补回 FPS。
            if (vertical && f.group == "frames" && !f.label.contains("FPS", Qt::CaseInsensitive))
                f.unit = QStringLiteral("FPS");
            f.labelWidth = small.horizontalAdvance(f.label);
        }
        if (!f.label.isEmpty())
            f.labelWidth += 7;
        f.width = f.id == "moon" ? kMoon : f.labelWidth + fixed;
        if (vertical && metric)
            f.width = qMax(f.width, 220);
        f.width = qMin(f.width, limit);
        if (blocks.isEmpty() || blocks.last().group != f.group || (vertical && metric) ||
            (vertical && blocks.last().cells.last()->id == "status") ||
            blocks.last().width + kGap + f.width > limit) {
            blocks.append(Block{ f.group, {}, 0 });
        }
        Block& block = blocks.last();
        block.width += (block.cells.isEmpty() ? 0 : kGap) + f.width;
        block.cells.append(&f);
        widest = qMax(widest, block.width);
        fullWidth += f.width + kGap;
    }

    // 完整横排布局使用两行两列；窗口太窄时，按组逐行排列。
    const bool paired =
        !vertical && blocks.size() == 4 && m_Fields.size() >= 9 && 2 * widest + 24 <= limit;
    const bool single = !vertical && !paired && fullWidth - kGap <= limit;
    // 两行独立平分剩余空间会让同列图标随单位和数值宽度错位。
    // 每个分区按列取最大宽度，文字过长放不下时才退回各行独立排版。
    if (!vertical && !single) {
        const int columns = paired ? 2 : 1;
        for (int col = 0; col < columns; ++col) {
            QList<int> widths;
            for (int i = col; i < blocks.size(); i += columns) {
                const Block& row = blocks.at(i);
                if (row.group == "meta")
                    continue;
                for (int j = 0; j < row.cells.size(); ++j) {
                    if (j == widths.size())
                        widths.append(0);
                    widths[j] = qMax(widths.at(j), row.cells.at(j)->width);
                }
            }
            int total = 0;
            for (int cell : widths)
                total += cell + kGap;
            total -= kGap;
            if (total > widest)
                continue;
            for (int i = col; i < blocks.size(); i += columns) {
                Block& row = blocks[i];
                if (row.group == "meta" || row.cells.size() != widths.size())
                    continue;
                row.width = total;
                for (int j = 0; j < widths.size(); ++j)
                    row.cells.at(j)->width = widths.at(j);
            }
        }
    }
    const int width = single ? fullWidth - kGap : paired ? 2 * widest + 24 : widest;
    int x = 0, y = 6;
    for (int i = 0; i < blocks.size(); ++i) {
        const Block& block = blocks.at(i);
        if (i && !single && (!paired || i % 2 == 0)) {
            y += kRow;
            if (vertical && block.group != blocks.at(i - 1).group) {
                m_Dividers.append(QLine(kPadding, y + 6, width + kPadding, y + 6));
                y += 12;
            }
            x = 0;
        }
        if (paired && i % 2)
            x = widest + 24;
        const int extra = single ? 0 : widest - block.width;
        const int count = block.cells.size();
        for (int j = 0; j < count; ++j) {
            Field& f = *block.cells.at(j);
            const int offset = count > 1 ? extra * j / (count - 1) : 0;
            f.rect =
                QRect(kPadding + x + offset, y, count == 1 && !single ? widest : f.width, kRow);
            x += f.width + kGap;
        }
    }
    // 两行的字段顺序兼容时共用标题。主机未上报耗时等情况下，空出缺失的列。
    if (paired && m_Config.compact) {
        for (int col = 0; col < 2; ++col) {
            const Block& upper = blocks.at(col);
            const Block& lower = blocks.at(col + 2);
            if (upper.group != "frames" || lower.group != "times")
                continue;

            QList<Field*> matches;
            int next = 0;
            for (Field* time : lower.cells) {
                const QString fpsId = time->id == "hostMs"     ? "rx"
                                      : time->id == "decodeMs" ? "decodeFps"
                                                               : "renderFps";
                while (next < upper.cells.size() && upper.cells.at(next)->id != fpsId)
                    ++next;
                if (next == upper.cells.size() || time->width > upper.cells.at(next)->rect.width())
                    break;
                matches.append(upper.cells.at(next++));
            }
            if (matches.size() != lower.cells.size())
                continue;
            for (int j = 0; j < matches.size(); ++j) {
                Field& fps = *matches.at(j);
                Field& time = *lower.cells.at(j);
                time.rect.moveLeft(fps.rect.left());
                // 省略后的前缀可能相同，必须同时比较配置中未截断的完整短标题。
                if (time.id != "hostMs" && !fps.label.isEmpty() && fps.label == time.label &&
                    labelFor(fps.id) == labelFor(time.id)) {
                    fps.labelRows = 2;
                    time.labelRows = 0;
                }
            }
        }
    }
    if (paired)
        m_Dividers.append(QLine(kPadding + widest + 12, 10, kPadding + widest + 12, y + kRow - 4));
    return QSize(width + 2 * kPadding, y + kRow + 6);
}

void OverlayStatsBar::relayout()
{
    if (!m_Displayed || !m_HasSample || m_ParentW <= 0 || m_ParentH <= 0)
        return;
    m_Fields = buildFields();
    const qreal dpr = devicePixelRatio();
    // 极小窗口先按最小可读列宽排版，再整体缩放，避免裁掉尾部指标。
    const QSize pixels = layoutFields(qMax(240, qFloor(m_ParentW * dpr)));
    m_ContentScale =
        qMin(qreal(1), qMin(m_ParentW * dpr / pixels.width(), m_ParentH * dpr / pixels.height()));
    const int winW = qMin(m_ParentW, qCeil(pixels.width() * m_ContentScale / dpr));
    const int winH = qMin(m_ParentH, qCeil(pixels.height() * m_ContentScale / dpr));
    const QString anchor = resolveAnchor();
    const int dx = m_ParentW - winW;
    m_AnchorOffset = QPoint(anchor.endsWith('c')   ? dx / 2
                            : anchor.endsWith('r') ? dx
                                                   : 0,
                            anchor.startsWith('b') ? m_ParentH - winH : 0);
    setGeometry(QRect(QPoint(m_ParentX, m_ParentY) + m_AnchorOffset, QSize(winW, winH)));
    // SDL must keep pumping Qt events until paintOverlay consumes this update.
    m_RepaintPending = true;
    update();
}

void OverlayStatsBar::hideEvent(QHideEvent* event)
{
    // 隐藏之后排队中的重绘不会再执行，别让 SDL 循环为此一直泵事件。
    m_RepaintPending = false;
    QRasterWindow::hideEvent(event);
}

void OverlayStatsBar::paintOverlay(QPainter& painter)
{
    m_RepaintPending = false;
    painter.save();
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(0, 0, width(), height(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    painter.setRenderHint(QPainter::Antialiasing);
    const qreal dpr = devicePixelRatio();
    // 字号与间距用物理像素，避免 Retina 等高 DPI 屏幕二次放大。
    painter.scale(1 / dpr, 1 / dpr);
    const qreal w = width() * dpr, h = height() * dpr;
    const QString anchor = resolveAnchor();
    const bool top = anchor.startsWith('t');
    const int radius = 15;
    QRectF bg(0, 0, w, h);
    bg.adjust(anchor.endsWith('l') ? -radius : 0, top ? -radius : 0,
              anchor.endsWith('r') ? radius : 0, top ? 0 : radius);
    QLinearGradient gradient(0, top ? 0 : h, 0, top ? h : 0);
    // 仅调整底色透明度，文字与图标保持不透明。
    gradient.setColorAt(0, QColor(10, 17, 27, 181));
    gradient.setColorAt(1, QColor(13, 24, 38, 148));
    painter.setBrush(gradient);
    painter.setPen(QColor(255, 255, 255, 36));
    painter.drawRoundedRect(bg.adjusted(.5, .5, -.5, -.5), radius, radius);
    painter.scale(m_ContentScale, m_ContentScale);
    for (const QLine& line : m_Dividers)
        painter.drawLine(line);

    const bool vertical = m_Config.layout == "vertical";
    const QFontMetrics small(m_SecondaryFont);
    for (const Field& f : m_Fields) {
        QRect r = f.rect;
        if (f.id == "moon") {
            r.setWidth(kMoon);
            drawMoon(painter, r);
            continue;
        }
        painter.setFont(m_SecondaryFont);
        if (!paths.contains(f.id)) {
            painter.setPen(f.color);
            const QString text = f.label.isEmpty() ? f.value : f.label + " " + f.value;
            painter.drawText(r, Qt::AlignVCenter | Qt::AlignLeft,
                             small.horizontalAdvance(text) <= r.width()
                                 ? text
                                 : small.elidedText(text, Qt::ElideRight, r.width()));
            continue;
        }
        const QColor secondary = f.color == textColor ? muted : f.color;
        if (f.showIcon) {
            drawIcon(painter, f.id, secondary, QPoint(r.left(), r.top() + (kRow - kIcon + 1) / 2));
            r.setLeft(r.left() + kIcon + 5);
        }
        if (!vertical) {
            const int content = f.labelWidth + f.valueWidth + 5 + f.unitWidth;
            r.setWidth(qMin(r.width(), content));
        }
        const QRect unit(r.right() - f.unitWidth + 1, r.top(), f.unitWidth, r.height());
        painter.setPen(f.color == textColor || f.color == mint ? muted : f.color);
        painter.drawText(unit, Qt::AlignVCenter | Qt::AlignLeft, f.unit);
        r.setRight(unit.left() - 6);
        if (!f.label.isEmpty() && f.labelRows > 0) {
            const int available = qMax(0, r.width() - f.valueWidth - 5);
            painter.drawText(QRect(r.topLeft(), QSize(available, r.height() * f.labelRows)),
                             Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, f.label);
        }
        painter.setFont(m_ValueFont);
        painter.setPen(f.color);
        painter.drawText(r, Qt::AlignVCenter | Qt::AlignRight, f.value);
    }
    painter.restore();
}
