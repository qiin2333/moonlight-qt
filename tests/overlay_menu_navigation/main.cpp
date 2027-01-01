#include "../../app/streaming/video/overlaymenupanel.h"
#include <QGuiApplication>
#include <QFontDatabase>
#include <QCursor>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QTest>

void checkPendingSystemVolume();

// Native preview of the production panel, with simulated USB status changes.
class MenuPreview : public QRasterWindow {
public:
    explicit MenuPreview(OverlayMenuPanel &panel) : menu(panel) {
        setTitle(QStringLiteral("USB Menu Interaction Check"));
        setGeometry(150, 100, 900, 700);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(QRect(QPoint(), size()), QColor(35, 38, 45));
        painter.setPen(Qt::white);
        painter.drawText(QRect(30, 30, 800, 100), Qt::AlignLeft,
            QStringLiteral("USB menu preview - simulated device states\nClick outside to close; click the background to reopen.\nEscape: back, then close."));
    }
    void mouseReleaseEvent(QMouseEvent *) override {
        if (menu.isMenuVisible()) menu.dismissOnOutsideClick(QCursor::pos());
        else menu.showAtCursor(x(), y(), width(), height(), position() + QPoint(250, 150), false);
    }
    void keyReleaseEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) menu.gamepadBack();
    }
private:
    OverlayMenuPanel &menu;
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Manrope-Regular.ttf"));
    QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Manrope-SemiBold.ttf"));
    QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/DMMono-Regular.ttf"));
    OverlayMenuPanel panel;
    QString selected;
    int releaseCount = 0;
    const std::vector<OverlayMenuPanel::RemoteUsbDevice> devices {
        {QStringLiteral("1-1"), QStringLiteral("Phone"), QStringLiteral("18D1:4EE7"), true},
        {QStringLiteral("1-2"), QStringLiteral("Keyboard"), QStringLiteral("046D:B34D"), true}
    };
    panel.setRemoteUsbDeviceCallback([&](const QString &id) {
        selected = id;
        panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Opening,
                                   devices, id, QStringLiteral("Connecting"));
    });
    panel.setRemoteUsbReleaseCallback([&] {
        ++releaseCount;
        panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Stopping,
                                   devices, selected, QStringLiteral("Releasing"));
    });
    panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Available,
                               devices, {}, QStringLiteral("1 available"));

    // Rebuilds from USB refreshes, gamepad hints or mouse state must keep the
    // microphone / gamepad mouse toggles and the placement checkmark.
    panel.setGamepadHints(true, GamepadUiStyleXbox, false, QString());
    panel.updateMicrophoneState(true);
    panel.updateGamepadMouseState(true);
    panel.updateMenuPositionState(OverlayMenuPanel::MenuAction::SetMenuPlacementRight);
    panel.updateRemoteUsbState(false, OverlayMenuPanel::RemoteUsbState::Unavailable,
                               std::vector<OverlayMenuPanel::RemoteUsbDevice>(), QString(),
                               QString());
    if (!panel.toggleStateOf(OverlayMenuPanel::MenuAction::ToggleMicrophone) ||
        !panel.toggleStateOf(OverlayMenuPanel::MenuAction::ToggleGamepadMouse)) {
        qFatal("menu rebuild lost the microphone or gamepad mouse toggle state");
    }
    if (panel.detailOf(OverlayMenuPanel::MenuAction::SetMenuPlacementRight) !=
        QString::fromUtf8("\342\234\223")) {
        qFatal("menu rebuild lost the menu placement checkmark");
    }
    panel.setGamepadHints(false, GamepadUiStyleXbox, false, QString());
    panel.updateMicrophoneState(false);
    panel.updateGamepadMouseState(false);
    panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Available, devices, {},
                               QStringLiteral("1 available"));

    if (app.arguments().contains(QStringLiteral("--interactive"))) {
        MenuPreview preview(panel);
        preview.show();
        panel.setTransientParent(&preview);
        panel.setTitle(QStringLiteral("USB Menu Interaction Check"));
        panel.setRemoteUsbDeviceCallback([&](const QString &id) {
            selected = id;
            panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Opening,
                                       devices, id, QStringLiteral("Connecting"));
            QTimer::singleShot(1200, &panel, [&] {
                panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Open,
                                           devices, selected, QStringLiteral("Connected"));
            });
        });
        panel.setRemoteUsbReleaseCallback([&] {
            panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Stopping,
                                       devices, selected, QStringLiteral("Releasing"));
            QTimer::singleShot(1200, &panel, [&] {
                panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Available,
                                           devices, {}, QStringLiteral("1 available"));
            });
        });
        panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 250), false);
        return app.exec();
    }
    // Offscreen cursor remains outside this panel. Explicitly entering a
    // shorter submenu must not trigger the pointer-leave dismissal timer.
    panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 400), true);
    QTest::qWait(20);
    const int initialHeight = panel.height();
    // Shadow + title + padding + four preceding rows + row center.
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(140, 8 + 32 + 4 + 4 * 38 + 19));
    if (panel.height() >= initialHeight) qFatal("USB submenu did not open");
    QTest::qWait(700);
    if (!panel.isVisible()) qFatal("submenu closed while moving toward its devices");
    panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Available,
                               devices, {}, QStringLiteral("1 available"));
    QTest::qWait(700);
    if (!panel.isVisible()) qFatal("device refresh dismissed submenu");
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(140, 8 + 32 + 4 + 19));
    if (selected != QStringLiteral("1-1")) qFatal("device selection was not dispatched");
    QTest::qWait(220);
    if (!panel.isVisible()) qFatal("connecting status dismissed menu");
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(140, 101));
    if (selected != QStringLiteral("1-1") || releaseCount != 0)
        qFatal("connecting state allowed switching to another device");
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(140, 63));
    if (releaseCount != 1 || !panel.isVisible()) qFatal("connecting device cannot be cancelled");
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(140, 63));
    if (releaseCount != 1) qFatal("stopping device allowed duplicate release");
    panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Open,
                               devices, selected, QStringLiteral("Connected"));
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(140, 63));
    if (releaseCount != 2 || !panel.isVisible()) qFatal("release did not keep status visible");
    panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Available,
                               devices, {}, QStringLiteral("1 available"));
    panel.gamepadBack();
    QTest::qWait(700);
    if (!panel.isVisible() || panel.height() != initialHeight) qFatal("back lost active interaction");
    panel.dismissOnOutsideClick(panel.geometry().center());
    if (!panel.isMenuVisible()) qFatal("inside click dismissed menu");
    panel.dismissOnOutsideClick(QPoint(-100, -100));
    // The close animation needs a beat; tolerate slow CI timers.
    for (int i = 0; i < 40 && panel.isVisible(); i++) QTest::qWait(50);
    if (panel.isVisible()) qFatal("outside click failed to dismiss menu");
    // Reopening restores transient pointer-triggered behavior.
    panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 400), true);
    QTest::qWait(700);
    if (panel.isVisible()) qFatal("fresh pointer-triggered menu lost auto-dismiss");
    panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 400), false);
    QTest::qWait(240);
    panel.gamepadBack();
    QTest::qWait(220);
    if (panel.isVisible()) qFatal("back at top level failed to close menu");

    // --- Bitrate scrubber: preset tap, debounced scrub, wheel, flush ---
    int bitrateCommits = 0;
    int lastBitrate = 0;
    panel.setBitrateChangeCallback([&](int kbps) {
        lastBitrate = kbps;
        ++bitrateCommits;
    });
    panel.updateBitrateState(10000);
    panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 400), false);
    QTest::qWait(240);
    // Enter the Bitrate submenu (row 2), then tap the 5 Mbps preset (row 3).
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(140, 8 + 32 + 4 + 2 * 38 + 19));
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(140, 8 + 32 + 4 + 3 * 38 + 19));
    if (lastBitrate != 5000 || bitrateCommits != 1) qFatal("preset tap did not commit");
    if (!panel.isMenuVisible()) qFatal("preset tap closed the menu");
    // D-pad right scrubs upward but must wait out the commit debounce.
    panel.gamepadAdjustSlider(1);
    if (bitrateCommits != 1 || lastBitrate != 5000) qFatal("scrub committed before debounce");
    QTest::qWait(600);
    if (bitrateCommits != 2 || lastBitrate <= 5000) qFatal("scrub never committed");
    const int afterScrub = lastBitrate;
    // One wheel notch on the slider row steps again; A flushes immediately.
    QWheelEvent wheelUp(QPointF(140, 8 + 32 + 4 + 19), QPointF(),
                        QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                        Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&panel, &wheelUp);
    panel.gamepadSelect();
    if (bitrateCommits != 3 || lastBitrate <= afterScrub) qFatal("wheel step not flushed");
    if (!panel.isMenuVisible()) qFatal("slider interaction closed the menu");
    // Saturating the wheel must clamp at the Sunshine /bitrate cap (800 Mbps).
    for (int i = 0; i < 250; i++) {
        QWheelEvent wheelMax(QPointF(140, 8 + 32 + 4 + 19), QPointF(),
                             QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                             Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&panel, &wheelMax);
    }
    panel.gamepadSelect();
    if (lastBitrate != 800000) qFatal("scrubber did not clamp at 800000 Kbps");
    // Track press scrubs to the click position (window → content coords):
    // near the left end lands near the minimum, near the right end at the cap.
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(8 + 102 + 4, 8 + 32 + 4 + 19));
    panel.gamepadSelect();
    if (bitrateCommits != 5 || lastBitrate > 2000)
        qFatal("track press near minimum failed: commits=%d last=%d", bitrateCommits, lastBitrate);
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(8 + 252, 8 + 32 + 4 + 19));
    panel.gamepadSelect();
    if (bitrateCommits != 6 || lastBitrate != 800000)
        qFatal("track press near maximum failed: commits=%d last=%d", bitrateCommits, lastBitrate);
    panel.dismissOnOutsideClick(QPoint(-100, -100));
    for (int i = 0; i < 40 && panel.isVisible(); i++) QTest::qWait(50);
    if (panel.isVisible()) qFatal("outside click after slider use failed to dismiss");

    // USB is present: volume follows fullscreen at row 7. Volume is local and
    // immediate, unlike bitrate; neither setting should trigger the other.
    int volume = -1;
    QObject::connect(&panel, &OverlayMenuPanel::playbackVolumeChanged, [&](int v) { volume = v; });
    panel.setPlaybackVolume(65);
    auto openVolume = [&] {
        panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 400), false);
        QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                          QPoint(140, 8 + 32 + 4 + 7 * 38 + 19));
    };
    openVolume();
    panel.gamepadAdjustSlider(-1);
    if (volume != 60)
        qFatal("volume did not step immediately");
    for (int expected : { 55, 50, 45, 40 }) {
        panel.gamepadAdjustSlider(-1);
        if (volume != expected)
            qFatal("volume accelerated while tapping the D-pad");
    }
    panel.gamepadAdjustSlider(1);
    if (volume != 45)
        qFatal("reversing volume direction must change it by just five points");
    panel.updateRemoteUsbState(true, OverlayMenuPanel::RemoteUsbState::Available, devices, {}, {});
    const int sliderY = 8 + 32 + 4 + 19;
    const QPoint systemTrack(110, sliderY + 56);
    int systemRequests = 0, systemValue = -1;
    QObject::connect(&panel, &OverlayMenuPanel::systemVolumeRequested, [&](int v) {
        ++systemRequests;
        systemValue = v;
    });
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, systemTrack);
    if (systemRequests != 0 || volume != 45)
        qFatal("pending system slider accepted input");
    panel.setSystemVolume(-1); // async read failed; a later refresh can still enable the row
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, systemTrack);
    if (systemRequests != 0 || volume != 45)
        qFatal("unavailable system slider accepted input");
    panel.setSystemVolume(40);
    QTest::mouseMove(&panel, QPoint(160, sliderY)); // focus the stream row before moving down
    panel.gamepadMoveDown();
    panel.gamepadAdjustSlider(1);
    if (systemRequests != 1 || systemValue != 45 || volume != 45)
        qFatal("D-pad adjusted the wrong volume");
    QTest::mousePress(&panel, Qt::LeftButton, Qt::NoModifier, systemTrack);
    QTest::mouseMove(&panel, QPoint(259, sliderY));
    QTest::mouseRelease(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(259, sliderY));
    if (systemValue != 100 || volume != 45)
        qFatal("drag changed sliders on crossing rows");
    panel.setSystemVolume(-1);
    QTest::mousePress(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(110, sliderY));
    if (volume != 0)
        qFatal("volume track did not mute");
    QTest::mouseMove(&panel, QPoint(259, sliderY));
    QTest::mouseRelease(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(259, sliderY));
    if (volume != 100)
        qFatal("volume drag did not reach full scale");
    QWheelEvent quieter(QPointF(140, sliderY), QPointF(), QPoint(), QPoint(0, -120), Qt::NoButton,
                        Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&panel, &quieter);
    if (volume != 95 || !panel.isMenuVisible())
        qFatal("volume wheel did not step in place");
    // A live mixer leaves a known volume behind when the page closes. On the
    // next open, invalidating that value can synchronously paint the new page.
    panel.setSystemVolume(65);
    const int volumePageHeight = panel.height();
    panel.closeMenu();
    QTest::qWait(220);
    int heightAtVolumeRefresh = -1;
    QObject::connect(&panel, &OverlayMenuPanel::volumePageOpened, &panel,
                     [&] { heightAtVolumeRefresh = panel.height(); });
    openVolume();
    if (heightAtVolumeRefresh != volumePageHeight)
        qFatal("volume refresh ran with the previous page's layout");
    panel.gamepadAdjustSlider(-1);
    panel.gamepadSelect();
    if (volume != 90 || bitrateCommits != 6)
        qFatal("reopening volume reset or changed bitrate");
    // Keep the mouse down while the controller switches to the other slider.
    QTest::mousePress(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(115, sliderY));
    panel.gamepadBack();
    for (int i = 0; i < 3; ++i)
        panel.gamepadMoveDown();
    panel.gamepadSelect(); // Bitrate
    QTest::mouseMove(&panel, QPoint(185, sliderY));
    QTest::mouseRelease(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(185, sliderY));
    QTest::qWait(600);
    if (bitrateCommits != 6)
        qFatal("switching pages carried the volume drag into the bitrate slider");
    panel.closeMenu();
    QTest::qWait(220);

    // Mouse submenu groups M/C/N/Z/L. Region lock only applies to absolute input.
    int mouseActions = 0;
    OverlayMenuPanel::MenuAction lastMouseAction = OverlayMenuPanel::MenuAction::MenuActionMax;
    panel.setActionCallback([&](OverlayMenuPanel::MenuAction action) {
        ++mouseActions;
        lastMouseAction = action;
    });
    panel.updateMouseState(false, false, false, true, true);
    panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 400), false);
    QTest::qWait(240);
    // USB is available, so the Mouse entry follows it at top-level row 5.
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(140, 8 + 32 + 4 + 5 * 38 + 19));
    QTest::qWait(180);
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(140, 8 + 32 + 4 + 2 * 38 + 19));
    if (mouseActions != 0 || !panel.isMenuVisible())
        qFatal("unsupported host cursor action fired");

    const auto lock = OverlayMenuPanel::MenuAction::TogglePointerRegionLock;
    const QPoint lockRow(140, 8 + 32 + 4 + 4 * 38 + 19);
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, lockRow);
    if (mouseActions != 0 || panel.toggleStateOf(lock))
        qFatal("relative input exposed an active pointer region lock");

    panel.updateMouseState(true, false, true, true, true);
    if (!panel.toggleStateOf(lock) || panel.detailOf(lock) != ShortcutText::streaming(Qt::Key_L))
        qFatal("mouse page did not reflect the session's pointer lock");
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, lockRow);
    if (mouseActions != 1 || lastMouseAction != lock || panel.toggleStateOf(lock) ||
        !panel.isMenuVisible())
        qFatal("mouse click did not toggle pointer lock in place");
    panel.updateMouseState(true, false, true, true, false);
    panel.updateStatsCompactState(true);
    if (panel.toggleStateOf(lock))
        qFatal("menu rebuild restored a stale pointer lock");
    panel.gamepadBack();
    QTest::qWait(180);
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(140, 8 + 32 + 4 + 5 * 38 + 19));
    QTest::qWait(180);
    panel.gamepadMoveUp(); // Wrap to the final mouse row.
    panel.gamepadSelect();
    if (mouseActions != 2 || lastMouseAction != lock || !panel.toggleStateOf(lock) ||
        !panel.isMenuVisible())
        qFatal("gamepad did not toggle pointer lock in place");
    panel.updateMouseState(true, false, true, true, true);
    mouseActions = 0;
    const OverlayMenuPanel::MenuAction expectedMouseActions[] = {
        OverlayMenuPanel::MenuAction::ToggleMouseMode,
        OverlayMenuPanel::MenuAction::ToggleCursorHide,
        OverlayMenuPanel::MenuAction::ToggleHostCursor, OverlayMenuPanel::MenuAction::UngrabInput
    };
    for (int row = 0; row < 4; ++row) {
        if (row != 0) {
            panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 400), false);
            QTest::qWait(180);
            QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                              QPoint(140, 8 + 32 + 4 + 5 * 38 + 19));
            QTest::qWait(180);
        }
        QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                          QPoint(140, 8 + 32 + 4 + row * 38 + 19));
        if (mouseActions != row + 1 || lastMouseAction != expectedMouseActions[row])
            qFatal("mouse submenu did not dispatch the expected action");
        QTest::qWait(180);
    }
    // The original Quick Actions entry still dispatches L and closes the menu.
    panel.showAtCursor(0, 0, 1600, 1200, QPoint(400, 400), false);
    QTest::qWait(180);
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, QPoint(140, 8 + 32 + 4 + 19));
    QTest::qWait(180);
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier,
                      QPoint(140, 8 + 32 + 4 + 5 * 38 + 19));
    QTest::qWait(180);
    if (mouseActions != 5 || lastMouseAction != lock || panel.isMenuVisible())
        qFatal("quick action no longer dispatched pointer lock and closed");

    // Disconnect must remain clickable near the bottom, even if the list must scroll.
    auto lastVisibleRow = [&] {
        return QPoint(140,
                      panel.height() - 8 - 4 - 30 - 14); // shadow, padding, gamepad hints, half row
    };
    panel.setGamepadHints(true, GamepadUiStyleXbox, false, {});
    for (int h : { 400, 220 }) {
        panel.showAtTopEdge(0, 0, 640, h, std::nullopt, false);
        QTest::qWait(160);
        if (panel.geometry().adjusted(8, 8, -8, -8).bottom() >= h)
            qFatal("menu content extends below the streaming window");
        if (h == 220) {
            QWheelEvent down(lastVisibleRow(), QPointF(), {}, QPoint(0, -1200), Qt::NoButton,
                             Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(&panel, &down);
        }
        lastMouseAction = OverlayMenuPanel::MenuAction::MenuActionMax;
        QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, lastVisibleRow());
        if (lastMouseAction != OverlayMenuPanel::MenuAction::Quit)
            qFatal("last visible row did not dispatch Disconnect");
        QTest::qWait(160);
    }
    // Wrapping up from the first row scrolls the last item into view for both devices.
    panel.showAtTopEdge(0, 0, 640, 220, std::nullopt, false);
    panel.gamepadMoveDown();
    panel.gamepadMoveUp();
    lastMouseAction = OverlayMenuPanel::MenuAction::MenuActionMax;
    QTest::mouseClick(&panel, Qt::LeftButton, Qt::NoModifier, lastVisibleRow());
    if (lastMouseAction != OverlayMenuPanel::MenuAction::Quit)
        qFatal("gamepad focus did not scroll Disconnect into view");
    checkPendingSystemVolume();
    return 0;
}
