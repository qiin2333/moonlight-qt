#include "streaming/video/overlaystatsbar.h"
#include <QtTest>

class TestBar : public OverlayStatsBar
{
public:
    TestBar() : OverlayStatsBar(nullptr, OverlayWindowMode::Detached) {}

    QImage snapshot()
    {
        QImage image(size() * devicePixelRatio(), QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(devicePixelRatio());
        QPainter painter(&image);
        paintOverlay(painter);
        painter.end();
        return image;
    }
};

class StatsBarTest : public QObject
{
    Q_OBJECT

    static PerfStatsSample sample()
    {
        PerfStatsSample s;
        s.hasVideo = s.processingStatsValid = s.networkStatsValid = true;
        s.rttValid = s.bandwidthValid = s.decodeMsValid = s.renderMsValid = s.encodeValid = true;
        s.videoWidth = 2560;
        s.videoHeight = 1440;
        s.codec = "HEVC 10-bit HDR";
        s.enhancement = true;
        s.totalFps = s.receivedFps = s.decodedFps = s.renderedFps = 60;
        s.rtt = 4;
        s.decodeMs = 1.8;
        s.bandwidthMbps = 28.6;
        return s;
    }

private slots:
    void geometry()
    {
        TestBar bar;
        PerfStatsBarConfig config;
        config.compact = true;
        bar.updateGeometry(0, 0, 1920, 1080);
        bar.setConfig(config);
        bar.setDisplayed(true);
        QVERIFY(!bar.isVisible());
        bar.pushSample(sample());
        const auto full = bar.snapshot();
        QVERIFY(full.height() >= 60 && full.height() < 70);
        QVERIFY(full.pixelColor(2, 1).alpha() > 0);
        QVERIFY(full.pixelColor(1, full.height() - 1).alpha() == 0);
        QVERIFY(!bar.needsEventProcessing());

        for (QString layout : { "horizontal", "vertical" }) {
            config.layout = layout;
            for (QString anchor : { "tl", "tc", "tr", "bl", "bc", "br" }) {
                config.anchor = anchor;
                bar.setConfig(config);
                for (QSize size : { QSize(320, 180), QSize(1920, 1080) }) {
                    const QRect parent(32, 41, size.width(), size.height());
                    bar.updateGeometry(parent.x(), parent.y(), parent.width(), parent.height());
                    QVERIFY(parent.contains(bar.geometry()));
                    const int dx = parent.width() - bar.width();
                    QCOMPARE(bar.x(), parent.x() + (anchor.endsWith('l')   ? 0
                                                    : anchor.endsWith('r') ? dx
                                                                           : dx / 2));
                    QCOMPARE(bar.y(),
                             parent.y() +
                                 (anchor.startsWith('t') ? 0 : parent.height() - bar.height()));
                }
            }
        }
        bar.setDisplayed(false);
        QVERIFY(!bar.isVisible());
    }

    void alignedColumns()
    {
        TestBar bar;
        PerfStatsBarConfig config;
        config.compact = true;
        config.language = "zh-CN";
        bar.updateGeometry(0, 0, 1920, 1080);
        bar.setConfig(config);
        bar.setDisplayed(true);
        auto stats = sample();
        for (double fps : { 59.9, 119.9 }) {
            stats.renderedFps = stats.decodedFps = stats.receivedFps = stats.totalFps = fps;
            bar.pushSample(stats);
            const auto image = bar.snapshot();
            const auto alpha = image.pixelColor(5, image.height() / 2).alpha();
            QVERIFY(alpha >= 145 && alpha <= 185);

            // 直接检查布局坐标，避免系统字体和缺字回退影响像素边界。
            QHash<QString, int> left;
            for (const auto& f : bar.m_Fields)
                left.insert(f.id, f.rect.left());
            QCOMPARE(left.value("rx"), left.value("hostMs"));
            QCOMPARE(left.value("decodeFps"), left.value("decodeMs"));
            QCOMPARE(left.value("renderFps"), left.value("renderMs"));
        }

        stats.encodeValid = false;
        bar.pushSample(stats);
        int shared = 0;
        for (const auto& f : bar.m_Fields) {
            QVERIFY(f.id != "hostMs");
            if (f.labelRows == 2)
                ++shared;
        }
        QCOMPARE(shared, 2);
    }

    void verticalFallback()
    {
        TestBar bar;
        PerfStatsBarConfig config;
        config.compact = true;
        config.layout = "vertical";
        config.order = QStringList{ "spec", "codec" };
        bar.updateGeometry(0, 0, 1200, 600);
        bar.setConfig(config);
        bar.setDisplayed(true);
        bar.pushSample(sample());
        for (const auto& f : bar.m_Fields)
            QVERIFY(f.id != "status");

        config.order = QStringList{ "rtt" };
        config.overrides = QJsonDocument::fromJson(R"({"en":{"rtt":{"full":"My RTT"}}})").object();
        bar.setConfig(config);
        QCOMPARE(bar.m_Fields.last().label, QStringLiteral("My RTT"));
        QCOMPARE(bar.m_Fields.at(1).value, QStringLiteral("Smooth"));
        config.overrides =
            QJsonDocument::fromJson(R"({"en":{"rtt":{"full":"My RTT","short":""}}})").object();
        bar.setConfig(config);
        QVERIFY(bar.m_Fields.last().label.isEmpty());
        QVERIFY(!bar.m_Fields.last().showIcon);
        auto stats = sample();
        stats.rttValid = false;
        bar.pushSample(stats);
        for (const auto& f : bar.m_Fields)
            QVERIFY(f.id != "status");
    }

    void sharedStageLabels()
    {
        TestBar bar;
        PerfStatsBarConfig config;
        config.compact = true;
        config.language = "zh-CN";
        bar.updateGeometry(0, 0, 1920, 1080);
        bar.setDisplayed(true);
        bar.pushSample(sample());
        auto snapshot = [&](const QString& fps, const QString& ms) {
            config.overrides =
                QJsonObject{ { "zh-CN",
                               QJsonObject{ { "decodeFps", QJsonObject{ { "short", fps } } },
                                            { "decodeMs", QJsonObject{ { "short", ms } } } } } };
            bar.setConfig(config);
            return bar.snapshot();
        };
        // 两个长标题的可见前缀完全相同。不同的原名必须分两行绘制。
        const QString prefix(300, 'M');
        const auto shared = snapshot(prefix + "A", prefix + "A");
        const auto separate = snapshot(prefix + "A", prefix + "B");
        QCOMPARE(shared.size(), separate.size());
        QVERIFY(shared != separate);
        const auto blank = snapshot("", "");
        QVERIFY(snapshot("FPS", "") != blank);
        QVERIFY(snapshot("", "ms") != blank);
        config.layout = "vertical";
        QCOMPARE(snapshot(prefix + "A", prefix + "A"), snapshot(prefix + "A", prefix + "B"));
    }

    void elidedFpsUnit()
    {
        TestBar bar;
        PerfStatsBarConfig config;
        config.compact = true;
        config.order = QStringList{ "rx" };
        bar.setDisplayed(true);
        bar.pushSample(sample());
        const QString padding(80, 'M');
        for (QString layout : { "horizontal", "vertical" }) {
            config.layout = layout;
            for (int width : { 240, 1920 }) {
                bar.updateGeometry(0, 0, width, 900);
                for (bool prefix : { false, true }) {
                    const QString title = prefix ? "fps " + padding : padding + " (FPS)";
                    config.overrides = QJsonObject{
                        { "en", QJsonObject{ { "rx", QJsonObject{ { "short", title } } } } }
                    };
                    bar.setConfig(config);
                    const auto& field = bar.m_Fields.last();
                    QCOMPARE(field.label.contains("FPS", Qt::CaseInsensitive), prefix);
                    QCOMPARE(field.unit, prefix ? QString() : QStringLiteral("FPS"));
                    if (!prefix)
                        QVERIFY(field.unitWidth >=
                                QFontMetrics(bar.m_SecondaryFont).horizontalAdvance(field.unit));
                }
            }
        }
    }

    void verticalUnitAlignment()
    {
        TestBar bar;
        PerfStatsBarConfig config;
        config.compact = true;
        config.layout = "vertical";
        const QString title = QString(80, 'M') + " (FPS)";
        config.overrides =
            QJsonObject{ { "en", QJsonObject{ { "rx", QJsonObject{ { "short", title } } } } } };
        bar.setDisplayed(true);
        bar.pushSample(sample());
        for (int width : { 240, 1600 }) {
            bar.updateGeometry(0, 0, width, 900);
            for (const auto& order : { QStringList{ "rtt", "rx" }, QStringList{ "rx", "rtt" } }) {
                config.order = order;
                bar.setConfig(config);
                QList<int> positions;
                for (const auto& field : bar.m_Fields) {
                    if (!order.contains(field.id))
                        continue;
                    QCOMPARE(field.unit,
                             field.id == "rx" ? QStringLiteral("FPS") : QStringLiteral("ms"));
                    positions.append(field.rect.right() - field.unitWidth + 1);
                }
                QCOMPARE(positions.size(), 2);
                QCOMPARE(positions.first(), positions.last());
            }
        }
    }

    void customLabels()
    {
        TestBar bar;
        PerfStatsBarConfig config;
        config.compact = true;
        config.order = QStringList{ "loss" };
        bar.updateGeometry(0, 0, 1600, 900);
        bar.setConfig(config);
        bar.setDisplayed(true);
        bar.pushSample(sample());
        const auto original = bar.snapshot();
        auto setLabel = [&](const QJsonValue& label) {
            config.overrides =
                QJsonObject{ { "en",
                               QJsonObject{ { "loss", QJsonObject{ { "short", label } } } } } };
            bar.setConfig(config);
            return bar.snapshot();
        };
        QCOMPARE(setLabel(123), original);
        const auto empty = setLabel(QStringLiteral(""));
        QVERIFY(empty.width() < original.width());
        QCOMPARE(setLabel(QStringLiteral("  \t ")), empty);
        QCOMPARE(setLabel(QStringLiteral("Net\nloss")), setLabel(QStringLiteral("Net loss")));
        const auto symbol = setLabel(QStringLiteral("📉"));
        QVERIFY(symbol.width() < original.width() + 18);
        const auto longName = setLabel(QString(10000, QChar(0x6d4b)));
        QVERIFY(longName.width() <= original.width() + 155);
        auto changed = sample();
        changed.lossPct = 0.75;
        bar.pushSample(changed);
        QVERIFY(bar.snapshot() != longName);
        for (const QString id : { "spec", "codec" }) {
            config.order = QStringList{ id };
            config.overrides = QJsonObject{
                { "en", QJsonObject{ { id, QJsonObject{ { "short", QString(4096, 'W') } } } } }
            };
            bar.updateGeometry(0, 0, 240, 320);
            bar.setConfig(config);
            const auto before = bar.snapshot();
            changed.videoWidth = 1920;
            changed.codec = "AV1";
            bar.pushSample(changed);
            QVERIFY(bar.snapshot() != before);
            changed = sample();
            bar.pushSample(changed);
        }
    }

    void customization()
    {
        TestBar bar;
        PerfStatsBarConfig config;
        config.compact = true;
        config.order = QStringList{ "renderFps", "rtt" };
        bar.updateGeometry(0, 0, 1200, 600);
        bar.setConfig(config);
        bar.setDisplayed(true);
        auto stats = sample();
        bar.pushSample(stats);
        const auto mini = bar.snapshot();
        QVERIFY(mini.height() <= 42);
        config.overrides =
            QJsonDocument::fromJson(R"({"en":{"rtt":{"short":"Round trip"}}})").object();
        bar.setConfig(config);
        QVERIFY(bar.snapshot().width() > mini.width());
        config.hidden = QStringList{ "rtt" };
        bar.setConfig(config);
        const auto hidden = bar.snapshot();
        QVERIFY(hidden.width() < mini.width());
        stats.rtt = 100;
        bar.pushSample(stats);
        QVERIFY(bar.snapshot() == hidden);
        config.hidden.clear();
        bar.setConfig(config);
        const auto alert = bar.snapshot();
        int red = 0;
        for (int y = 0; y < alert.height(); ++y)
            for (int x = 0; x < alert.width(); ++x) {
                const auto pixel = alert.pixelColor(x, y);
                if (pixel.red() > 200 && pixel.green() < 160)
                    ++red;
            }
        QVERIFY(red > 5);
    }
};

QTEST_MAIN(StatsBarTest)
#include "main.moc"
