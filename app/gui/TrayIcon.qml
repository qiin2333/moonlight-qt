import QtQuick 2.9
import Qt.labs.platform 1.1 as Platform

// Loaded on demand so embedded platforms need not have Qt.labs.platform.
Platform.SystemTrayIcon {
    id: tray
    property var restoreWindow
    property var exitMoonlight

    visible: false
    tooltip: Qt.application.displayName
    icon.source: "qrc:/res/moonlight.svg"

    onActivated: function(reason) {
        // Some Linux tray hosts expose only Trigger, not DoubleClick.
        if (reason === Platform.SystemTrayIcon.DoubleClick || reason === Platform.SystemTrayIcon.Trigger) {
            tray.restoreWindow()
        }
    }

    menu: Platform.Menu {
        Platform.MenuItem {
            text: qsTranslate("main", "Show Moonlight")
            onTriggered: tray.restoreWindow()
        }
        Platform.MenuSeparator {}
        Platform.MenuItem {
            text: qsTranslate("main", "Exit Moonlight")
            onTriggered: tray.exitMoonlight()
        }
    }
}
