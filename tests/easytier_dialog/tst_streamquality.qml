import QtQuick
import QtTest
import "../../app/gui"
import "../../app/gui/StreamQuality.js" as Quality

TestCase {
    id: stackView
    name: "StreamQuality"
    width: 600
    height: 540
    when: windowShown
    QtObject {
        id: actions
        property int cancels
        property int saves
        property bool current
        property bool followScreenResolution
        property bool followScreenFps
        property bool streamResolutionScale
        property int width
        property int height
        property int fps
        property int bitrateKbps
        property size currentScreenResolution: Qt.size(1920, 1080)
        property size maximumResolution: Qt.size(3840, 2160)
        property int currentScreenFps: 120
        signal qualityProgress(int received, int total)
        signal qualityFinished(string error, var result)
        function startQualityProbe(uuid) { return uuid === "host" }
        function cancelQualityProbe() { ++cancels }
        function qualityResultCurrent(uuid, token) { return current && token === "fresh" }
        function recommendedFixedBitrate(w, h, fps) { return w * h * fps / 6000 }
        function applyQualityBitrate(kbps) { bitrateKbps = kbps }
        function save() { ++saves }
    }
    StreamQualityDialog { id: panel; manager: actions; preferences: actions; systemInfo: actions }
    SignalSpy { id: proceed; target: panel; signalName: "continueRequested" }
    function init() {
        actions.cancels = actions.saves = 0
        actions.followScreenResolution = actions.followScreenFps = actions.streamResolutionScale = true
        actions.current = true
        proceed.clear()
        panel.testHost("host", "Desk")
        tryVerify(() => panel.opened)
    }
    function cleanup() {
        panel.close()
        tryVerify(() => !panel.visible)
    }
    function finish() {
        actions.qualityFinished("", {mbps: 20, grade: 1, latency: 35, jitter: 2, token: "fresh"})
    }
    function test_cancel() {
        actions.qualityProgress(50, 100)
        compare(panel.received, 50)
        keyClick(Qt.Key_Escape)
        tryCompare(actions, "cancels", 1)
        finish()
        verify(!panel.measured)
    }
    function test_retryAndApply() {
        actions.qualityFinished("busy", {})
        tryVerify(() => findChild(panel.contentItem, "qualityRetry").activeFocus)
        keyClick(Qt.Key_Return)
        verify(panel.testing)
        finish()
        verify(panel.measured)
        compare(actions.saves, 0)
        compare(panel.suggestion.kbps, 13000)
        compare(panel.suggestion.width, 1440)
        panel.applyResult()
        compare(actions.saves, 1)
        compare(actions.bitrateKbps, 13000)
        compare(actions.height, 810)
        verify(!actions.streamResolutionScale)
        compare(proceed.count, 1)
    }
    function test_stale() {
        finish()
        actions.current = false
        panel.applyResult()
        compare(panel.error, "changed")
        compare(actions.saves, 0)
        compare(proceed.count, 0)
    }
    function test_limits() {
        const pick = mbps => Quality.recommend(mbps, Qt.size(3840, 2160), 120,
                        Qt.size(1920, 1080), () => 100000)
        compare(pick(0.5), null)
        compare(pick(500).kbps, 150000)
        compare(pick(500).width, 1920)
    }
}
