pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "theme"

NavigableDialog {
    id: dialog
    property var controller: null
    property var continuation: null
    property bool editing: false
    property bool removing: false
    property bool help: false
    property string error: ""
    readonly property bool launching: continuation !== null
    readonly property bool busy: !!controller && controller.busy
    readonly property bool setting: !launching && !removing
    signal saved(string message)

    parent: Overlay.overlay
    // Fluent's default negative insets otherwise add a second outer gutter.
    topInset: 0
    bottomInset: 0
    leftInset: 0
    rightInset: 0
    topPadding: Theme.spaceMd
    bottomPadding: Theme.spaceLg
    width: parent ? Math.min(460, parent.width - 24) : 460
    closePolicy: busy || help ? Popup.NoAutoClose : Popup.CloseOnEscape

    function manage(lock) {
        if (!lock || visible) return
        controller = lock
        editing = lock.locked()
        open()
    }

    function request(lock, proceed) {
        if (!lock || visible) return
        if (!lock.locked()) {
            proceed()
            return
        }
        controller = lock
        continuation = proceed
        open()
    }

    function focusFirst() {
        if (launching || editing) current.forceActiveFocus()
        else password.forceActiveFocus()
    }

    function showHelp(show) {
        current.revealed = password.revealed = confirm.revealed = false
        help = show
        if (show) {
            helpPage.ScrollBar.vertical.position = 0
            back.forceActiveFocus()
        } else focusFirst()
    }

    function submit() {
        if (busy || help || !opened || !controller) return
        if (current.visible && !current.text.length) {
            current.forceActiveFocus()
            return
        }
        if (setting && !password.text.length) {
            password.forceActiveFocus()
            return
        }
        if (setting && password.text !== confirm.text) {
            error = qsTr("Passwords do not match.")
            confirm.selectAll()
            confirm.forceActiveFocus()
            return
        }
        error = ""
        if (launching) controller.unlock(current.text)
        else if (removing) controller.disable(current.text)
        else controller.updatePassword(current.text, password.text)
    }

    onAboutToShow: focusFirst()
    onOpened: focusFirst()
    onClosed: {
        const proceed = result === Dialog.Accepted ? continuation : null
        continuation = null
        controller = null
        help = editing = removing = false
        current.clear()
        password.clear()
        confirm.clear()
        current.revealed = password.revealed = confirm.revealed = false
        error = ""
        if (proceed) proceed()
    }

    Connections {
        target: dialog.controller
        function onFinished(error) {
            if (!dialog.opened) return
            if (!error) {
                if (!dialog.launching)
                    dialog.saved(dialog.removing ? qsTr("Stream lock disabled.")
                                 : dialog.editing ? qsTr("Password changed.") : qsTr("Stream lock enabled."))
                dialog.accept()
                return
            }
            if (error === "incorrect") {
                dialog.error = qsTr("Incorrect password. Try again.")
                current.selectAll()
            } else {
                dialog.error = error === "changed" ? qsTr("The lock changed. Reopen this dialog.")
                                                   : qsTr("Could not access the local stream lock.")
            }
            dialog.focusFirst()
        }
    }

    component IconAction: ToolButton {
        id: action
        readonly property Item __focusFrameTarget: null
        hoverEnabled: true
        Keys.onReturnPressed: clicked()
        Keys.onEnterPressed: clicked()
        icon.color: hovered || visualFocus ? Theme.accent : Theme.textDim
        background: Rectangle {
            color: action.hovered || action.down ? Theme.accentSoft : "transparent"
            border.color: Theme.accent
            border.width: action.visualFocus ? 2 : 0
        }
    }

    component PasswordField: HardTextField {
        id: field
        property bool revealed: false
        property Item above
        property Item below
        KeyNavigation.up: above
        KeyNavigation.down: below
        // Let the text cursor move first, then leave the field at its edge.
        KeyNavigation.right: reveal
        Layout.fillWidth: true
        Layout.preferredHeight: 42
        maximumLength: 128
        passwordMaskDelay: 0
        rightPadding: 46
        echoMode: revealed ? TextInput.Normal : TextInput.Password
        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
        Accessible.name: placeholderText
        onTextEdited: dialog.error = ""
        IconAction {
            id: reveal
            KeyNavigation.left: field
            KeyNavigation.up: field.above
            KeyNavigation.down: field.below
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: 42
            height: 38
            icon.source: field.revealed ? "qrc:/res/stream-hide.svg" : "qrc:/res/stream-show.svg"
            icon.width: 20
            icon.height: 20
            Accessible.name: field.revealed ? qsTr("Hide password") : qsTr("Show password")
            ToolTip.text: Accessible.name
            ToolTip.visible: hovered
            onClicked: field.revealed = !field.revealed
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.spaceMd
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            IconAction {
                id: back
                visible: dialog.help
                Layout.preferredWidth: 36
                Layout.preferredHeight: 36
                icon.source: "qrc:/res/fluent/tb-back.svg"
                Accessible.name: qsTr("Back")
                Keys.onDownPressed: helpPage.ScrollBar.vertical.increase()
                Keys.onUpPressed: helpPage.ScrollBar.vertical.decrease()
                onClicked: dialog.showHelp(false)
                Keys.onEscapePressed: dialog.showHelp(false)
            }
            Label {
                Layout.fillWidth: true
                text: dialog.help ? qsTr("About stream lock")
                    : dialog.launching ? qsTr("Unlock stream")
                    : dialog.removing ? qsTr("Disable stream lock")
                    : dialog.editing ? qsTr("Change stream password") : qsTr("Add stream lock")
                font.family: Theme.fontSans
                font.pointSize: Theme.fontCardTitle
                font.bold: true
                color: Theme.text
                elide: Text.ElideRight
            }
            IconAction {
                id: info
                KeyNavigation.down: current.visible ? current : password
                visible: !dialog.help
                Layout.preferredWidth: 40
                Layout.preferredHeight: 40
                enabled: !dialog.busy
                icon.source: "qrc:/res/baseline-help_outline-24px.svg"
                icon.width: 22
                icon.height: 22
                Accessible.name: qsTr("About stream lock")
                onClicked: dialog.showHelp(true)
            }
        }

        // Keep the form laid out under the help page so switching pages
        // never resizes the dialog or discards partially entered passwords.
        Item {
            Layout.fillWidth: true
            implicitHeight: Math.min(form.implicitHeight, Math.max(140, (dialog.parent ? dialog.parent.height : 540) - 124))
            ScrollView {
                id: editPage
                anchors.fill: parent
                visible: !dialog.help
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    id: form
                    width: editPage.availableWidth
                    enabled: !dialog.busy
                    spacing: Theme.spaceMd
                    Label {
                        Layout.fillWidth: true
                        text: dialog.controller ? dialog.controller.hostName : ""
                        textFormat: Text.PlainText
                        color: Theme.accent
                        font.family: Theme.fontSans
                        elide: Text.ElideMiddle
                    }
                    PasswordField {
                        id: current
                        above: info
                        below: dialog.setting ? password : submitButton
                        visible: dialog.launching || dialog.editing
                        placeholderText: dialog.launching ? qsTr("Stream password") : qsTr("Current password")
                        onAccepted: dialog.setting ? password.forceActiveFocus() : dialog.submit()
                    }
                    PasswordField {
                        id: password
                        above: dialog.editing ? current : info
                        below: confirm
                        visible: dialog.setting
                        placeholderText: dialog.editing ? qsTr("New password") : qsTr("Stream password")
                        onAccepted: confirm.forceActiveFocus()
                    }
                    PasswordField {
                        id: confirm
                        above: password
                        below: submitButton
                        visible: dialog.setting
                        placeholderText: qsTr("Confirm password")
                        onAccepted: dialog.submit()
                    }
                    Label {
                        Layout.fillWidth: true
                        text: dialog.error || (dialog.removing ? qsTr("Streaming will no longer require a password on this device.")
                              : qsTr("Only applies to this PC on this device."))
                        color: dialog.error ? Theme.danger : Theme.textDim
                        wrapMode: Text.Wrap
                        font.family: Theme.fontSans
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        CompactButton {
                            id: disableButton
                            KeyNavigation.up: confirm
                            KeyNavigation.right: cancelButton
                            visible: dialog.editing && !dialog.removing
                            text: qsTr("Disable lock")
                            destructive: true
                            onClicked: {
                                dialog.removing = true
                                dialog.error = ""
                                password.clear()
                                confirm.clear()
                                current.revealed = false
                                current.forceActiveFocus()
                            }
                        }
                        Item { Layout.fillWidth: true }
                        CompactButton {
                            id: cancelButton
                            KeyNavigation.up: dialog.setting ? confirm : current
                            KeyNavigation.left: disableButton.visible ? disableButton : null
                            KeyNavigation.right: submitButton
                            text: qsTr("Cancel")
                            onClicked: dialog.reject()
                        }
                        HardButton {
                            id: submitButton
                            KeyNavigation.left: cancelButton
                            KeyNavigation.up: dialog.setting ? confirm : current
                            primary: true
                            text: dialog.busy ? qsTr("Please wait…") : dialog.launching ? qsTr("Unlock")
                                  : dialog.removing ? qsTr("Disable") : dialog.editing ? qsTr("Save") : qsTr("Add")
                            onClicked: dialog.submit()
                            Keys.onReturnPressed: dialog.submit()
                        }
                    }
                    Item { implicitHeight: 4 }
                }
            }
            ScrollView {
                id: helpPage
                visible: dialog.help
                anchors.fill: parent
                contentWidth: availableWidth
                clip: true
                Keys.onEscapePressed: dialog.showHelp(false)
                Column {
                    width: helpPage.availableWidth - Theme.spaceMd
                    spacing: Theme.spaceLg
                    HelpSection {
                        heading: qsTr("When is a password required?")
                        body: qsTr("Starting or resuming a stream requires the password. Automatic reconnections do not.")
                    }
                    HelpSection {
                        heading: qsTr("What does it protect?")
                        body: qsTr("Only streams to this PC from this client. You can still browse apps. Other devices are unaffected.")
                    }
                    HelpSection {
                        heading: qsTr("Forgot your password?")
                        body: qsTr("Unpair this device on the host. Then pair again using a PIN in Moonlight. Deleting the PC here does not reset the password.")
                    }
                }
            }
        }
    }

    component HelpSection: Column {
        id: section
        required property string heading
        required property string body
        width: parent.width
        spacing: Theme.spaceXs
        Label {
            width: parent.width
            color: Theme.accent
            font.family: Theme.fontSans
            font.pointSize: Theme.fontRowTitle
            font.bold: true
            text: section.heading
            wrapMode: Text.Wrap
        }
        Label {
            width: parent.width
            color: Theme.text
            font.family: Theme.fontSans
            font.pointSize: Theme.fontBody
            lineHeight: 1.2
            text: section.body
            wrapMode: Text.Wrap
        }
    }
}
