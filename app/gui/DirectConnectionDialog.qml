import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "theme"

NavigableDialog {
    id: dialog
    required property var manager
    signal invite(string uuid)
    property string hostUuid
    property var info: ({})
    property string actionNote
    property string actionError
    property Item enrollAction
    property Item retryAction
    property Item disableAction
    readonly property string phase: info.state || ""
    readonly property bool natHint: (info.failures || 0) >= 3
    readonly property string natHintText: qsTr("Both devices may be behind strict NATs, which can prevent a direct connection.")

    function refresh() {
        info = manager.directConnectionStatus(hostUuid)
        if (removeConfirmation.visible && !removeConfirmation.matchesHost())
            removeConfirmation.close()
        if (!info.state) close()
    }

    function showHost(uuid) {
        hostUuid = uuid
        actionError = ""
        actionNote = ""
        refresh()
        if (info.state) open()
    }

    function closeButton() {
        return standardButton(DialogButtonBox.Close)
    }

    function visibleActions() {
        var actions = []
        if (enrollAction && enrollAction.visible)
            actions.push(enrollAction)
        if (retryAction && retryAction.visible)
            actions.push(retryAction)
        if (disableAction && disableAction.visible)
            actions.push(disableAction)
        return actions
    }

    function actionAbove(action) {
        var actions = visibleActions()
        var index = actions.indexOf(action)
        return index > 0 ? actions[index - 1] : closeButton()
    }

    function actionBelow(action) {
        var actions = visibleActions()
        var index = actions.indexOf(action)
        return index >= 0 && index + 1 < actions.length ? actions[index + 1] : closeButton()
    }

    function updateDirectionalNavigation() {
        var close = closeButton()
        var actions = visibleActions()
        if (close)
            close.KeyNavigation.down = actions.length > 0 ? actions[0] : null
    }

    function disableForHost(uuid, generation) {
        actionNote = ""
        actionError = manager.disableDirectConnection(uuid, generation)
                ? "" : qsTr("Could not save this change. Check the host connection and your credential store, then try again.")
        if (!actionError)
            actionNote = qsTr("Remote connection removed. Any active stream will continue until it ends.")
        refresh()
    }

    function natSuffix() {
        return natHint ? "\n" + qsTr("Check that Sunshine still allows remote access for this device.") + "\n" + natHintText : ""
    }

    function statusText() {
        switch (phase) {
        case "disabled": return qsTr("Use a remote invitation from Sunshine to enable access on this device.")
        case "revoked": return qsTr("Remote access was revoked on the PC. Request a new invitation to reconnect.")
        case "discoveryError": return qsTr("Could not refresh the host's remote connection information. The existing authorization is still kept. Try again on the same network.")
        case "lan": return qsTr("Authorized. Using the local network now. Moonlight will try a direct connection when other addresses are unreachable.")
        case "ready": return qsTr("Authorized. The PC is reachable at another address, so the remote direct connection is on standby.")
        case "direct": return qsTr("Connected through the remote direct connection.")
        case "searching": return qsTr("Checking the host addresses and trying a remote direct connection.") + natSuffix()
        case "portConflict": return qsTr("Could not reserve local ports for the remote connection. Please try again.")
        case "retrying": return qsTr("The PC is unreachable. Moonlight will retry automatically. Check that Sunshine is running, or retry now.") + natSuffix()
        default: return ""
        }
    }

    title: qsTr("Remote direct connection")
    width: Math.min(480, parent ? parent.width - 32 : 480)
    standardButtons: DialogButtonBox.Close
    onOpened: {
        updateDirectionalNavigation()
        const first = enrollAction.visible ? enrollAction : retryAction.visible ? retryAction : closeButton()
        first.forceActiveFocus(Qt.TabFocusReason)
    }
    onInfoChanged: updateDirectionalNavigation()
    onEnrollActionChanged: updateDirectionalNavigation()
    onRetryActionChanged: updateDirectionalNavigation()
    onDisableActionChanged: updateDirectionalNavigation()
    onAboutToHide: removeConfirmation.close()

    NavigableMessageDialog {
        id: removeConfirmation
        objectName: "removeConfirmation"
        property string targetUuid
        property string generation
        property string targetName

        function matchesHost() {
            return dialog.opened && dialog.info.canDisable && targetUuid === dialog.hostUuid &&
                   generation === dialog.info.generation
        }

        function show() {
            if (!dialog.opened || !dialog.info.canDisable || visible) return
            targetUuid = dialog.hostUuid
            generation = dialog.info.generation
            targetName = dialog.info.name || ""
            open()
        }

        title: qsTr("Remove remote connection")
        imageSrc: "qrc:/res/baseline-help_outline-24px.svg"
        textFormat: Text.PlainText
        text: qsTr("Remove the saved credentials for %1 from this device? LAN pairing and authorization on the PC will remain. You will need a new invitation to reconnect remotely.").arg(targetName)
        standardButtons: DialogButtonBox.Ok | DialogButtonBox.Cancel
        onAccepted: {
            if (!matchesHost()) return
            dialog.refresh()
            if (matchesHost()) dialog.disableForHost(targetUuid, generation)
        }
        onClosed: {
            if (dialog.opened)
                (dialog.disableAction.visible ? dialog.disableAction : dialog.closeButton()).forceActiveFocus(Qt.TabFocusReason)
        }
    }

    Timer {
        interval: 1500
        running: dialog.visible
        repeat: true
        onTriggered: dialog.refresh()
    }

    ColumnLayout {
        width: dialog.availableWidth
        spacing: Theme.spaceMd

        Label {
            Layout.fillWidth: true
            text: dialog.info.name || ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.bold: true
            color: Theme.text
        }
        Label {
            Layout.fillWidth: true
            text: dialog.actionNote || dialog.statusText()
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.text
        }
        Label {
            Layout.fillWidth: true
            visible: dialog.actionError.length > 0
            text: dialog.actionError
            wrapMode: Text.Wrap
            color: Theme.text
        }
        HardButton {
            objectName: "enrollButton"
            Component.onCompleted: dialog.enrollAction = this
            visible: dialog.phase === "disabled" || dialog.phase === "revoked" || dialog.phase === "discoveryError"
            text: qsTr("Use invitation link")
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            KeyNavigation.up: dialog.actionAbove(dialog.enrollAction)
            KeyNavigation.down: dialog.actionBelow(dialog.enrollAction)
            onClicked: {
                dialog.close()
                dialog.invite(dialog.hostUuid)
            }
        }
        HardButton {
            objectName: "retryButton"
            Component.onCompleted: dialog.retryAction = this
            visible: dialog.phase === "retrying" || dialog.phase === "portConflict" || dialog.phase === "discoveryError"
            text: dialog.phase === "discoveryError" ? qsTr("Retry discovery") : qsTr("Retry connection")
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            KeyNavigation.up: dialog.actionAbove(dialog.retryAction)
            KeyNavigation.down: dialog.actionBelow(dialog.retryAction)
            onClicked: {
                dialog.manager.retryDirectConnection(dialog.hostUuid)
                dialog.refresh()
            }
        }
        HardButton {
            objectName: "disableButton"
            Component.onCompleted: dialog.disableAction = this
            visible: !!dialog.info.canDisable
            text: qsTr("Remove remote connection")
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            KeyNavigation.up: dialog.actionAbove(dialog.disableAction)
            KeyNavigation.down: dialog.actionBelow(dialog.disableAction)
            onClicked: removeConfirmation.show()
        }
    }
}
