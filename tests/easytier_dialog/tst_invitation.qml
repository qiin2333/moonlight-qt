import QtQuick
import QtQuick.Controls
import QtTest
import "../../app/gui"

TestCase {
    id: stackView
    name: "RemoteInvitationDialog"
    width: 500
    height: 420
    when: windowShown

    QtObject {
        id: actions
        property int cancels
        property int accepts
        property int starts
        property int retries
        property int row
        property int failures
        property bool conflict
        property string error
        signal invitationChanged(string phase, string detail)
        function startInvitation(link, uuid) { ++starts; return error }
        function respondToInvitation(accept) { if (accept) ++accepts; else ++cancels }
        function remoteOpenStatus(uuid) { return {index: row, name: "Desk", failed: row === -2,
                                                  failures: failures, conflict: conflict,
                                                  verified: row >= 0, direct: row === 0} }
        function retryDirectConnection(uuid) { ++retries; row = -1 }
    }
    RemoteInvitationDialog { id: panel; manager: actions }
    SignalSpy { id: openedHost; target: panel; signalName: "ready" }
    function item(name) { return findChild(panel.contentItem, name) }
    function init() {
        actions.cancels = actions.accepts = actions.starts = actions.retries = 0
        actions.row = -1
        actions.failures = 0
        actions.conflict = false
        actions.error = ""
        openedHost.clear()
        panel.showInput("", "private")
        tryVerify(() => panel.opened)
    }
    function cleanup() {
        panel.close()
        tryVerify(() => !panel.visible)
    }
    function test_retryHintDoesNotBlockManualRetry() {
        actions.row = -2
        actions.failures = 3
        panel.waitForHost("host", false)
        verify(panel.message(panel.phase).includes("still allows"))
        panel.submit()
        compare(actions.retries, 1)
        compare(panel.phase, "opening")
        actions.failures = 1
        actions.row = -2
        panel.checkHost()
        compare(panel.phase, "retryOpen")
        verify(!panel.message(panel.phase).includes("still allows"))
    }
    function test_specificFailureMessagesTakePriority() {
        actions.row = -2
        actions.failures = 3
        actions.conflict = true
        panel.waitForHost("host", false, true)
        compare(panel.phase, "ports")
        verify(!panel.repeatedFailure)
        verify(!panel.message(panel.phase).includes("still allows"))
        actions.conflict = false
        panel.waitForHost("host", true)
        compare(panel.phase, "retryOpen")
        verify(panel.message(panel.phase).includes("No new invitation"))
        verify(!panel.message(panel.phase).includes("still allows"))
    }
    function test_probeOnly() {
        actions.row = -2
        panel.waitForHost("host", false, true)
        compare(panel.phase, "retryOpen")
        panel.submit()
        compare(actions.retries, 1)
        actions.row = 0
        panel.checkHost()
        compare(panel.phase, "ready")
        actions.row = 1
        panel.waitForHost("host", false, true)
        compare(panel.phase, "reachable")
        compare(openedHost.count, 0)
    }
    function test_inputAndCancel() {
        const field = item("invitationField")
        tryVerify(() => field.activeFocus)
        compare(field.echoMode, TextInput.Password)
        actions.error = "expired"
        keyClick(Qt.Key_Return)
        compare(field.text, "")
        verify(panel.inputError.length > 0)
        compare(panel.phase, "input")
        actions.error = ""
        field.text = "private"
        keyClick(Qt.Key_Return)
        compare(actions.starts, 2)
        compare(field.text, "")
        actions.invitationChanged("confirmPair", "<b>Desk</b>")
        tryVerify(() => item("invitationAction").activeFocus)
        waitForRendering(panel.contentItem)
        mouseClick(item("invitationAction"))
        compare(actions.accepts, 1)
        actions.invitationChanged("pin", "0000")
        keyClick(Qt.Key_Escape)
        tryCompare(actions, "cancels", 1)
        actions.invitationChanged("saved", "host")
        compare(openedHost.count, 0)
    }
    function test_keyboardNavigationAndIdentityChange() {
        const field = item("invitationField")
        tryVerify(() => field.activeFocus)
        keyClick(Qt.Key_Down)
        tryVerify(() => item("invitationAction").activeFocus)
        keyClick(Qt.Key_Return)
        compare(actions.starts, 1)
        actions.invitationChanged("confirm", "Desk")
        tryVerify(() => item("invitationAction").activeFocus)
        keyClick(Qt.Key_Return)
        compare(actions.accepts, 1)
        actions.invitationChanged("identity", "")
        tryVerify(() => item("cancelButton").activeFocus)
        verify(!item("invitationAction").visible)
        keyClick(Qt.Key_Return)
        tryVerify(() => !panel.visible)
        compare(actions.cancels, 0)
        compare(openedHost.count, 0)
    }
    function test_approvalAndRetry() {
        panel.submit()
        actions.invitationChanged("confirm", "Desk")
        panel.submit()
        actions.invitationChanged("approval", "1234abcd")
        verify(panel.hasCode)
        actions.invitationChanged("retryRegistration", "")
        panel.submit()
        compare(actions.accepts, 2)
        compare(actions.starts, 1)
        actions.row = -2
        actions.invitationChanged("saved", "host")
        compare(panel.phase, "retryOpen")
        verify(panel.justSaved)
        panel.submit()
        compare(actions.retries, 1)
        actions.row = 3
        tryCompare(openedHost, "count", 1)
        compare(openedHost.signalArguments[0][0], 3)
        compare(actions.cancels, 0)
    }
    function test_noNavigationAfterClose() {
        panel.submit()
        actions.invitationChanged("saved", "host")
        panel.close()
        actions.row = 2
        panel.checkHost()
        compare(openedHost.count, 0)
        compare(actions.cancels, 0)
    }
}
