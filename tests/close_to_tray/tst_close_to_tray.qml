import QtQuick
import QtQuick.Controls
import QtTest
import "../../app/gui"

TestCase {
    id: testCase
    name: "CloseToTray"
    width: 640
    height: 480
    when: windowShown

    property bool fakeTrayAvailable: true
    property int queries: 0
    property int recoveries: 0

    Component {
        id: stateComponent
        TrayCloseState {
            enabled: true
            windowVisible: true
            queryAvailable: function() {
                testCase.queries += 1
                return testCase.fakeTrayAvailable
            }
            onRecoveryRequested: {
                testCase.recoveries += 1
                windowVisible = true
            }
        }
    }

    function init() {
        fakeTrayAvailable = true
        queries = 0
        recoveries = 0
    }

    function test_trayRemovedBeforeMinimize() {
        var state = createTemporaryObject(stateComponent, testCase)
        verify(state.available)
        fakeTrayAvailable = false
        verify(!state.beginMinimize())
        verify(!state.minimizedToTray)
        verify(!state.available)
        verify(queries >= 2)
    }

    function test_trayRemovedWhileHidden() {
        var state = createTemporaryObject(stateComponent, testCase)
        verify(state.beginMinimize())
        verify(state.minimizedToTray)
        state.windowVisible = false
        fakeTrayAvailable = false
        // Exercise the production polling timer and recovery signal.
        tryCompare(testCase, "recoveries", 1, 2500)
        verify(!state.minimizedToTray)
        verify(!state.available)
        fakeTrayAvailable = true
        verify(state.beginMinimize())
    }

    function test_externalWindowShowAllowsMinimizingAgain() {
        var state = createTemporaryObject(stateComponent, testCase)
        // The same visibility binding is used by the real main window.
        state.windowVisible = Qt.binding(function() { return dialogWindow.visible })
        verify(state.beginMinimize())
        verify(!state.beginMinimize())
        dialogWindow.visible = false
        verify(state.minimizedToTray)
        dialogWindow.visible = true
        verify(!state.minimizedToTray)
        verify(state.beginMinimize())
    }

    function test_trayAppearsBeforeMinimize() {
        fakeTrayAvailable = false
        var state = createTemporaryObject(stateComponent, testCase)
        verify(!state.available)
        fakeTrayAvailable = true
        verify(state.beginMinimize())
        verify(state.available)
    }

    function test_disabledTrayDoesNotHideWindow() {
        var state = createTemporaryObject(stateComponent, testCase, {enabled: false})
        verify(!state.beginMinimize())
        verify(!state.minimizedToTray)
        compare(queries, 0)
    }

    ApplicationWindow {
        id: dialogWindow
        width: 640
        height: 480
        visible: true

        StackView {
            id: stackView
            anchors.fill: parent
            initialItem: Item { }
        }

        CloseActionDialog {
            id: dialog
        }
    }

    SignalSpy { id: minimizeSpy; target: dialog; signalName: "minimizeRequested" }
    SignalSpy { id: exitSpy; target: dialog; signalName: "exitRequested" }

    function openDialog() {
        minimizeSpy.clear()
        exitSpy.clear()
        dialogWindow.requestActivate()
        dialog.open()
        tryCompare(dialog, "opened", true)
        var cancel = findChild(dialog, "cancelCloseButton")
        verify(cancel)
        tryCompare(cancel, "activeFocus", true)
    }

    function test_gamepadNavigateRememberAndMinimize() {
        openDialog()
        var remember = findChild(dialog, "rememberCloseAction")
        var minimize = findChild(dialog, "minimizeCloseButton")
        verify(remember && minimize)
        keyClick(Qt.Key_Right)
        tryCompare(minimize, "activeFocus", true)
        keyClick(Qt.Key_Up)
        tryCompare(remember, "activeFocus", true)
        keyClick(Qt.Key_Return)
        compare(remember.checked, true)
        keyClick(Qt.Key_Down)
        tryCompare(minimize, "activeFocus", true)
        keyClick(Qt.Key_Return)
        tryCompare(minimizeSpy, "count", 1)
        compare(minimizeSpy.signalArguments[0][0], true)
        tryCompare(dialog, "opened", false)
    }

    function test_gamepadNavigateExitAndCancel() {
        openDialog()
        var exit = findChild(dialog, "exitCloseButton")
        verify(exit)
        keyClick(Qt.Key_Left)
        tryCompare(exit, "activeFocus", true)
        keyClick(Qt.Key_Enter)
        tryCompare(exitSpy, "count", 1)
        compare(exitSpy.signalArguments[0][0], false)
        tryCompare(dialog, "opened", false)
        openDialog()
        keyClick(Qt.Key_Return)
        tryCompare(dialog, "opened", false)
        compare(minimizeSpy.count, 0)
        compare(exitSpy.count, 0)
    }

    function test_mouseMinimizeRemainsAvailable() {
        openDialog()
        var minimize = findChild(dialog, "minimizeCloseButton")
        verify(minimize)
        mouseClick(minimize)
        tryCompare(minimizeSpy, "count", 1)
        compare(minimizeSpy.signalArguments[0][0], false)
        tryCompare(dialog, "opened", false)
    }
}
