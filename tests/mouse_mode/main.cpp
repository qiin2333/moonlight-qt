#include "settings/streamingpreferences.h"
#include "streaming/input/remotecursorupdate.h"
#include "streaming/input/mousemodestatus.h"
#include "streaming/input/macosdragbuttonstate.h"

#include <QCoreApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <QVector>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) {
        qFatal("%s", message);
    }
}

void testMacSystemDragButtonState()
{
    constexpr int leftButton = 1;
    constexpr int rightButton = 3;
    MacSystemDragButtonState state;
    QVector<int> releases;
    int releaseResult = 0;
    const auto sendRelease = [&](int button) {
        releases.append(button);
        return releaseResult;
    };

    state.recordPress(rightButton);
    require(state.activeButton() == rightButton, "a queued press must retain its mapped button");
    releaseResult = -1;
    state.releaseForReset(sendRelease);
    require(state.activeButton() == 0,
            "a failed release must not be mistaken for a new active press");
    require(releases == QVector<int>{ rightButton },
            "capture loss must attempt to release the original mapped button");
    releaseResult = 0;
    require(state.handleButtonUp(sendRelease), "a failed cleanup must retain release ownership");
    require(releases == QVector<int>({ rightButton, rightButton }),
            "the matching physical release must retry the original mapped button");
    require(!state.handleButtonUp(sendRelease), "successful physical release must clear ownership");

    releases.clear();
    state.recordPress(rightButton);
    const int earlyPress = state.activeButton();
    state.releaseForReset(sendRelease);
    require(state.allowButtonDown(sendRelease), "a queued handoff release must allow re-press");
    state.recordPress(earlyPress);
    require(state.handleButtonUp(sendRelease), "a transferred early press must own its release");
    require(releases == QVector<int>({ rightButton, rightButton }),
            "the handoff and final release must keep the original mapped button");

    releases.clear();
    state.recordPress(rightButton);
    releaseResult = -1;
    state.releaseForReset(sendRelease);
    releaseResult = 0;
    state.releaseForReset(sendRelease);
    require(state.handleButtonUp(sendRelease), "a retried cleanup must consume the matching up");
    require(releases == QVector<int>({ rightButton, rightButton }),
            "a later cleanup must retry without duplicating the physical release");

    releases.clear();
    state.recordPress(rightButton);
    releaseResult = -1;
    state.releaseForReset(sendRelease);
    require(state.hasPendingRelease(), "failed cleanup must schedule an automatic retry");
    state.retryPendingRelease(sendRelease);
    require(state.hasPendingRelease(), "failed automatic retry must preserve ownership");
    releaseResult = 0;
    state.retryPendingRelease(sendRelease);
    require(!state.hasPendingRelease(), "successful automatic retry must clear pending state");
    require(state.handleButtonUp(sendRelease), "automatic cleanup retry must consume physical up");
    require(releases == QVector<int>({ rightButton, rightButton, rightButton }),
            "physical up after automatic cleanup must not send another release");

    releases.clear();
    state.recordPress(leftButton);
    releaseResult = -1;
    require(state.handleButtonUp(sendRelease), "a failed physical up must retain ownership");
    releaseResult = 0;
    state.retryPendingRelease(sendRelease);
    require(!state.handleButtonUp(sendRelease),
            "automatic retry after physical up must not consume a later unrelated up");
    require(releases == QVector<int>({ leftButton, leftButton }),
            "automatic retry must release the button whose physical up failed");

    releases.clear();
    state.recordPress(rightButton);
    releaseResult = -1;
    require(state.handleButtonUp(sendRelease), "the old physical up must be consumed");
    require(!state.allowButtonDown(sendRelease), "a new press must wait for the pending release");
    releaseResult = 0;
    state.retryPendingRelease(sendRelease);
    require(state.handleButtonUp(sendRelease),
            "automatic retry must consume the up of the suppressed new press");
    require(releases == QVector<int>({ rightButton, rightButton, rightButton }),
            "the suppressed new press must not cause an extra release");

    releases.clear();
    state.recordPress(leftButton);
    state.releaseForReset(sendRelease);
    require(state.handleButtonUp(sendRelease), "cleanup must consume the matching physical up");
    require(releases == QVector<int>{ leftButton },
            "a successful cleanup must not queue a duplicate release");
    require(!state.handleButtonUp(sendRelease), "the physical up must be consumed only once");

    releases.clear();
    state.recordPress(rightButton);
    releaseResult = -1;
    require(state.handleButtonUp(sendRelease), "a failed physical release must be consumed");
    require(!state.allowButtonDown(sendRelease),
            "a new press must be suppressed while the old release still fails");
    releaseResult = 0;
    require(state.allowButtonDown(sendRelease),
            "a new press may proceed after the release retries");
    require(releases == QVector<int>({ rightButton, rightButton, rightButton }),
            "each retry must release the original button before accepting another press");
    state.recordPress(leftButton);
    require(state.handleButtonUp(sendRelease), "the new press must own its matching release");
    require(releases.last() == leftButton, "the new press must release its own mapped button");

    releases.clear();
    state.recordPress(leftButton);
    state.releaseForReset(sendRelease);
    require(state.allowButtonDown(sendRelease), "a new press must clear a stale pending up");
    require(!state.handleButtonUp(sendRelease),
            "an unrelated physical up must not be consumed after a new press");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testMacSystemDragButtonState();
    QTemporaryDir directory;
    require(directory.isValid(), "test settings directory must be available");
    QSettings settings(directory.filePath("mouse-mode.ini"), QSettings::IniFormat);
    using P = StreamingPreferences;

    require(P::loadMouseMode(settings) == P::MM_ABSOLUTE_LOCAL,
            "new installations must default to local desktop cursor mode");
    settings.setValue("defaultver", 1);
    require(P::loadMouseMode(settings) == P::MM_RELATIVE,
            "existing installations without stored mouse options must keep the old default");
    settings.setValue("mouseacceleration", false);
    settings.setValue("showLocalCursor", false);
    require(P::loadMouseMode(settings) == P::MM_RELATIVE,
            "existing relative mode must not change on upgrade");
    settings.setValue("mouseacceleration", true);
    require(P::loadMouseMode(settings) == P::MM_ABSOLUTE_VIDEO,
            "legacy absolute mode without local cursor must keep the video cursor");
    settings.setValue("showLocalCursor", true);
    require(P::loadMouseMode(settings) == P::MM_ABSOLUTE_LOCAL,
            "legacy absolute mode with local cursor must be preserved");
    settings.setValue("mouseacceleration", false);
    require(P::loadMouseMode(settings) == P::MM_ABSOLUTE_LOCAL,
            "legacy local cursor selection must enable absolute input");
    settings.setValue("mouseMode", "invalid");
    require(P::loadMouseMode(settings) == P::MM_RELATIVE,
            "invalid stored modes must fall back to relative input");
    settings.setValue("mouseMode", 42);
    require(P::loadMouseMode(settings) == P::MM_RELATIVE,
            "unknown stored modes must fall back to relative input");

    for (auto mode : { P::MM_RELATIVE, P::MM_ABSOLUTE_VIDEO, P::MM_ABSOLUTE_LOCAL }) {
        P::saveMouseMode(settings, mode);
        require(P::loadMouseMode(settings) == mode, "stored mode must round-trip");
        require(settings.value("mouseacceleration").toBool() == (mode != P::MM_RELATIVE),
                "legacy absolute setting must match the new mode");
        require(settings.value("showLocalCursor").toBool() == (mode == P::MM_ABSOLUTE_LOCAL),
                "legacy cursor setting must match the new mode");
    }

    auto lastAbsolute = P::MM_ABSOLUTE_LOCAL;
    auto current = P::toggleMouseInputMode(P::MM_RELATIVE, lastAbsolute);
    require(current == P::MM_ABSOLUTE_LOCAL, "first input toggle should use local cursor mode");
    current = P::toggleMouseCursorMode(current);
    require(current == P::MM_ABSOLUTE_VIDEO, "cursor toggle should select video cursor");
    current = P::toggleMouseInputMode(current, lastAbsolute);
    require(current == P::MM_RELATIVE && lastAbsolute == P::MM_ABSOLUTE_VIDEO,
            "switching to relative mode must retain the previous absolute cursor choice");
    current = P::toggleMouseInputMode(current, lastAbsolute);
    require(current == P::MM_ABSOLUTE_VIDEO,
            "returning to absolute mode must restore the cursor choice");
    require(P::toggleMouseCursorMode(P::MM_RELATIVE) == P::MM_RELATIVE,
            "cursor toggle must not change relative input");
    require(P::showHostCursorLocally(P::MM_ABSOLUTE_LOCAL, true, true),
            "a supported visible host cursor should use the local cursor");
    require(P::showHostCursorLocally(P::MM_ABSOLUTE_LOCAL, false, true),
            "an unsupported host must retain the generic local pointer fallback");
    require(!P::showHostCursorLocally(P::MM_ABSOLUTE_LOCAL, true, false),
            "a hidden host cursor should also be hidden locally");
    require(!P::showHostCursorLocally(P::MM_ABSOLUTE_VIDEO, true, true),
            "video cursor mode must not display a second local cursor");

    require(P::shouldLockPointerRegion(P::MM_ABSOLUTE_LOCAL, P::PRL_AUTO, true),
            "auto pointer region lock must follow default fullscreen lock (true)");
    require(!P::shouldLockPointerRegion(P::MM_ABSOLUTE_LOCAL, P::PRL_AUTO, false),
            "auto pointer region lock must follow default fullscreen lock (false)");
    require(!P::shouldLockPointerRegion(P::MM_ABSOLUTE_LOCAL, P::PRL_OFF, true),
            "off pointer region lock must unlock in local-cursor absolute mode");
    require(!P::shouldLockPointerRegion(P::MM_ABSOLUTE_VIDEO, P::PRL_OFF, true),
            "off pointer region lock must unlock in video-cursor absolute mode");
    require(!P::shouldLockPointerRegion(P::MM_ABSOLUTE_LOCAL, P::PRL_OFF, false),
            "off pointer region lock must remain unlocked when default fullscreen lock is false");
    require(P::shouldLockPointerRegion(P::MM_ABSOLUTE_LOCAL, P::PRL_ALWAYS, false),
            "always pointer region lock must lock in local-cursor absolute mode even when default "
            "fullscreen lock is false");
    require(P::shouldLockPointerRegion(P::MM_ABSOLUTE_VIDEO, P::PRL_ALWAYS, false),
            "always pointer region lock must lock in video-cursor absolute mode even when default "
            "fullscreen lock is false");
    require(P::shouldLockPointerRegion(P::MM_ABSOLUTE_LOCAL, P::PRL_ALWAYS, true),
            "always pointer region lock must remain locked when default fullscreen lock is true");
    require(P::shouldLockPointerRegion(P::MM_RELATIVE, P::PRL_OFF, true),
            "pointer region lock mode must not affect relative mouse mode (true)");
    require(!P::shouldLockPointerRegion(P::MM_RELATIVE, P::PRL_ALWAYS, false),
            "pointer region lock mode must not affect relative mouse mode (false)");

#ifdef Q_OS_MACOS
    const auto shortcutPrefix = QStringLiteral("\u2303\u2325\u21E7");
    const auto switchApplications = QStringLiteral("\u2318\u21E5");
#else
    const auto shortcutPrefix = QStringLiteral("Ctrl+Alt+Shift+");
    const auto switchApplications = QStringLiteral("Alt+Tab");
#endif
    require(ShortcutText::switchApplications() == switchApplications,
            "the app-switch hint must use the system shortcut");
    const auto mouseModeShortcut = shortcutPrefix + QLatin1Char('M');
    bool mouseModeHintShown = false;
    require(
        MouseModeStatus::mouseModeNotice(true, mouseModeHintShown).contains(mouseModeShortcut) &&
            mouseModeHintShown,
        "the first mouse mode notice must teach the toggle shortcut");
    const QString condensedNotice = MouseModeStatus::mouseModeNotice(false, mouseModeHintShown);
    require(condensedNotice == MouseModeStatus::mouseMode(false) &&
                !condensedNotice.contains(mouseModeShortcut),
            "later mouse mode notices must only name the active mode");
    bool relativeHintShown = false;
    require(
        MouseModeStatus::mouseModeNotice(false, relativeHintShown).contains(mouseModeShortcut) &&
            relativeHintShown,
        "the first relative notice must teach the toggle shortcut");
    const QString condensedAbsoluteNotice =
        MouseModeStatus::mouseModeNotice(true, relativeHintShown);
    require(condensedAbsoluteNotice == MouseModeStatus::mouseMode(true) &&
                !condensedAbsoluteNotice.contains(mouseModeShortcut),
            "the full notice must be shared across modes: a relative notice "
            "must condense the following absolute notice");
    require(MouseModeStatus::mouseModeToast(true).contains(mouseModeShortcut) &&
                MouseModeStatus::mouseModeToast(false).contains(mouseModeShortcut),
            "both mouse mode hints must use the native streaming shortcut");
    require(!P::loadMouseModeShortcutHintShown(settings),
            "the shortcut hint must default to not shown");
    P::saveMouseModeShortcutHintShown(settings, true);
    require(P::loadMouseModeShortcutHintShown(settings), "the shown shortcut hint must round-trip");
    P::saveMouseModeShortcutHintShown(settings, false);
    require(!P::loadMouseModeShortcutHintShown(settings),
            "the shortcut hint must round-trip back to false");

    RemoteCursorUpdate shape;
    shape.hasShape = true;
    shape.visible = true;
    shape.shapeId = 7;
    shape.width = 1;
    shape.height = 1;
    shape.bgra = QByteArray(4, 'x');
    RemoteCursorUpdate visibility;
    visibility.visible = false;
    visibility.shapeId = 7;
    shape.coalesce(visibility);
    require(shape.hasShape && shape.shapeId == 7 && shape.bgra == QByteArray(4, 'x') &&
                !shape.visible,
            "visibility-only updates must not discard an unprocessed cursor shape");
    RemoteCursorUpdate replacement;
    replacement.hasShape = true;
    replacement.visible = true;
    replacement.shapeId = 8;
    replacement.bgra = QByteArray(4, 'y');
    shape.coalesce(replacement);
    require(shape.hasShape && shape.shapeId == 8 && shape.bgra == QByteArray(4, 'y') &&
                shape.visible,
            "a newer shape must replace the previous pending shape");
    return 0;
}
