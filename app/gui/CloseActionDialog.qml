import QtQuick 2.9
import QtQuick.Controls
import QtQuick.Layouts

import "theme"

NavigableDialog {
    id: dialog

    signal minimizeRequested(bool remember, Item previousFocus)
    signal exitRequested(bool remember)
    signal cancelRequested(Item previousFocus)

    property Item previousFocus: null
    property string selectedAction: ""
    property bool rememberSelection: false

    property Item lastFocusedAction: cancelCloseButton

    title: qsTranslate("main", "Close Moonlight")
    closePolicy: Popup.CloseOnEscape
    width: Math.min(520, Overlay.overlay.width - Theme.spaceLg * 2)

    function focusAction(button) {
        lastFocusedAction = button
        button.forceActiveFocus(Qt.TabFocusReason)
    }

    function openWithFocus(item) {
        previousFocus = item
        selectedAction = ""
        rememberSelection = false
        open()
    }

    // Wait for the popup to finish closing before its inherited focus reset
    // and the requested window action can run.
    onClosed: {
        var item = previousFocus
        previousFocus = null
        if (selectedAction === "minimize") {
            minimizeRequested(rememberSelection, item)
        }
        else if (selectedAction === "exit") {
            exitRequested(rememberSelection)
        }
        else {
            cancelRequested(item)
        }
        selectedAction = ""
    }

    onOpened: {
        rememberCloseAction.checked = false
        focusAction(cancelCloseButton)
    }

    ColumnLayout {
        width: parent ? parent.width : 0
        spacing: Theme.spaceMd

        Text {
            Layout.fillWidth: true
            color: Theme.text
            font.family: Theme.fontSans
            font.pointSize: Theme.fontRowTitle
            wrapMode: Text.Wrap
            text: qsTranslate("main", "Do you want to minimize Moonlight to the system tray or exit the application?")
        }
        HardCheckBox {
            id: rememberCloseAction
            objectName: "rememberCloseAction"
            Layout.fillWidth: true
            text: qsTranslate("main", "Remember my choice")

            Keys.onReturnPressed: commitPointerToggle()
            Keys.onEnterPressed: commitPointerToggle()
            Keys.onDownPressed: dialog.focusAction(dialog.lastFocusedAction)
        }
    }

    footer: DialogButtonBox {
        padding: Theme.spaceXl
        topPadding: Theme.spaceMd
        spacing: Theme.spaceSm
        alignment: Qt.AlignRight
        background: Item {}

        HardButton {
            id: cancelCloseButton
            objectName: "cancelCloseButton"
            text: qsTranslate("main", "Cancel")
            onActiveFocusChanged: if (activeFocus) dialog.lastFocusedAction = cancelCloseButton
            Keys.onLeftPressed: dialog.focusAction(exitCloseButton)
            Keys.onRightPressed: dialog.focusAction(minimizeCloseButton)
            Keys.onUpPressed: rememberCloseAction.forceActiveFocus(Qt.TabFocusReason)
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            onClicked: dialog.close()
        }
        HardButton {
            id: minimizeCloseButton
            objectName: "minimizeCloseButton"
            text: qsTranslate("main", "Minimize to tray")
            onActiveFocusChanged: if (activeFocus) dialog.lastFocusedAction = minimizeCloseButton
            Keys.onLeftPressed: dialog.focusAction(cancelCloseButton)
            Keys.onRightPressed: dialog.focusAction(exitCloseButton)
            Keys.onUpPressed: rememberCloseAction.forceActiveFocus(Qt.TabFocusReason)
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            onClicked: {
                dialog.selectedAction = "minimize"
                dialog.rememberSelection = rememberCloseAction.checked
                dialog.close()
            }
        }
        HardButton {
            id: exitCloseButton
            objectName: "exitCloseButton"
            text: qsTranslate("main", "Exit")
            onActiveFocusChanged: if (activeFocus) dialog.lastFocusedAction = exitCloseButton
            Keys.onLeftPressed: dialog.focusAction(minimizeCloseButton)
            Keys.onRightPressed: dialog.focusAction(cancelCloseButton)
            Keys.onUpPressed: rememberCloseAction.forceActiveFocus(Qt.TabFocusReason)
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            onClicked: {
                dialog.selectedAction = "exit"
                dialog.rememberSelection = rememberCloseAction.checked
                dialog.close()
            }
        }
    }
}
