import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtTest
import "../../app/gui"

TestCase {
    id: testCase
    name: "CloseToTray"
    width: 640
    height: 480
    when: windowShown

    property string fakeTrayBackend: "native"
    property bool fakeIconAvailable: true
    property string backendOnCreate: ""
    property string backendOnShow: ""
    property int createdIcons: 0
    property int factoryCalls: 0
    property bool factoryAvailable: true
    property int hiddenIcons: 0
    property int queries: 0
    property int recoveries: 0

    Component {
        id: fakeIconFactory
        QtObject {
            readonly property bool available: testCase.fakeIconAvailable
            Component.onCompleted: {
                testCase.createdIcons += 1
                if (testCase.backendOnCreate !== "") {
                    testCase.fakeTrayBackend = testCase.backendOnCreate
                }
            }
            function show() {
                if (testCase.backendOnShow !== "") {
                    testCase.fakeTrayBackend = testCase.backendOnShow
                }
            }
            function hide() { testCase.hiddenIcons += 1 }
        }
    }

    Component {
        id: stateComponent
        TrayCloseState {
            enabled: true
            windowVisible: true
            createTrayIcon: function(parent) {
                testCase.factoryCalls += 1
                return testCase.factoryAvailable ? fakeIconFactory.createObject(parent) : null
            }
            queryBackend: function() {
                testCase.queries += 1
                return testCase.fakeTrayBackend
            }
            onRecoveryRequested: {
                testCase.recoveries += 1
                windowVisible = true
            }
        }
    }

    function init() {
        fakeTrayBackend = "native"
        fakeIconAvailable = true
        backendOnCreate = ""
        backendOnShow = ""
        createdIcons = 0
        factoryCalls = 0
        factoryAvailable = true
        hiddenIcons = 0
        queries = 0
        recoveries = 0
    }

    function test_trayRemovedBeforeMinimize() {
        var state = createTemporaryObject(stateComponent, testCase)
        verify(state.refreshAvailability())
        fakeTrayBackend = ""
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
        fakeTrayBackend = ""
        // Exercise the production polling timer and recovery signal.
        tryCompare(testCase, "recoveries", 1, 2500)
        verify(!state.minimizedToTray)
        verify(!state.available)
        fakeTrayBackend = "native"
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
        fakeTrayBackend = ""
        var state = createTemporaryObject(stateComponent, testCase)
        verify(!state.available)
        compare(createdIcons, 0)
        fakeTrayBackend = "platform"
        verify(state.beginMinimize())
        verify(state.available)
        compare(createdIcons, 1)
        compare(state.trayBackend, "platform")
    }

    function test_iconUnavailableDespiteGlobalAvailability() {
        var state = createTemporaryObject(stateComponent, testCase)
        fakeIconAvailable = false
        verify(!state.beginMinimize())
        verify(!state.minimizedToTray)
        compare(state.trayIcon, null)
        compare(createdIcons, 1)
        compare(hiddenIcons, 1)
    }

    function test_backendChangesDuringCreation() {
        fakeTrayBackend = "xembed"
        var state = createTemporaryObject(stateComponent, testCase)
        backendOnCreate = "platform"
        verify(!state.beginMinimize())
        verify(!state.minimizedToTray)
        compare(state.trayIcon, null)
        compare(createdIcons, 1)
    }

    function test_backendChangesDuringShow() {
        fakeTrayBackend = "xembed"
        var state = createTemporaryObject(stateComponent, testCase)
        backendOnShow = "platform"
        verify(!state.beginMinimize())
        verify(!state.minimizedToTray)
        compare(state.trayIcon, null)
        compare(hiddenIcons, 1)
        backendOnShow = ""
        verify(state.beginMinimize())
        compare(state.trayBackend, "platform")
        compare(createdIcons, 2)
    }

    function test_backendChangesWhileHidden() {
        fakeTrayBackend = "xembed"
        var state = createTemporaryObject(stateComponent, testCase)
        verify(state.beginMinimize())
        state.windowVisible = false
        fakeTrayBackend = "platform"
        tryCompare(testCase, "recoveries", 1, 2500)
        verify(!state.minimizedToTray)
        compare(state.trayIcon, null)
        verify(state.beginMinimize())
        compare(state.trayBackend, "platform")
        compare(createdIcons, 2)
    }

    function test_disabledTrayDoesNotHideWindow() {
        var state = createTemporaryObject(stateComponent, testCase, {enabled: false})
        verify(!state.beginMinimize())
        verify(!state.minimizedToTray)
        compare(queries, 0)
        compare(factoryCalls, 0)
    }

    function test_streamTransitionClearsTrayWithoutRestoringWindow() {
        var state = createTemporaryObject(stateComponent, testCase)
        verify(state.beginMinimize())
        state.windowVisible = false
        var previousQueries = queries
        state.enabled = false
        verify(!state.minimizedToTray)
        verify(!state.available)
        compare(state.trayIcon, null)
        verify(!state.beginMinimize())
        verify(!state.monitor.running)
        compare(queries, previousQueries)
        compare(recoveries, 0)
        state.windowVisible = true
        state.enabled = true
        verify(state.beginMinimize())
    }

    function test_restorePreviousVisibility_data() {
        return [
            {tag: "windowed", visibility: Window.Windowed},
            {tag: "maximized", visibility: Window.Maximized},
            {tag: "fullscreen", visibility: Window.FullScreen}
        ]
    }

    function test_restorePreviousVisibility(data) {
        var state = createTemporaryObject(stateComponent, testCase)
        // Transition just as the main window's visibility binding does.
        state.windowVisibility = data.visibility
        state.windowVisibility = Window.Minimized
        verify(state.beginMinimize())
        state.windowVisible = false
        state.windowVisibility = Window.Hidden

        // Keep the snapshot even if a platform reports an intermediate
        // display mode during the hide/show transition.
        state.windowVisibility = Window.Windowed
        state.windowVisibility = Window.Hidden

        var restored = Window.Hidden
        state.restoreWindow({
            showNormal: function() { restored = Window.Windowed },
            showMaximized: function() { restored = Window.Maximized },
            showFullScreen: function() { restored = Window.FullScreen }
        })
        compare(restored, data.visibility)
    }

    function test_trackLatestRestorableVisibility() {
        var state = createTemporaryObject(stateComponent, testCase)
        state.windowVisibility = Window.FullScreen
        state.windowVisibility = Window.Maximized
        state.windowVisibility = Window.Windowed
        state.windowVisibility = Window.Minimized
        compare(state.lastRestorableVisibility, Window.Windowed)
        state.windowVisibility = Window.Hidden
        compare(state.lastRestorableVisibility, Window.Windowed)
    }

    function test_startupDoesNotProbeOrLoadOptionalTray() {
        var state = createTemporaryObject(stateComponent, testCase)
        compare(queries, 0)
        compare(factoryCalls, 0)
        verify(state.refreshAvailability())
        compare(factoryCalls, 0)
    }

    function test_missingOptionalTrayModuleDoesNotHideWindow() {
        var state = createTemporaryObject(stateComponent, testCase)
        factoryAvailable = false
        verify(!state.beginMinimize())
        verify(!state.minimizedToTray)
        compare(state.trayIcon, null)
        compare(factoryCalls, 1)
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

        NavigableDialog {
            id: inputDialog
            onOpened: addressInput.forceActiveFocus()
            TextField {
                id: addressInput
            }
        }
    }

    function test_restoreFocusKeepsOpenDialog() {
        var state = createTemporaryObject(stateComponent, testCase)
        openDialog()
        var cancel = findChild(dialog, "cancelCloseButton")
        var overlay = dialogWindow.Overlay.overlay
        state.rememberFocus(dialogWindow.activeFocusItem, overlay)
        dialogWindow.hide()
        dialogWindow.show()
        dialogWindow.requestActivate()
        state.restoreFocus(dialogWindow.activeFocusItem, overlay, stackView)
        tryCompare(cancel, "activeFocus", true)
        dialog.close()
        tryCompare(dialog, "opened", false)
    }

    function test_restoreSavedDialogInputFocus() {
        var state = createTemporaryObject(stateComponent, testCase)
        dialogWindow.requestActivate()
        inputDialog.open()
        tryCompare(inputDialog, "opened", true)
        tryCompare(addressInput, "activeFocus", true)
        var overlay = dialogWindow.Overlay.overlay
        state.rememberFocus(dialogWindow.activeFocusItem, overlay)
        compare(state.focusBeforeTray, addressInput)

        dialogWindow.hide()
        dialogWindow.show()
        dialogWindow.requestActivate()
        // Some window managers deliver activation after restoreFromTray().
        state.restoreFocus(null, overlay, stackView)
        tryCompare(addressInput, "activeFocus", true)
        addressInput.text = "192.168.0."
        addressInput.cursorPosition = addressInput.text.length
        keyClick(Qt.Key_1)
        compare(addressInput.text, "192.168.0.1")
        inputDialog.close()
        tryCompare(inputDialog, "opened", false)
    }

    function test_restoreFocusFallsBackAfterDialogCloses() {
        var state = createTemporaryObject(stateComponent, testCase)
        openDialog()
        var overlay = dialogWindow.Overlay.overlay
        state.rememberFocus(dialogWindow.activeFocusItem, overlay)
        dialog.close()
        tryCompare(dialog, "opened", false)
        state.restoreFocus(dialogWindow.activeFocusItem, overlay, stackView)
        tryCompare(stackView, "activeFocus", true)
    }

    SignalSpy { id: minimizeSpy; target: dialog; signalName: "minimizeRequested" }
    SignalSpy { id: exitSpy; target: dialog; signalName: "exitRequested" }
    SignalSpy { id: cancelSpy; target: dialog; signalName: "cancelRequested" }

    function openDialog() {
        minimizeSpy.clear()
        exitSpy.clear()
        cancelSpy.clear()
        dialogWindow.requestActivate()
        dialog.openWithFocus(dialogWindow.activeFocusItem)
        tryCompare(dialog, "opened", true)
        var cancel = findChild(dialog, "cancelCloseButton")
        verify(cancel)
        tryCompare(cancel, "activeFocus", true)
    }

    function test_askMinimizePreservesOriginalInputFocus() {
        var state = createTemporaryObject(stateComponent, testCase)
        dialogWindow.requestActivate()
        inputDialog.open()
        tryCompare(inputDialog, "opened", true)
        tryCompare(addressInput, "activeFocus", true)
        openDialog()
        keyClick(Qt.Key_Right)
        keyClick(Qt.Key_Return)
        tryCompare(minimizeSpy, "count", 1)
        tryCompare(dialog, "opened", false)
        compare(minimizeSpy.signalArguments[0][1], addressInput)
        var overlay = dialogWindow.Overlay.overlay
        state.rememberFocus(minimizeSpy.signalArguments[0][1], overlay)
        verify(state.beginMinimize())
        dialogWindow.hide()
        dialogWindow.show()
        dialogWindow.requestActivate()
        state.restoreFocus(dialogWindow.activeFocusItem, overlay, stackView)
        tryCompare(addressInput, "activeFocus", true)
        addressInput.text = "192.168.0."
        addressInput.cursorPosition = addressInput.text.length
        keyClick(Qt.Key_1)
        compare(addressInput.text, "192.168.0.1")
        inputDialog.close()
        tryCompare(inputDialog, "opened", false)
    }

    function test_askCancelRestoresOriginalInputFocus() {
        var state = createTemporaryObject(stateComponent, testCase)
        dialogWindow.requestActivate()
        inputDialog.open()
        tryCompare(inputDialog, "opened", true)
        tryCompare(addressInput, "activeFocus", true)
        openDialog()
        keyClick(Qt.Key_Escape)
        tryCompare(cancelSpy, "count", 1)
        tryCompare(dialog, "opened", false)
        compare(cancelSpy.signalArguments[0][0], addressInput)
        compare(minimizeSpy.count, 0)
        var overlay = dialogWindow.Overlay.overlay
        state.rememberFocus(cancelSpy.signalArguments[0][0], overlay)
        state.restoreFocus(dialogWindow.activeFocusItem, overlay, stackView)
        tryCompare(addressInput, "activeFocus", true)
        inputDialog.close()
        tryCompare(inputDialog, "opened", false)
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
