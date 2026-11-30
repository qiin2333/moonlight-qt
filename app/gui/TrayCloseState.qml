import QtQuick 2.9

QtObject {
    id: state

    property bool enabled: false
    property var queryBackend: function() { return "" }
    property Component trayFactory
    property bool available: false
    property bool minimizedToTray: false
    property bool windowVisible: false
    property var trayIcon: null
    property string trayBackend: ""

    signal recoveryRequested()

    function releaseTray() {
        if (trayIcon) {
            trayIcon.hide()
            trayIcon.destroy()
            trayIcon = null
        }
        trayBackend = ""
    }

    // The current platform and the icon's selected backend must agree.
    // Reading SystemTrayIcon.available alone cannot detect a fallback
    // switching to a different backend on XCB.
    function refreshAvailability() {
        var backend = enabled ? queryBackend() : ""
        available = backend !== ""
        if (minimizedToTray && (!available || backend !== trayBackend ||
                                !trayIcon || !trayIcon.available)) {
            recoveryRequested()
        }
        return available
    }

    function beginMinimize() {
        if (minimizedToTray || !enabled || !trayFactory) {
            return false
        }

        var backend = queryBackend()
        available = backend !== ""
        if (!available) {
            return false
        }

        // Recreate for every minimize, after the tray is available. Qt's
        // XCB backend is selected at construction, not when shown.
        releaseTray()
        trayIcon = trayFactory.createObject(state)
        trayBackend = backend
        if (trayIcon && trayIcon.available && queryBackend() === backend) {
            trayIcon.show()
            // A host may disappear or change between querying, constructing
            // and showing the icon. Leave the window visible in that case.
            if (queryBackend() === backend && trayIcon.available) {
                minimizedToTray = true
                return true
            }
        }

        releaseTray()
        refreshAvailability()
        return false
    }

    // Includes direct window.visible = true assignments at stream completion.
    onWindowVisibleChanged: {
        if (windowVisible) {
            minimizedToTray = false
            releaseTray()
        }
    }

    Component.onCompleted: refreshAvailability()

    // Poll only while hidden. If the tray service disappears or the selected
    // backend changes, restore the window rather than leaving it inaccessible.
    property Timer monitor: Timer {
        interval: 1000
        repeat: true
        running: state.enabled && state.minimizedToTray
        onTriggered: state.refreshAvailability()
    }
}
