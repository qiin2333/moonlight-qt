import QtQuick
import QtQuick.Controls
import QtTest
import "../../app/gui"

TestCase {
    id: stackView
    name: "UpdatePrompt"
    when: windowShown
    width: 800
    height: 640
    QtObject {
        id: actions
        property int installs
        property int cancels
        property string skipped
        property bool writable
        function installUpdate(url) { ++installs }
        function cancelDownload() { ++cancels; return true }
        function skipUpdate(version) {
            if (!writable) return false
            skipped = version
            return true
        }
    }
    UpdateDialog { id: panel; checker: actions; hasBrowser: true }
    SignalSpy { id: links; target: panel; signalName: "openLink" }
    function item(name) { return findChild(panel.contentItem, name) }
    function show(installable) {
        panel.present({current: "6.6.2", version: "6.7.0", name: "Moonlight-VPlus-Portable-x64-6.7.0.zip",
                       size: "58.3 MiB", installable: installable, url: "https://example.org/build.zip",
                       page: "https://example.org/release", notes: ""})
        tryVerify(() => panel.opened)
    }
    function init() {
        actions.installs = actions.cancels = 0
        actions.skipped = ""
        actions.writable = true
        panel.hasBrowser = true
        links.clear()
    }
    function cleanup() {
        panel.failed()
        tryVerify(() => !panel.visible)
        stackView.width = 800
        stackView.height = 640
    }
    function test_responsivePreview() {
        show(true)
        panel.receiveNotes("6.7.0", "### Changes\n- One\n" + "Long text\n".repeat(60))
        const artwork = item("updateArtwork")
        const preview = item("notesPreview")
        const primary = item("updateNow")
        tryVerify(() => artwork.visible && preview.height > artwork.height)
        compare(artwork.height, artwork.width)
        verify(item("targetVersion").mapToItem(artwork, 0, 0).x < 0)
        for (const size of [[420, 640], [480, 390], [360, 480]]) {
            stackView.width = size[0]
            stackView.height = size[1]
            tryVerify(() => !artwork.visible && preview.visible && preview.height > 0 &&
                      panel.width <= stackView.width && panel.height <= stackView.height)
            waitForRendering(panel.contentItem)
            const corner = primary.mapToItem(panel.contentItem, primary.width, primary.height)
            verify(corner.x <= panel.availableWidth + 1 && corner.y <= panel.availableHeight + 1)
            verify(item("updateLater").activeFocus)
        }
    }
    function test_plainTextSections() {
        show(true)
        panel.receiveNotes("6.7.0", "## Moonlight 6.7.0\n### Changes\n- <b>Text</b>\n### Fixes\n- [Link](https://example.org)")
        compare(panel.blocks.length, 4)
        verify(panel.blocks[0].heading && panel.blocks[2].heading)
        compare(panel.blocks[1].text, "• <b>Text</b>")
        compare(panel.blocks[3].text, "• Link")
        compare(item("notesBody").children[1].textFormat, Text.PlainText)
    }
    function test_later() {
        show(true)
        tryVerify(() => item("updateLater").activeFocus)
        keyClick(Qt.Key_Return)
        tryVerify(() => !panel.visible)
        compare(actions.installs, 0)
        compare(actions.skipped, "")
        compare(links.count, 0)
    }
    function test_toolbarOpensPreviewOnly() {
        const data = {current: "6.6.2", version: "6.7.0", installable: true,
                      url: "https://example.org/build.zip", notes: "Release notes"}
        panel.queueOffer(data)
        verify(!!panel.pendingOffer)
        panel.reopen()
        tryVerify(() => panel.opened)
        compare(panel.pendingOffer, null)
        compare(actions.installs, 0)
        panel.later()
        tryVerify(() => !panel.visible)
        compare(panel.availableUpdate.version, "6.7.0")
        panel.reopen()
        tryVerify(() => panel.opened)
        verify(item("updateLater").activeFocus)
        compare(actions.installs, 0)
        panel.skip()
        tryVerify(() => !panel.visible)
        compare(panel.availableUpdate, null)
        panel.reopen()
        verify(!panel.visible)
        compare(actions.installs, 0)
        compare(links.count, 0)
        panel.queueOffer({latest: true, current: "6.6.2"})
        compare(panel.availableUpdate, null)
        panel.pendingOffer = null
    }
    function test_releasePreview() {
        show(true)
        verify(panel.loadingNotes)
        panel.receiveNotes("6.6.2", "stale")
        compare(panel.preview, "")
        panel.receiveNotes("6.7.0", "## Moonlight V+ 6.7.0\n\n### Changes\n- [Fix](https://example.org)\n" +
                           "Long text\n".repeat(45))
        verify(panel.preview.startsWith("Changes\n• Fix"))
        const list = item("notesList")
        // The notes can arrive before the first layout pass on Basic.
        tryVerify(() => list.height > 0 && list.contentHeight > list.height && !list.atYEnd)
        list.forceActiveFocus()
        tryVerify(() => list.activeFocus)
        keyClick(Qt.Key_Down)
        verify(list.contentY > 0)
        keyClick(Qt.Key_Up)
        compare(list.contentY, 0)
        compare(actions.installs, 0)
    }
    function test_noReleaseText() {
        show(true)
        panel.receiveNotes("6.7.0", "")
        verify(!item("notesPreview").visible)
        verify(item("releaseNotes").visible)
        verify(item("updateLater").activeFocus)
    }
    function test_escapeDoesNotSkip() {
        show(true)
        keyClick(Qt.Key_Escape)
        tryVerify(() => !panel.visible)
        compare(actions.skipped, "")
        compare(actions.installs, 0)
        compare(actions.cancels, 0)
    }
    function test_latest() {
        panel.present({latest: true, current: "6.6.2", page: "https://example.org/release"})
        tryVerify(() => panel.opened)
        verify(!item("updateNow").visible)
        verify(!item("skipVersion").visible)
        panel.skip()
        panel.proceed()
        compare(actions.skipped, "")
        compare(actions.installs, 0)
        keyClick(Qt.Key_Return)
        tryVerify(() => !panel.visible)
    }
    function test_verificationCannotBeCancelled() {
        show(true)
        panel.proceed()
        panel.verifying = true
        panel.downloading = false
        keyClick(Qt.Key_Escape)
        panel.later()
        compare(actions.cancels, 0)
        verify(panel.opened)
        verify(!panel.inspected)
    }
    function test_signProgressAndInspection() {
        show(true)
        const loader = item("updateArtwork")
        tryVerify(() => !!loader.item)
        const scene = loader.item
        tryCompare(scene, "status", Image.Ready)
        const sign = item("updateSign")
        const label = item("updateSignText")
        verify(sign.visible)
        compare(label.text, "V+")
        panel.proceed()
        compare(label.text, "…")
        panel.progress = 53
        compare(label.text, "53%")
        panel.progress = 100
        panel.verifying = true
        panel.downloading = false
        verify(sign.visible)
        compare(label.text, "…")
        panel.inspected = true
        verify(!sign.visible)
        tryCompare(scene, "celebration", 1)
        panel.failed()
        tryVerify(() => !panel.visible)
        show(true)
        tryVerify(() => item("updateSign").visible)
        compare(item("updateSignText").text, "V+")
    }
    function test_noBrowser() {
        panel.hasBrowser = false
        show(false)
        verify(!item("releaseNotes").visible)
        verify(!item("updateNow").visible)
        panel.proceed()
        compare(links.count, 0)
        panel.hasBrowser = true
    }
    function test_skip() {
        show(true)
        keyClick(Qt.Key_Left)
        tryVerify(() => item("skipVersion").activeFocus)
        keyClick(Qt.Key_Return)
        tryCompare(actions, "skipped", "6.7.0")
        compare(actions.installs, 0)
    }
    function test_cancelDownload() {
        show(true)
        keyClick(Qt.Key_Right)
        tryVerify(() => item("updateNow").activeFocus)
        keyClick(Qt.Key_Return)
        tryCompare(actions, "installs", 1)
        panel.proceed()
        compare(actions.installs, 1)
        panel.progress = 50
        keyClick(Qt.Key_Escape)
        tryCompare(actions, "cancels", 1)
        tryVerify(() => !panel.visible)
    }
    function test_skipFailureAllowsRetry() {
        show(true)
        actions.writable = false
        waitForRendering(panel.contentItem)
        mouseClick(item("skipVersion"))
        verify(panel.opened && !!panel.status)
        compare(actions.skipped, "")
        actions.writable = true
        panel.skip()
        compare(actions.skipped, "6.7.0")
        tryVerify(() => !panel.visible)
    }
    function test_progressAndCancelButton() {
        show(true)
        mouseClick(item("updateNow"))
        compare(actions.installs, 1)
        panel.progress = 53
        waitForRendering(panel.contentItem)
        verify(!item("skipVersion").visible)
        verify(!item("updateNow").visible)
        verify(!panel.inspected)
        mouseClick(item("updateLater"))
        tryCompare(actions, "cancels", 1)
        tryVerify(() => !panel.visible)
        show(true)
        compare(panel.progress, -1)
        verify(!panel.busy)
    }
    function test_browser() {
        show(false)
        compare(links.count, 0)
        mouseClick(item("releaseNotes"))
        compare(links.signalArguments[0][0], "https://example.org/release")
        verify(panel.visible)
        mouseClick(item("updateNow"))
        compare(links.signalArguments[1][0], "https://example.org/build.zip")
        compare(actions.installs, 0)
    }
}
