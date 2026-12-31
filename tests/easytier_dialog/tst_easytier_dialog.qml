import QtQuick
import QtQuick.Controls
import QtTest
import "../../app/gui"

TestCase {
    id: stackView
    name: "DirectConnectionDialog"
    width: 640
    height: 480
    when: windowShown

    QtObject {
        id: backend
        property string state
        property bool writable
        property string lastHost
        property int failures: 0
        property string generation
        function directConnectionStatus(uuid) {
            if (uuid !== "test-host" && uuid !== "other-host") return {}
            return {name: uuid === "test-host" ? "Living room" : "Desk",
                    state: state, failures: failures, generation: generation,
                    canDisable: ["retrying", "discoveryError", "direct", "lan", "ready"].includes(state)}
        }
        function disableDirectConnection(uuid, expectedGeneration) {
            lastHost = uuid
            if (expectedGeneration !== generation) return false
            if (!writable) return false
            state = "disabled"
            return true
        }
        function retryDirectConnection(uuid) {
            lastHost = uuid
            state = "searching"
        }
    }
    DirectConnectionDialog {
        id: panel
        manager: backend
    }
    function init() {
        backend.state = "disabled"
        backend.writable = true
        backend.lastHost = ""
        backend.failures = 0
        backend.generation = "1"
        panel.showHost("test-host")
        tryVerify(() => panel.opened)
    }
    function cleanup() {
        panel.close()
        tryVerify(() => !panel.visible)
    }
    function press(label) {
        const button = findChild(panel.contentItem, label)
        verify(button && button.visible && button.enabled)
        // A phase change may have moved the disable button into the old retry
        // position. Wait for the layout pass before sending a pointer event.
        waitForRendering(panel.contentItem)
        mouseClick(button)
    }
    SignalSpy { id: invited; target: panel; signalName: "invite" }
    function confirmRemoval() {
        press("disableButton")
        const confirmation = findChild(panel, "removeConfirmation")
        tryVerify(() => confirmation.opened)
        mouseClick(confirmation.standardButton(DialogButtonBox.Ok))
        tryVerify(() => !confirmation.visible)
    }
    function test_cancelRemoval() {
        backend.state = "ready"
        panel.refresh()
        press("disableButton")
        const confirmation = findChild(panel, "removeConfirmation")
        tryVerify(() => confirmation.opened)
        verify(confirmation.text.includes("Living room"))
        verify(confirmation.standardButton(DialogButtonBox.Cancel).activeFocus)
        keyClick(Qt.Key_Return)
        tryVerify(() => !confirmation.visible)
        compare(backend.lastHost, "")
        compare(panel.phase, "ready")
        tryVerify(() => panel.disableAction.activeFocus)
    }
    function test_replacedAuthorizationCannotBeRemoved() {
        backend.state = "ready"
        panel.refresh()
        press("disableButton")
        const confirmation = findChild(panel, "removeConfirmation")
        tryVerify(() => confirmation.opened)
        backend.generation = "2"
        confirmation.accept()
        tryVerify(() => !confirmation.visible)
        compare(backend.lastHost, "")
        compare(panel.phase, "ready")
    }
    function test_switchingHostDismissesConfirmation() {
        backend.state = "ready"
        panel.refresh()
        press("disableButton")
        const confirmation = findChild(panel, "removeConfirmation")
        tryVerify(() => confirmation.opened)
        panel.showHost("other-host")
        tryVerify(() => !confirmation.visible)
        compare(backend.lastHost, "")
        compare(panel.info.name, "Desk")
        confirmRemoval()
        compare(backend.lastHost, "other-host")
    }
    function test_revocationDismissesConfirmation() {
        backend.state = "ready"
        panel.refresh()
        press("disableButton")
        const confirmation = findChild(panel, "removeConfirmation")
        tryVerify(() => confirmation.opened)
        backend.state = "revoked"
        panel.refresh()
        tryVerify(() => !confirmation.visible)
        compare(backend.lastHost, "")
        compare(panel.phase, "revoked")
    }
    function test_requestUsesInvitation() {
        invited.clear()
        press("enrollButton")
        compare(invited.count, 1)
        compare(invited.signalArguments[0][0], "test-host")
        compare(backend.lastHost, "")
        tryVerify(() => !panel.visible)
    }
    function test_authorized() {
        backend.state = "lan"
        tryCompare(panel, "phase", "lan")
        backend.state = "retrying"
        panel.refresh()
        press("retryButton")
        compare(panel.phase, "searching")
        backend.state = "direct"
        panel.refresh()
        verify(panel.statusText().length > 0)
        confirmRemoval()
        compare(panel.phase, "disabled")
    }
    function test_standbyToDirectFallback() {
        backend.state = "ready"
        panel.refresh()
        verify(panel.statusText().includes("standby"))
        backend.state = "direct"
        panel.refresh()
        verify(panel.statusText().includes("Connected through"))
    }
    function test_natHintAfterRepeatedFailures() {
        backend.state = "retrying"
        backend.failures = 2
        panel.refresh()
        compare(panel.natHint, false)
        verify(!panel.statusText().includes("still allows"))
        compare(panel.statusText().indexOf("strict NATs"), -1)
        backend.failures = 3
        panel.refresh()
        compare(panel.natHint, true)
        verify(panel.statusText().includes("still allows"))
        verify(panel.statusText().indexOf("strict NATs") >= 0)
        backend.state = "searching"
        panel.refresh()
        verify(panel.statusText().indexOf("strict NATs") >= 0)
    }
    function test_disableFailurePreservesGrant() {
        backend.state = "direct"
        panel.refresh()
        backend.writable = false
        confirmRemoval()
        verify(panel.actionError.length > 0)
        compare(panel.phase, "direct")
        backend.writable = true
        confirmRemoval()
        compare(panel.phase, "disabled")
        compare(panel.actionError, "")
    }
    function test_revoked() {
        backend.state = "revoked"
        panel.refresh()
        verify(panel.statusText().includes("revoked"))
        verify(findChild(panel.contentItem, "enrollButton").visible)
        verify(!findChild(panel.contentItem, "disableButton").visible)
    }
    function test_removedHost() {
        panel.showHost("unknown-host")
        tryVerify(() => !panel.visible)
    }

    function test_discoveryRefreshErrorKeepsAuthorizationActions() {
        backend.state = "discoveryError"
        panel.refresh()
        const retry = findChild(panel.contentItem, "retryButton")
        const disable = findChild(panel.contentItem, "disableButton")
        verify(retry && retry.visible)
        compare(retry.text, "Retry discovery")
        verify(disable && disable.visible)
        compare(disable.text, "Remove remote connection")
    }
}
