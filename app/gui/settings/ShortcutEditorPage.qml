pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window
import QtQuick.Controls
import "."
import "../theme"
import ShortcutBindings 1.0

FocusScope {
    id: page

    signal backRequested()

    objectName: qsTr("Edit shortcut")
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0

    property var actionId
    property string actionTitle
    property string currentText
    property string defaultText
    property bool clearable
    property bool recording: false
    property string liveText
    property bool choosing: false
    property int modifiers: 0
    property string candidate
    property string candidateLabel
    property var preview: null
    property string errorText

    readonly property bool hasConflict: !!preview && !!preview.conflict
    readonly property bool canSwap: hasConflict && preview.canSwap
    readonly property bool canReplace: hasConflict && preview.canReplace
    readonly property bool canApply: !recording && !!preview && !preview.error && preview.changed

    function openEditor(action, title) {
        stopCapture()
        actionId = action
        actionTitle = title
        currentText = ShortcutBindings.text(action) || qsTr("Disabled")
        defaultText = ShortcutBindings.defaultText(action) || qsTr("Disabled")
        clearable = ShortcutBindings.canClear(action)
        choosing = false
        modifiers = 0
        mainKey.currentIndex = -1
        candidate = ""
        candidateLabel = ""
        preview = null
        errorText = ""
        scroll.scrollByPixels(-scroll.contentY)
        Qt.callLater(page.focusDefault)
    }

    function focusDefault() {
        if (visible && !recording)
            recordButton.forceActiveFocus(Qt.TabFocusReason)
    }

    function stopCapture() {
        if (!recording)
            return
        recording = false
        if (ShortcutBindings)
            ShortcutBindings.endCapture()
    }

    function toggleCapture() {
        if (recording) {
            stopCapture()
            focusDefault()
            return
        }
        // Keep activation keys away from the buttons while C++ owns input.
        choosing = false
        liveText = ""
        previewBox.forceActiveFocus()
        if (previewBox.activeFocus) {
            recording = true
            ShortcutBindings.beginCapture()
        }
    }

    function updateChoice() {
        if (mainKey.currentIndex < 0) {
            preview = null
            errorText = ""
            return
        }
        const key = ShortcutBindings.compose(mainKey.currentText, modifiers)
        selectCandidate(key.value, key.label)
    }

    function selectCandidate(value, label) {
        candidate = value
        candidateLabel = label
        preview = ShortcutBindings.preview(actionId, value)
        errorText = preview.error
    }

    function leave() {
        stopCapture()
        backRequested()
    }

    function commit(mode) {
        if (!canApply || (mode === "save" && hasConflict)
                || (mode === "swap" && !canSwap) || (mode === "replace" && !canReplace))
            return
        errorText = ShortcutBindings.apply(actionId, candidate, mode)
        if (!errorText) {
            leave()
            return
        }
        // Another binding may have changed since the preview.
        preview = ShortcutBindings.preview(actionId, candidate)
        scroll.scrollToItem(feedback)
    }

    Connections {
        target: ShortcutBindings
        function onRecordingText(label) { page.liveText = label }
        function onCaptured(value, label, error) {
            if (!page.recording)
                return
            page.stopCapture()
            if (error) {
                page.preview = null
                page.errorText = error
            } else {
                page.selectCandidate(value, label)
            }
            if (page.canApply && !page.hasConflict)
                saveButton.forceActiveFocus(Qt.TabFocusReason)
            else
                page.focusDefault()
        }
    }

    onVisibleChanged: if (!visible) stopCapture()
    Window.onActiveChanged: if (!Window.active) stopCapture()
    Component.onDestruction: stopCapture()

    Keys.onShortcutOverride: function(event) {
        if (event.key === Qt.Key_Escape)
            event.accepted = true
    }

    Keys.onEscapePressed: function(event) {
        event.accepted = true
        if (!event.isAutoRepeat) {
            if (page.recording)
                page.toggleCapture()
            else
                page.leave()
        }
    }

    component BodyText: Text {
        width: parent.width
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.family: Theme.fontSans
        font.pointSize: Theme.fontBody
        color: Theme.textDim
    }

    component EditorButton: PerfStatsFlatButton {
        Accessible.role: Accessible.Button
        Accessible.name: text
        Accessible.onPressAction: if (enabled) clicked()
        opacity: enabled ? 1 : 0.45
    }

    Item {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spaceSm
        width: Math.max(0, Math.min(parent.width - Theme.spaceLg * 2, 900))

        Item {
            id: header
            width: parent.width
            height: 36

            EditorButton {
                id: backButton
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Back")
                ghost: true
                backArrow: true
                onClicked: page.leave()
            }

            Text {
                anchors.left: backButton.right
                anchors.leftMargin: Theme.spaceMd
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: page.objectName
                color: Theme.accent
                font.family: Theme.fontSans
                font.pointSize: Theme.fontCardTitle
                font.weight: Font.ExtraBold
                font.capitalization: Font.AllUppercase
                font.letterSpacing: Theme.tracking(Theme.fontCardTitle, 0.08)
                elide: Text.ElideRight
            }
        }

        SettingsScrollArea {
            id: scroll
            anchors.top: header.bottom
            anchors.topMargin: Theme.spaceMd
            anchors.bottom: parent.bottom
            width: parent.width

            SettingsCard {
                showHeader: false

                BodyText {
                    text: page.actionTitle
                    color: Theme.text
                    font.pointSize: Theme.fontCardTitle
                    font.weight: Font.Bold
                }

                Flow {
                    id: bindings
                    width: parent.width
                    spacing: Theme.spaceSm
                    readonly property real cellWidth: width < Theme.settingsRowStackBreakpoint
                                                      ? width : Math.floor((width - spacing) / 2)

                    BodyText {
                        width: bindings.cellWidth
                        text: qsTr("Current: %1").arg(page.currentText)
                    }
                    BodyText {
                        width: bindings.cellWidth
                        text: qsTr("Default: %1").arg(page.defaultText)
                    }
                }

                Rectangle {
                    id: previewBox
                    width: parent.width
                    height: previewContent.implicitHeight + Theme.spaceLg * 2
                    color: page.recording ? Theme.accentSoft : Theme.ink
                    border.color: page.recording ? Theme.accent : Theme.lineStrong
                    onActiveFocusChanged: if (!activeFocus) page.stopCapture()

                    Column {
                        id: previewContent
                        anchors.centerIn: parent
                        width: parent.width - Theme.spaceLg * 2
                        spacing: Theme.spaceSm

                        BodyText {
                            horizontalAlignment: Text.AlignHCenter
                            text: page.recording ? qsTr("Press Esc to stop recording") : qsTr("Preview")
                        }
                        BodyText {
                            horizontalAlignment: Text.AlignHCenter
                            text: page.recording ? (page.liveText || qsTr("Press a key combination"))
                                                 : page.preview ? page.candidateLabel : page.currentText
                            color: page.recording || page.preview ? Theme.accentStrong : Theme.text
                            font.pointSize: Theme.fontHeroTitle
                            font.weight: Font.Bold
                        }
                    }
                }

                Flow {
                    width: parent.width
                    spacing: Theme.spaceSm

                    EditorButton {
                        id: recordButton
                        text: page.recording ? qsTr("Stop recording") : qsTr("Record shortcut")
                        onClicked: page.toggleCapture()
                    }
                    EditorButton {
                        enabled: !page.recording
                        text: qsTr("Choose keys")
                        onClicked: {
                            page.choosing = !page.choosing
                            if (page.choosing) page.updateChoice()
                        }
                    }
                    EditorButton {
                        enabled: !page.recording
                        text: qsTr("Restore default")
                        onClicked: { page.choosing = false; page.selectCandidate("default", page.defaultText) }
                    }
                    EditorButton {
                        visible: page.clearable
                        enabled: !page.recording
                        warn: true
                        text: qsTr("Clear")
                        onClicked: { page.choosing = false; page.selectCandidate("disabled", qsTr("Disabled")) }
                    }
                }

                Flow {
                    visible: page.choosing
                    width: parent.width
                    spacing: Theme.spaceSm
                    Repeater {
                        model: [{ name: "Ctrl", bit: Qt.ControlModifier },
                                { name: Qt.platform.os === "osx" ? "Option" : "Alt", bit: Qt.AltModifier },
                                { name: "Shift", bit: Qt.ShiftModifier },
                                { name: Qt.platform.os === "osx" ? "Command"
                                        : Qt.platform.os === "windows" ? "Win" : "Meta", bit: Qt.MetaModifier }]
                        delegate: EditorButton {
                            required property var modelData
                            readonly property bool selected: !!(page.modifiers & modelData.bit)
                            text: modelData.name
                            color: selected ? Theme.accentSoft : fillNormal
                            border.color: selected ? Theme.accent : lineNormal
                            Accessible.role: Accessible.CheckBox
                            Accessible.checked: selected
                            onClicked: {
                                page.modifiers ^= modelData.bit
                                page.updateChoice()
                            }
                        }
                    }
                    ComboBox {
                        id: mainKey
                        width: 120
                        currentIndex: -1
                        displayText: currentIndex < 0 ? qsTr("Key") : currentText
                        model: "ABCDEFGHIJKLMNOPQRSTUVWXYZ".split("").concat(
                                   Array.from({length: 24}, (_, i) => "F" + (i + 1)))
                        onActivated: page.updateChoice()
                    }
                }

                Column {
                    id: feedback
                    width: parent.width
                    spacing: Theme.spaceXs
                    visible: !page.recording && (page.preview !== null || page.errorText !== "")

                    BodyText {
                        visible: text !== ""
                        text: page.errorText
                        color: Theme.danger
                    }
                    BodyText {
                        visible: text !== ""
                        text: page.preview ? page.preview.warning : ""
                        color: "#F0CB82"
                    }
                    BodyText {
                        visible: page.hasConflict
                        text: page.hasConflict ? qsTr("Already assigned to %1.").arg(page.preview.conflict) : ""
                        font.weight: Font.Bold
                        color: "#F0CB82"
                    }
                    BodyText {
                        visible: page.canApply && page.canSwap
                        text: qsTr("Swap gives the other action your current shortcut.")
                    }
                    BodyText {
                        visible: page.canApply && page.canReplace
                        text: qsTr("Replace removes the shortcut from the other action.")
                    }
                    BodyText {
                        visible: page.hasConflict && !page.errorText && !page.canSwap && !page.canReplace
                        text: qsTr("Choose a different shortcut.")
                    }
                    BodyText {
                        visible: !!page.preview && !page.preview.changed && !page.errorText && !page.hasConflict
                        text: qsTr("This shortcut is already set.")
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 1
                    color: Theme.line
                }

                Flow {
                    width: parent.width
                    spacing: Theme.spaceSm

                    EditorButton {
                        id: saveButton
                        border.color: enabled ? Theme.accent : Theme.lineStrong
                        visible: !page.hasConflict
                        enabled: page.canApply
                        text: qsTr("Save")
                        onClicked: page.commit("save")
                    }
                    EditorButton {
                        visible: page.canSwap
                        enabled: page.canApply
                        text: qsTr("Swap")
                        onClicked: page.commit("swap")
                    }
                    EditorButton {
                        visible: page.canReplace
                        enabled: page.canApply
                        text: qsTr("Replace")
                        warn: true
                        onClicked: page.commit("replace")
                    }
                    EditorButton {
                        text: qsTr("Cancel")
                        onClicked: page.leave()
                    }
                }
            }
        }
    }
}
