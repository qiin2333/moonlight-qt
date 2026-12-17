#include "streaming/audio/systemvolume.h"
#include "streaming/video/overlaymenupanel.h"
#include <QSemaphore>
#include <QTest>
#include <atomic>

namespace {
QSemaphore firstWriteStarted;
QSemaphore finishFirstWrite;
std::atomic_int applied{ 10 };
}

// A deliberately slow mixer. Never access the machine's actual output device.
SystemVolume::State SystemVolume::queryOrSet(const QString& expectedDevice, int percent)
{
    const QString device = QStringLiteral("test-output");
    if (percent >= 0 && expectedDevice == device) {
        if (percent == 20) {
            firstWriteStarted.release();
            if (!finishFirstWrite.tryAcquire(1, 5000))
                qFatal("test mixer timed out waiting for menu close");
        }
        applied.store(percent);
    }
    return { device, applied.load() };
}

void checkPendingSystemVolume()
{
    OverlayMenuPanel panel;
    SystemVolume::attach(&panel);
    panel.showAtTopEdge(0, 0, 900, 800);
    // Open Playback volume: top-level row 7 in this panel (no USB entry).
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(140, 8 + 32 + 4 + 7 * 38 + 19));
    if (!QTest::qWaitFor([&] { return panel.volumePageVisible() && !panel.systemVolumeBusy(); }))
        qFatal("volume page did not finish reading the test device");
    panel.systemVolumeRequested(20);
    if (!firstWriteStarted.tryAcquire(1, 2000))
        qFatal("first volume write did not start");
    panel.systemVolumeRequested(30);
    panel.closeMenu();
    if (!QTest::qWaitFor([&] { return !panel.isClosing(); }))
        qFatal("menu did not close");
    finishFirstWrite.release();

    // Session only dispatches Qt completions while this predicate is true.
    QElapsedTimer timeout;
    timeout.start();
    while (panel.needsEventProcessing() && timeout.elapsed() < 2000) {
        QCoreApplication::processEvents();
        QTest::qSleep(1);
    }
    if (applied.load() != 30 || panel.needsEventProcessing() || panel.isMenuVisible())
        qFatal("closed menu failed to drain the last system volume write and return to idle");
}
