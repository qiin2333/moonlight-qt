import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "theme"

NavigableDialog {
    id: dialog
    required property var manager
    signal ready(int index, string name)
    property string phase: "input"
    property string detail
    property string targetUuid
    property string inputError
    property string lockWarning
    property bool ownsRequest: false
    property bool justSaved: false
    property bool probeOnly: false
    property bool repeatedFailure: false
    readonly property bool editing: phase === "input"
    readonly property bool confirming: phase === "confirm" || phase === "confirmPair"
    readonly property bool busy: ["connecting", "registering", "opening"].includes(phase)
    readonly property bool deciding: confirming || phase === "retryRegistration"
    readonly property bool hasCode: phase === "pin" || phase === "approval"

    function showInput(uuid, link) {
        if (visible) return
        targetUuid = uuid || ""
        justSaved = false
        probeOnly = false
        detail = ""
        inputError = ""
        phase = "input"
        field.text = link || ""
        open()
    }

    function waitForHost(uuid, saved, checkOnly) {
        targetUuid = uuid
        justSaved = saved
        probeOnly = checkOnly === true
        repeatedFailure = false
        phase = "opening"
        if (!visible) open()
        timeout.restart()
        checkHost()
    }

    function checkHost() {
        // Fluent keeps visible true throughout its exit animation. The deadline
        // timer is stopped synchronously when closing, before the next probe.
        if (!visible || !timeout.running || phase !== "opening") return
        const status = manager.remoteOpenStatus(targetUuid)
        repeatedFailure = !status.verified && !status.conflict && (status.failures || 0) >= 3
        if (probeOnly && status.verified) {
            timeout.stop()
            phase = status.direct ? "ready" : "reachable"
        } else if (!probeOnly && status.index >= 0) {
            close()
            ready(status.index, status.name)
        } else if (status.failed || status.index === undefined) {
            phase = status.conflict ? "ports" : "retryOpen"
        }
    }

    function message(state) {
        switch (state) {
        case "input": return qsTr("Paste the invitation link shared by the PC owner.")
        case "ready": return qsTr("Remote connection ready")
        case "reachable": return qsTr("This PC is already reachable at another address.")
        case "empty": return qsTr("The clipboard contains no text.")
        case "invalid": return qsTr("Invalid invitation. Copy the entire link from Sunshine.")
        case "wrongHost": return qsTr("This invitation is for a different PC.")
        case "expired": return qsTr("This invitation has expired. Check the time on both devices and create a new invitation.")
        case "clock": return qsTr("Check the date and time on both devices, then try again.")
        case "unsupported": return qsTr("The remote connection component could not start. Check your installation.")
        case "busy": return qsTr("Another invitation is still being processed. Please try again shortly.")
        case "noPorts":
        case "ports": return qsTr("Could not reserve local ports for the remote connection. Please try again.")
        case "connecting": return qsTr("Connecting to the remote PC…")
        case "confirmPair": return qsTr("Pair with “%1” and enable remote access?").arg(detail)
        case "confirm": return qsTr("Connect to the paired PC “%1”?").arg(detail)
        case "pin": return qsTr("Enter this PIN in Sunshine on the PC and confirm pairing.")
        case "pinWrong": return qsTr("The PIN did not match. Try pairing again.")
        case "approval": return qsTr("Check that this code matches the one in Sunshine, then allow this device on the PC.")
        case "registering": return qsTr("Enabling remote access…")
        case "retryRegistration": return qsTr("Pairing is saved. Retry remote access with this invitation?")
        case "storage": return qsTr("Could not save remote access. Check your credential store and try again.")
        case "rejected": return qsTr("Pairing is saved, but remote access was not enabled. Request a new invitation.")
        case "identity": return qsTr("The PC identity has changed. Verify it with the owner before removing the saved PC and pairing again.")
        case "opening": return probeOnly ? qsTr("Checking the remote connection…")
                                         : justSaved ? qsTr("Remote access enabled. Opening the app list…") : qsTr("Connecting to the remote PC…")
        case "retryOpen": return justSaved ? qsTr("Remote access is saved. Check both networks and try again. No new invitation is needed.")
                                           : qsTr("Check that the PC is on and both devices are connected, then try again.") +
                                             (repeatedFailure ? "\n" + qsTranslate("DirectConnectionDialog", "Check that Sunshine still allows remote access for this device.") : "")
        default: return qsTr("Could not reach this PC. Check the connection and request a new invitation.")
        }
    }

    function submit() {
        if (editing) {
            lockWarning = ""
            const error = manager.startInvitation(field.text, targetUuid)
            field.clear()
            if (error) {
                inputError = message(error)
                field.forceActiveFocus()
                return
            }
            inputError = ""
            ownsRequest = true
            phase = "connecting"
        } else if (deciding) {
            phase = phase === "retryRegistration" ? "registering" : "connecting"
            manager.respondToInvitation(true)
        } else if (phase === "retryOpen" || phase === "ports") {
            manager.retryDirectConnection(targetUuid)
            waitForHost(targetUuid, justSaved, probeOnly)
        } else if (!ownsRequest) {
            phase = "input"
        }
    }

    Connections {
        target: dialog.manager
        function onInvitationChanged(step, value) {
            if (!dialog.visible || !dialog.ownsRequest) return
            if (step === "lockWarning") {
                dialog.lockWarning = value
                return
            }
            dialog.detail = value
            if (step === "saved") {
                dialog.ownsRequest = false
                dialog.waitForHost(value, true, !!dialog.lockWarning)
            } else {
                dialog.phase = step
                if (!dialog.deciding && !dialog.hasCode && !dialog.busy)
                    dialog.ownsRequest = false
            }
        }
    }
    Timer {
        interval: 200
        running: dialog.visible && dialog.phase === "opening"
        repeat: true
        onTriggered: dialog.checkHost()
    }
    Timer {
        id: timeout
        interval: 65000
        onTriggered: if (dialog.phase === "opening") dialog.phase = "retryOpen"
    }

    title: probeOnly || justSaved || phase === "opening" || phase === "retryOpen" || phase === "ports"
           ? qsTr("Remote connection") : qsTr("Remote invitation")
    width: Math.min(460, parent ? parent.width - 32 : 460)
    closePolicy: Popup.CloseOnEscape
    function focusAction() {
        if (!visible) return
        const item = editing ? field : submitButton.visible ? submitButton : cancelButton
        item.forceActiveFocus(Qt.TabFocusReason)
    }
    onOpened: focusAction()
    onPhaseChanged: if (opened) Qt.callLater(focusAction)
    onAboutToHide: {
        timeout.stop()
        if (ownsRequest) manager.respondToInvitation(false)
        ownsRequest = false
        lockWarning = ""
        field.clear()
        detail = ""
    }

    ColumnLayout {
        width: dialog.availableWidth
        spacing: Theme.spaceLg
        Label {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            text: dialog.message(dialog.phase)
            color: Theme.text
            font.family: Theme.fontSans
            font.pointSize: Theme.fontRowTitle
        }
        Label {
            visible: !!dialog.lockWarning
            Layout.fillWidth: true
            text: dialog.lockWarning
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.danger
        }
        Label {
            visible: dialog.editing
            text: qsTr("Invitation link")
            font.bold: true
            color: Theme.textDim
            Layout.bottomMargin: -Theme.spaceSm
        }
        RowLayout {
            visible: dialog.editing
            Layout.fillWidth: true
            spacing: Theme.spaceSm
            TextField {
                id: field
                objectName: "invitationField"
                Layout.fillWidth: true
                Layout.minimumWidth: 60
                placeholderText: "moonlight://…"
                placeholderTextColor: Theme.textFaint
                Accessible.name: qsTr("Invitation link")
                echoMode: TextInput.Password
                passwordMaskDelay: 0
                inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                maximumLength: 5601
                color: Theme.text
                font.family: Theme.fontMono
                background: Rectangle {
                    implicitHeight: 34
                    color: Theme.ink
                    border.color: field.activeFocus ? Theme.accent : Theme.lineStrong
                    border.width: field.activeFocus ? 2 : 1
                }
                onTextEdited: dialog.inputError = ""
                onAccepted: dialog.submit()
                KeyNavigation.priority: KeyNavigation.BeforeItem
                KeyNavigation.down: submitButton
                KeyNavigation.right: pasteButton
            }
            HardButton {
                id: pasteButton
                objectName: "pasteButton"
                text: qsTr("Paste")
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.left: field
                KeyNavigation.down: submitButton
                onClicked: {
                    field.clear()
                    field.paste()
                    dialog.inputError = field.text.trim() ? "" : dialog.message("empty")
                    if (dialog.inputError) field.forceActiveFocus()
                    else submitButton.forceActiveFocus(Qt.TabFocusReason)
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: dialog.editing
            text: dialog.inputError || qsTr("In Sunshine, open Remote Connection and copy the invitation link. Only use a link from a PC you trust.")
            wrapMode: Text.Wrap
            font.pointSize: Theme.fontBody
            color: dialog.inputError ? Theme.danger : Theme.textDim
        }
        Label {
            visible: dialog.hasCode
            Layout.alignment: Qt.AlignHCenter
            text: visible ? dialog.detail : ""
            textFormat: Text.PlainText
            font.family: Theme.fontMono
            font.pointSize: Theme.fontHeroTitle
            font.letterSpacing: 4
            font.bold: true
            color: Theme.accent
        }
        ProgressBar {
            Layout.fillWidth: true
            visible: dialog.busy
            indeterminate: visible
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm
            PartnershipCard {
                id: contact
                compact: true
                visible: dialog.editing && dialog.availableWidth >= implicitWidth + cancelButton.implicitWidth +
                         submitButton.implicitWidth + Theme.spaceSm * 3
                nextAction: cancelButton
                aboveAction: field
            }
            Item { Layout.fillWidth: true }
            HardButton {
                id: cancelButton
                objectName: "cancelButton"
                text: dialog.ownsRequest || dialog.editing || dialog.phase === "opening" ? qsTr("Cancel") : qsTr("Close")
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.right: submitButton.visible ? submitButton : null
                KeyNavigation.left: contact.visible ? contact.actionButton : null
                KeyNavigation.up: dialog.editing ? field : null
                onClicked: dialog.close()
            }
            HardButton {
                id: submitButton
                objectName: "invitationAction"
                visible: !dialog.busy && !dialog.hasCode && !["identity", "ready", "reachable"].includes(dialog.phase)
                text: dialog.editing || dialog.confirming ? qsTr("Connect") :
                      dialog.phase === "retryRegistration" || dialog.phase === "retryOpen" || dialog.phase === "ports"
                      ? qsTr("Retry") : qsTr("New invitation")
                primary: true
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.left: cancelButton
                KeyNavigation.up: dialog.editing ? field : null
                onClicked: dialog.submit()
            }
        }
    }
}
