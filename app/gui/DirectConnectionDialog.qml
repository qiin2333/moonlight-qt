import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "theme"

NavigableDialog {
    id: dialog
    required property var manager
    property string hostUuid
    property var info: ({})
    property string actionNote
    property string actionError
    property Item enrollAction
    property Item retryAction
    property Item disableAction
    readonly property string phase: info.state || ""
    readonly property string approvalCode: info.code || ""
    // 连续几次都打不通时，多半是两端 NAT 都不给面子；直连没有中继兜底，
    // 这句话得说出来，否则用户只会反复点「重试」。
    readonly property bool natHint: (info.failures || 0) >= 3
    readonly property string natHintText: qsTr("Both devices may be behind strict NATs, which can prevent a direct connection.")

    function refresh() {
        info = manager.directConnectionStatus(hostUuid)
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

    function setEnabledForHost(enabled) {
        const wasAuthorized = info.canDisable && phase !== "pending" && phase !== "credentialError"
        actionNote = ""
        actionError = manager.setDirectConnectionEnabled(hostUuid, enabled)
                ? "" : qsTr("Could not save this change. Check the host connection and your credential store, then try again.")
        if (!enabled && wasAuthorized && !actionError)
            actionNote = qsTr("Disabled on this device. An active stream keeps its connection until it ends. To revoke this device's access on the host, remove its authorization in Sunshine.")
        refresh()
    }

    function natSuffix() {
        return natHint ? "\n" + natHintText : ""
    }

    function statusText() {
        switch (phase) {
        case "needsLan": return qsTr("Connect to the same network as this PC to enable remote direct connections.")
        case "disabled": return qsTr("Remote direct connections are off. Enable remote access in Sunshine on this PC, then request access here.")
        case "credentialError": return qsTr("Could not save this change. Check the host connection and your credential store, then try again.")
        case "discoveryError": return qsTr("Could not refresh the host's remote connection information. The existing authorization is still kept. Try again on the same network.")
        case "pending": return approvalCode
                    ? qsTr("Confirm this code in Sunshine on %1.").arg(info.name)
                    : qsTr("Waiting for Sunshine. Keep both devices on the same network.")
        case "rejected": return qsTr("Sunshine declined the request. Check that this device is paired and on the same network, then request access again.")
        case "unavailable": return qsTr("The host does not offer remote access. Enable remote access in a compatible Sunshine version, then try again.")
        case "expired": return qsTr("Authorization timed out. Check that remote access is enabled in Sunshine and try again on the same network.")
        case "lan": return qsTr("Authorized. Using the local network now. Moonlight will try a direct connection when other addresses are unreachable.")
        case "ready": return qsTr("Authorized. The PC is reachable at another address, so the remote direct connection is on standby.")
        case "pinned": return qsTr("Authorized. Select Automatic in the connection IP menu to allow remote direct connections.")
        case "direct": return qsTr("Connected through the remote direct connection.")
        case "searching": return qsTr("Checking the host addresses and trying a remote direct connection.") + natSuffix()
        case "portConflict": return qsTr("Another PC is using the same direct connection ports. End its stream and disable remote direct connections in its PC menu, then retry here.")
        case "retrying": return qsTr("The PC is unreachable. Moonlight will retry automatically. Check that Sunshine is running, or retry now.") + natSuffix()
        default: return ""
        }
    }

    title: qsTr("Remote direct connection")
    width: Math.min(480, parent ? parent.width - 32 : 480)
    standardButtons: DialogButtonBox.Close
    onOpened: {
        updateDirectionalNavigation()
        closeButton().forceActiveFocus(Qt.TabFocusReason)
    }
    onInfoChanged: updateDirectionalNavigation()
    onEnrollActionChanged: updateDirectionalNavigation()
    onRetryActionChanged: updateDirectionalNavigation()
    onDisableActionChanged: updateDirectionalNavigation()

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
            visible: dialog.approvalCode.length > 0
            text: dialog.approvalCode
            font.pointSize: Theme.fontRowTitle
            font.bold: true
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
            visible: !!dialog.info.canEnroll
            text: dialog.phase === "expired" || dialog.phase === "credentialError" ? qsTr("Retry authorization") : qsTr("Request access")
            KeyNavigation.up: dialog.actionAbove(dialog.enrollAction)
            KeyNavigation.down: dialog.actionBelow(dialog.enrollAction)
            onClicked: dialog.setEnabledForHost(true)
        }
        HardButton {
            objectName: "retryButton"
            Component.onCompleted: dialog.retryAction = this
            visible: dialog.phase === "retrying" || dialog.phase === "portConflict" || dialog.phase === "discoveryError"
            text: dialog.phase === "discoveryError" ? qsTr("Retry discovery") : qsTr("Retry connection")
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
            text: dialog.phase === "pending" || dialog.phase === "credentialError" ? qsTr("Cancel request") : qsTr("Disable remote direct connection")
            KeyNavigation.up: dialog.actionAbove(dialog.disableAction)
            KeyNavigation.down: dialog.actionBelow(dialog.disableAction)
            onClicked: dialog.setEnabledForHost(false)
        }
    }
}
