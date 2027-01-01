#include "backend/streamlock.h"

#include <QCryptographicHash>
#include <QDir>
#include <QLockFile>
#include <QtConcurrent/QtConcurrentRun>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

class StreamLockTest : public QObject
{
    Q_OBJECT
    QTemporaryDir dir;

    template <class Action> QString run(StreamLock& lock, Action action)
    {
        QSignalSpy completed(&lock, &StreamLock::finished);
        action();
        if (completed.isEmpty() && !completed.wait(10000))
            return "timeout";
        return completed.first().first().toString();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(dir.isValid());
        QCoreApplication::setOrganizationName("StreamLockTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        QVERIFY(QSettings().fileName().startsWith(dir.path()));
    }

    void lifecycle()
    {
        const QString password = QStringLiteral("  example-密碼  ");
        StreamLock edit("pc-1", "Desktop");
        QVERIFY(!edit.locked() && edit.authorized());
        QCOMPARE(run(edit, [&] { edit.updatePassword({}, password); }), QString());
        QVERIFY(edit.locked() && !edit.authorized());
        StreamLock session("pc-1", "Renamed");
        StreamLock other("pc-2", "Desktop");
        QVERIFY(other.authorized() && !session.authorized());
        QCOMPARE(run(other, [&] { other.updatePassword({}, password); }), QString());
        QSettings settings;
        const auto keys = settings.allKeys();
        QCOMPARE(keys.size(), 2);
        const auto first = settings.value(keys.first()).toByteArray();
        QVERIFY(!first.contains(password.toUtf8()));
        QVERIFY(first != settings.value(keys.last()).toByteArray());

        QCOMPARE(run(session, [&] { session.unlock(password.trimmed()); }), QString("incorrect"));
        QVERIFY(!session.authorized());
        QCOMPARE(run(session, [&] { session.unlock(password); }), QString());
        QVERIFY(session.authorized());
        StreamLock cli("pc-1", "Desktop");
        QVERIFY(!cli.authorized());
        cli.inheritApproval(session);
        other.inheritApproval(session);
        QVERIFY(cli.authorized() && !other.authorized());
        QCOMPARE(run(edit, [&] { edit.updatePassword("wrong", "new"); }), QString("incorrect"));
        QCOMPARE(run(edit, [&] { edit.disable("wrong"); }), QString("incorrect"));
        QVERIFY(session.authorized());
        QCOMPARE(run(edit, [&] { edit.updatePassword(password, "new"); }), QString());
        QVERIFY(!session.authorized() && !cli.authorized());
        QCOMPARE(run(edit, [&] { edit.disable("new"); }), QString());
        QVERIFY(!edit.locked() && !session.locked());
        QVERIFY(other.locked());
        QVERIFY(StreamLock::resetAfterPairing("pc-2"));
        QVERIFY(!other.locked());
    }

    void pairingResetContention()
    {
        StreamLock edit("pc-4", "Desktop");
        QCOMPARE(run(edit, [&] { edit.updatePassword({}, "original"); }), QString());
        const auto id =
            QCryptographicHash::hash(QSettings().fileName().toUtf8(), QCryptographicHash::Sha256);
        QLockFile guard(
            QDir::temp().filePath("moonlight-stream-lock-" + QString::fromLatin1(id.toHex())));
        QVERIFY(guard.tryLock());
        QVERIFY(!StreamLock::resetAfterPairing("pc-4"));
        QVERIFY(edit.locked());
        auto retry = QtConcurrent::run([] { return StreamLock::resetAfterPairing("pc-4"); });
        QTest::qWait(120);
        guard.unlock();
        QVERIFY(retry.result());
        QVERIFY(!edit.locked());
    }

    void concurrentEdits()
    {
        StreamLock a("pc-3", "Desktop"), b("pc-3", "Desktop");
        QSignalSpy first(&a, &StreamLock::finished), second(&b, &StreamLock::finished);
        a.updatePassword({}, "first");
        b.updatePassword({}, "second");
        QTRY_VERIFY_WITH_TIMEOUT(!first.isEmpty() && !second.isEmpty(), 10000);
        const bool firstWon = first.first().first().toString().isEmpty();
        QVERIFY(firstWon != second.first().first().toString().isEmpty());
        QCOMPARE(run(a, [&] { a.unlock(firstWon ? "first" : "second"); }), QString());
        QVERIFY(a.authorized());
        QSettings settings;
        settings.setValue(settings.allKeys().first(), QByteArray("damaged"));
        settings.sync();
        QVERIFY(a.locked() && !a.authorized());
        QCOMPARE(run(a, [&] { a.unlock("first"); }), QString("storage"));
        QVERIFY(StreamLock::resetAfterPairing("pc-3"));
    }
};

QTEST_GUILESS_MAIN(StreamLockTest)
#include "main.moc"
