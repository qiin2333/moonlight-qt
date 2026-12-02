import QtQuick 2.9
import QtQuick.Window 2.2

QtObject {
    id: state

    property bool enabled: false
    property var queryBackend: function() { return "" }
    property var createTrayIcon: function(parent) { return null }
    property bool available: false
    property bool minimizedToTray: false
    property bool windowVisible: false
    property int windowVisibility: Window.Hidden
    property int lastRestorableVisibility: Window.Windowed
    property int visibilityBeforeTray: Window.Windowed
    property var trayIcon: null
    property string trayBackend: ""
    property Item focusBeforeTray: null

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
        if (minimizedToTray || !enabled) {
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
        trayIcon = createTrayIcon(state)
        trayBackend = backend
        if (enabled && trayIcon && trayIcon.available && queryBackend() === backend) {
            trayIcon.show()
            // A host may disappear or change between querying, constructing
            // and showing the icon. Leave the window visible in that case.
            if (enabled && queryBackend() === backend && trayIcon && trayIcon.available) {
                visibilityBeforeTray = lastRestorableVisibility
                minimizedToTray = true
                return true
            }
        }

        releaseTray()
        refreshAvailability()
        return false
    }

    // A window manager may request close while the window is already minimized.
    // Ignore transient Minimized/Hidden states so its prior display mode survives.
    onWindowVisibilityChanged: {
        if (windowVisibility === Window.Windowed ||
                windowVisibility === Window.Maximized ||
                windowVisibility === Window.FullScreen) {
            lastRestorableVisibility = windowVisibility
        }
    }

    function restoreWindow(window) {
        if (visibilityBeforeTray === Window.Maximized) {
            window.showMaximized()
        }
        else if (visibilityBeforeTray === Window.FullScreen) {
            window.showFullScreen()
        }
        else {
            window.showNormal()
        }
    }

    function isOverlayFocus(item, overlay) {
        if (!overlay || !item || !item.visible || !item.enabled) {
            return false
        }
        for (var parent = item; parent; parent = parent.parent) {
            if (parent === overlay) {
                return true
            }
        }
        return false
    }

    function rememberFocus(item, overlay) {
        focusBeforeTray = isOverlayFocus(item, overlay) ? item : null
    }

    function restoreFocus(currentItem, overlay, fallback) {
        // An open popup may already have regained focus. Leave it alone.
        if (!isOverlayFocus(currentItem, overlay)) {
            if (isOverlayFocus(focusBeforeTray, overlay)) {
                focusBeforeTray.forceActiveFocus()
            }
            else {
                fallback.forceActiveFocus()
            }
        }
        focusBeforeTray = null
    }

    // Streaming transitions own window visibility. Drop any pending tray
    // state instead of restoring the main window during a stream.
    onEnabledChanged: {
        if (!enabled) {
            available = false
            focusBeforeTray = null
            minimizedToTray = false
            releaseTray()
        }
    }

    // Includes direct window.visible = true assignments at stream completion.
    onWindowVisibleChanged: {
        if (windowVisible) {
            minimizedToTray = false
            releaseTray()
        }
    }

    // Poll only while hidden. If the tray service disappears or the selected
    // backend changes, restore the window rather than leaving it inaccessible.
    property Timer monitor: Timer {
        interval: 1000
        repeat: true
        running: state.enabled && state.minimizedToTray
        onTriggered: state.refreshAvailability()
    }
}
