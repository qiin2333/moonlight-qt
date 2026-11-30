import QtQuick 2.9

QtObject {
    id: state

    property bool enabled: false
    property var queryAvailable: function() { return false }
    property bool available: false
    property bool minimizedToTray: false
    property bool windowVisible: false

    signal recoveryRequested()

    // Unlike Qt.labs.platform.SystemTrayIcon.available (CONSTANT), this
    // queries Qt's current platform tray availability each time.
    function refreshAvailability() {
        available = enabled && queryAvailable()
        if (minimizedToTray && !available) {
            recoveryRequested()
        }
        return available
    }

    function beginMinimize() {
        if (minimizedToTray || !refreshAvailability()) {
            return false
        }
        minimizedToTray = true
        return true
    }

    // Includes direct window.visible = true assignments at stream completion.
    onWindowVisibleChanged: {
        if (windowVisible) {
            minimizedToTray = false
        }
    }

    Component.onCompleted: refreshAvailability()

    // Poll only while hidden. If the tray service disappears, restore the
    // window rather than leaving the user without a way to reopen it.
    property Timer monitor: Timer {
        interval: 1000
        repeat: true
        running: state.enabled && state.minimizedToTray
        onTriggered: state.refreshAvailability()
    }
}
