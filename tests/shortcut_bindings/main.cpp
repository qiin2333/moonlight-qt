#include <QtTest>
#include <QSettings>
#include <QTemporaryDir>
#include "gui/shortcuttext.h"
#include "settings/shortcutbindings.h"
#include "settings/shortcutstore.h"

namespace {
QKeySequence host(Qt::Key key)
{
    return ShortcutText::forwardedSequence(key, false);
}

QVariantList actions()
{
    QVariantList rows;
    for (const auto key : QStringLiteral("QZSVEM")) {
        rows.append(QVariantMap{ { "action", QString(key) }, { "title", QString(key) } });
    }
    return rows;
}
}

class ShortcutTests : public QObject
{
    Q_OBJECT
    QTemporaryDir config;

private slots:
    void initTestCase()
    {
        QVERIFY(config.isValid());
        QCoreApplication::setOrganizationName("MoonlightTests");
        QCoreApplication::setApplicationName("ShortcutBindings");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config.path());
    }

    void init() { QSettings().clear(); }

    void settingsBinding()
    {
        ShortcutStore store(actions(), host);
        const QString original = store.defaultText("settings");
        QVERIFY(store.apply("settings", "Ctrl+Shift+J", "save").isEmpty());
        QVERIFY(store.modified().contains("settings"));
        QVERIFY(store.apply("settings", "disabled", "save").isEmpty());
        QVERIFY(store.text("settings").isEmpty());
        QVERIFY(store.apply("settings", "default", "save").isEmpty());
        QCOMPARE(store.text("settings"), original);
        QVERIFY(!store.modified().contains("settings"));
    }

    void physicalModifiers()
    {
        ShortcutStore store(actions(), host);
        for (const auto modifier : { Qt::ControlModifier, Qt::MetaModifier }) {
            const auto mods = modifier | Qt::AltModifier | Qt::ShiftModifier;
            const auto candidate = store.compose("F13", int(mods));
            QVERIFY(store.apply("V", candidate.value("value").toString(), "save").isEmpty());
            const auto chord = ShortcutBindings::stream(Qt::Key_V);
            QCOMPARE(chord.key, int(Qt::Key_F13));
            QCOMPARE(chord.mods, mods);
            QCOMPARE(store.text("V"), candidate.value("label").toString());
        }
#ifdef Q_OS_MACOS
        QCOMPARE(store.compose("K", int(Qt::MetaModifier)).value("value").toString(),
                 QString("Ctrl+K"));
        QCOMPARE(store.compose("K", int(Qt::ControlModifier)).value("value").toString(),
                 QString("Meta+K"));
        QVERIFY(!store.apply("V", "Ctrl+Q", "save").isEmpty());
#endif
    }

    void persistence()
    {
        ShortcutStore store(actions(), host);
        QCOMPARE(store.hostConflict(Qt::Key_V), QString("V"));
        QVERIFY(store.apply("V", "Ctrl+Shift+P", "save").isEmpty());
        QVERIFY(store.hostConflict(Qt::Key_V).isEmpty());
        QCOMPARE(ShortcutBindings::stream(Qt::Key_V).key, int(Qt::Key_P));
        QVERIFY(store.apply("S", "disabled", "save").isEmpty());
        ShortcutStore restored(actions(), host);
        QCOMPARE(restored.text("V"), store.text("V"));
        QVERIFY(restored.text("S").isEmpty());
        QCOMPARE(ShortcutBindings::stream(Qt::Key_S).key, 0);
        QVERIFY(restored.resetAll().isEmpty());
        QCOMPARE(restored.text("S"), restored.defaultText("S"));
        QVERIFY(restored.undo().isEmpty());
        QVERIFY(restored.text("S").isEmpty());
        QVERIFY(!restored.canUndo());
    }

    void conflicts()
    {
        ShortcutStore store(actions(), host);
        const auto quit = ShortcutBindings::sequence(ShortcutBindings::standard(Qt::Key_Q))
                              .toString(QKeySequence::PortableText);
        const auto plan = store.preview("V", quit);
        QVERIFY(plan.value("canSwap").toBool());
        QVERIFY(!plan.value("canReplace").toBool());
        QVERIFY(!store.apply("V", quit, "save").isEmpty());
        QVERIFY(!store.apply("V", quit, "replace").isEmpty());
        QVERIFY(store.apply("V", quit, "swap").isEmpty());
        QCOMPARE(store.hostConflict(Qt::Key_V), QString("Q"));
        QVERIFY(!store.apply("Q", "default", "save").isEmpty());
        QVERIFY(store.apply("Q", "default", "swap").isEmpty());
        QVERIFY(store.modified().isEmpty());
        QVERIFY(store.apply("V", "F15", "save").isEmpty());
        QVERIFY(store.apply("S", "F15", "replace").isEmpty());
        QVERIFY(store.text("V").isEmpty());
        QVERIFY(store.apply("find", "F15", "save").isEmpty());
        QVERIFY(!store.apply("search", "F15", "save").isEmpty());
    }

    void invalid()
    {
        ShortcutStore store(actions(), host);
        for (auto value :
             { "Q", "Shift+Z", "Alt+F4", "Ctrl+W, Ctrl+E", "Escape", "disabled", "F1", "" })
            QVERIFY2(!store.apply("Q", value, "save").isEmpty(), value);
        QVERIFY(!store.apply("Z", "disabled", "save").isEmpty());
        QVERIFY(!store.apply("find", "Ctrl+C", "save").isEmpty());
        QVERIFY(!store.apply("other", "F2", "save").isEmpty());
        QVERIFY(store.modified().isEmpty());
    }

    void staleWriter()
    {
        ShortcutStore a(actions(), host);
        ShortcutStore b(actions(), host);
        QVERIFY(a.apply("S", "F7", "save").isEmpty());
        QVERIFY(!b.apply("V", "F8", "save").isEmpty());
        ShortcutStore reader(actions(), host);
        QCOMPARE(reader.text("S"), QString("F7"));
        QCOMPARE(reader.text("V"), reader.defaultText("V"));
    }

    void record()
    {
        ShortcutStore store(actions(), host);
        QWindow window;
        window.show();
        window.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), &window);
        QSignalSpy spy(&store, &ShortcutStore::captured);
        store.beginCapture();
        QTest::keyClick(&window, Qt::Key_K, Qt::ControlModifier);
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.first().first().toString(), QString("Ctrl+K"));
        QTest::keyClick(&window, Qt::Key_F4);
        QCOMPARE(spy.size(), 1);
        QVERIFY(store.modified().isEmpty());
    }
};

QTEST_MAIN(ShortcutTests)
#include "main.moc"
