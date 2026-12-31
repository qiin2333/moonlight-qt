pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "theme"
import "StreamQuality.js" as Quality

NavigableDialog {
    id: dialog
    required property var manager
    required property var preferences
    required property var systemInfo
    property string hostUuid
    property string hostName
    property string error
    property bool testing: false
    property int received: 0
    property int total: 0
    property var measurement: ({})
    readonly property bool measured: !testing && !error && !!measurement.mbps
    readonly property var suggestion: measured ? Quality.recommend(measurement.mbps,
            systemInfo.currentScreenResolution, systemInfo.currentScreenFps, systemInfo.maximumResolution,
            function(w, h, fps) { return preferences.recommendedFixedBitrate(w, h, fps) }) : null
    signal continueRequested(string uuid)

    title: qsTr("Stream quality test")
    width: Math.min(520, parent ? parent.width - 32 : 520)
    closePolicy: Popup.CloseOnEscape

    function summary(value) {
        return Math.round(value.latency) + " ms  ·  " + Math.round(value.mbps) + " Mbps"
    }

    function testHost(uuid, name) {
        if (testing) return
        hostUuid = uuid
        hostName = name
        error = ""
        measurement = ({})
        received = total = 0
        testing = true
        if (!visible) open()
        closeButton.forceActiveFocus(Qt.TabFocusReason)
        if (!manager.startQualityProbe(uuid)) {
            testing = false
            error = "changed"
        }
    }

    function failureText() {
        switch (error) {
        case "busy": return qsTr("End the active stream before testing.")
        case "limited": return qsTr("Wait a few seconds before running another test.")
        case "unpaired": return qsTr("Pair with this PC before testing.")
        case "changed": return qsTr("The connection changed. Test again before applying settings.")
        case "unsupported": return qsTr("This PC does not support the test. Update Foundation Sunshine and try again.")
        default: return qsTr("Could not finish the test. Check the connection and try again.")
        }
    }

    function applyResult() {
        if (!suggestion || !manager.qualityResultCurrent(hostUuid, measurement.token)) {
            error = "changed"
            return
        }
        const choice = suggestion
        preferences.followScreenResolution = false
        preferences.followScreenFps = false
        preferences.streamResolutionScale = false
        preferences.width = choice.width
        preferences.height = choice.height
        preferences.fps = choice.fps
        preferences.applyQualityBitrate(choice.kbps)
        preferences.save()
        close()
        continueRequested(hostUuid)
    }

    onOpened: closeButton.forceActiveFocus(Qt.TabFocusReason)
    onAboutToHide: {
        if (testing) manager.cancelQualityProbe()
        testing = false
    }
    Connections {
        target: dialog.manager
        function onQualityProgress(received, total) {
            if (!dialog.testing) return
            dialog.received = received
            dialog.total = total
        }
        function onQualityFinished(error, measurement) {
            if (!dialog.testing) return
            dialog.error = error
            dialog.measurement = measurement
            dialog.testing = false
            retryButton.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    ColumnLayout {
        width: dialog.availableWidth
        spacing: Theme.spaceMd
        RowLayout {
            Layout.fillWidth: true
            Label {
                text: dialog.hostName
                textFormat: Text.PlainText
                Layout.fillWidth: true
                elide: Text.ElideRight
                color: Theme.text
                font.bold: true
                font.pointSize: Theme.fontRowTitle
            }
            Label {
                visible: dialog.measured
                text: visible ? [qsTr("Poor"), qsTr("Fair"), qsTr("Good"), qsTr("Excellent")][dialog.measurement.grade] : ""
                font.bold: true
                color: dialog.measurement.grade >= 2 ? Theme.accent : Theme.danger
            }
        }
        Label {
            visible: !dialog.measured
            Layout.fillWidth: true
            text: dialog.testing ? (dialog.total ? qsTr("Measuring bandwidth…") : qsTr("Measuring response time…"))
                                 : dialog.failureText()
            color: dialog.error ? Theme.danger : Theme.textDim
            wrapMode: Text.Wrap
        }
        ProgressBar {
            Layout.fillWidth: true
            visible: dialog.testing
            indeterminate: visible && !dialog.total
            value: dialog.total ? dialog.received / dialog.total : 0
        }
        RowLayout {
            visible: dialog.measured
            Layout.fillWidth: true
            spacing: Theme.spaceSm
            Repeater {
                model: [qsTr("Bandwidth"), qsTr("Response"), qsTr("Jitter")]
                Rectangle {
                    id: metricTile
                    required property int index
                    required property string modelData
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    implicitHeight: metric.implicitHeight + Theme.spaceLg * 2
                    color: Theme.ink
                    border.color: Theme.line
                    Column {
                        id: metric
                        width: parent.width - 8
                        anchors.centerIn: parent
                        spacing: Theme.spaceXs
                        Label {
                            width: parent.width
                            text: metricTile.modelData
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignHCenter
                            color: Theme.textDim
                            font.pointSize: Theme.fontCaption
                        }
                        Label {
                            width: parent.width
                            text: dialog.measured ? Number([dialog.measurement.mbps, dialog.measurement.latency,
                                                            dialog.measurement.jitter][metricTile.index]).toFixed(1) : ""
                            color: Theme.accentStrong
                            horizontalAlignment: Text.AlignHCenter
                            font.family: Theme.fontMono
                            font.pointSize: Theme.fontHeroTitle
                            fontSizeMode: Text.Fit
                            minimumPointSize: Theme.fontBody
                        }
                        Label {
                            width: parent.width
                            text: metricTile.index === 0 ? "Mbps" : "ms"
                            horizontalAlignment: Text.AlignHCenter
                            color: Theme.textDim
                            font.family: Theme.fontMono
                        }
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: dialog.measured
            wrapMode: Text.Wrap
            color: Theme.text
            font.bold: true
            text: dialog.suggestion ? qsTr("Recommended: %1 × %2 · %3 FPS · %4 Mbps")
                    .arg(dialog.suggestion.width).arg(dialog.suggestion.height).arg(dialog.suggestion.fps)
                    .arg(dialog.suggestion.kbps / 1000) : qsTr("No stable settings to recommend for this connection.")
        }
        Label {
            Layout.fillWidth: true
            visible: !!dialog.suggestion
            wrapMode: Text.Wrap
            color: Theme.textDim
            text: qsTr("Includes 35% headroom. Applying saves a fixed resolution, frame rate and bitrate and turns off resolution scaling.")
        }
        GridLayout {
            Layout.fillWidth: true
            columns: dialog.availableWidth < 390 ? 1 : 3
            columnSpacing: Theme.spaceSm
            rowSpacing: Theme.spaceSm
            HardButton {
                id: closeButton
                objectName: "qualityClose"
                Layout.fillWidth: true
                text: dialog.testing ? qsTr("Cancel") : qsTr("Close")
                KeyNavigation.right: retryButton.visible ? retryButton : null
                KeyNavigation.down: retryButton.visible ? retryButton : null
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                onClicked: dialog.close()
            }
            HardButton {
                id: retryButton
                objectName: "qualityRetry"
                visible: !dialog.testing
                Layout.fillWidth: true
                text: qsTr("Test again")
                KeyNavigation.right: applyButton.visible ? applyButton : closeButton
                KeyNavigation.down: applyButton.visible ? applyButton : closeButton
                KeyNavigation.up: closeButton
                KeyNavigation.left: closeButton
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                onClicked: dialog.testHost(dialog.hostUuid, dialog.hostName)
            }
            HardButton {
                id: applyButton
                objectName: "qualityApply"
                visible: !!dialog.suggestion
                Layout.fillWidth: true
                primary: true
                text: qsTr("Apply and continue")
                KeyNavigation.up: retryButton
                KeyNavigation.left: retryButton
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                onClicked: dialog.applyResult()
            }
        }
    }
}
