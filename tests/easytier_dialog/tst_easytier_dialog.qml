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
        property string code
        property bool writable
        property string lastHost
        property int failures: 0
        function directConnectionStatus(uuid) {
            if (uuid !== "test-host") return {}
            return {name: "Living room", state: state, code: code, failures: failures,
                    canEnroll: ["disabled", "expired", "unavailable", "rejected"].includes(state),
                    canDisable: ["pending", "retrying", "discoveryError", "direct", "lan", "ready"].includes(state)}
        }
        function setDirectConnectionEnabled(uuid, enabled) {
            lastHost = uuid
            if (!writable) return false
            state = enabled ? "pending" : "disabled"
            code = ""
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
        backend.code = ""
        backend.writable = true
        backend.lastHost = ""
        backend.failures = 0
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
        mouseClick(button)
    }
    function test_authorizeAndReturnToLan() {
        press("enrollButton")
        compare(panel.phase, "pending")
        compare(backend.lastHost, "test-host")
        backend.code = "12ab34cd"
        tryCompare(panel, "approvalCode", backend.code)
        panel.close()
        panel.showHost("test-host")
        compare(panel.approvalCode, "12ab34cd")
        backend.code = ""
        backend.state = "lan"
        tryCompare(panel, "phase", "lan")
        backend.state = "retrying"
        panel.refresh()
        press("retryButton")
        compare(panel.phase, "searching")
        backend.state = "direct"
        panel.refresh()
        verify(panel.statusText().length > 0)
        press("disableButton")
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
        compare(panel.statusText().indexOf("strict NATs"), -1)
        backend.failures = 3
        panel.refresh()
        compare(panel.natHint, true)
        verify(panel.statusText().indexOf("strict NATs") >= 0)
        backend.state = "searching"
        panel.refresh()
        verify(panel.statusText().indexOf("strict NATs") >= 0)
    }
    function test_retryAfterFailure_data() {
        return ["expired", "unavailable", "rejected"].map(state => ({tag: state, phase: state}))
    }
    function test_retryAfterFailure(data) {
        backend.state = data.phase
        panel.refresh()
        verify(panel.statusText().length > 0)
        backend.writable = false
        press("enrollButton")
        verify(panel.actionError.length > 0)
        compare(panel.phase, data.phase)
        backend.writable = true
        press("enrollButton")
        compare(panel.phase, "pending")
        compare(panel.actionError, "")
        press("disableButton")
        compare(panel.phase, "disabled")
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
        compare(disable.text, "Disable remote direct connection")
    }
}
