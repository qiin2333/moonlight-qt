import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ".."
import "../theme"
import "DisplayPresets.js" as Presets

NavigableDialog {
    id: dialog

    required property bool resolution
    required property var values
    required property string currentValue
    required property var suggestions
    property int refreshRate: 0
    readonly property string refreshWarning: qsTr("Above screen refresh rate: latency may drop; load and power use may rise.")
    property var supportsValue: function(value) { return true }
    signal edited(var entries)
    signal selected(string value)

    title: resolution ? qsTr("Resolution list") : qsTr("Favorite frame rates")
    width: Overlay.overlay ? Math.min(560, Overlay.overlay.width - 32) : 560
    height: Overlay.overlay ? Math.min(implicitHeight, Overlay.overlay.height - 24) : implicitHeight
    standardButtons: Dialog.Close
    readonly property string inputValue: resolution ? first.text + "x" + second.text : first.text
    readonly property bool validInput: Presets.valid(inputValue, resolution)
    readonly property bool duplicate: validInput && values.indexOf(inputValue) >= 0
    readonly property bool aboveRefresh: !resolution && validInput && Presets.aboveRefreshRate(inputValue, refreshRate)
    readonly property string rangeHint: resolution
        ? Presets.minWidth + "–" + Presets.maxWidth + " × " + Presets.minHeight + "–" + Presets.maxHeight
        : Presets.minFps + "–" + Presets.maxFps + " FPS"
    readonly property string inputError: {
        if (duplicate)
            return resolution ? qsTr("This resolution already exists") : qsTr("This frame rate already exists")
        if (!resolution)
            return first.text && !validInput ? rangeHint : ""
        if (first.text && !Presets.inRange(first.text, Presets.minWidth, Presets.maxWidth))
            return qsTr("Width") + "  " + Presets.minWidth + "–" + Presets.maxWidth
        if (second.text && !Presets.inRange(second.text, Presets.minHeight, Presets.maxHeight))
            return qsTr("Height") + "  " + Presets.minHeight + "–" + Presets.maxHeight
        if (first.text && Number(first.text) % 2 !== 0)
            return qsTr("Width must be an even number")
        if (second.text && Number(second.text) % 2 !== 0)
            return qsTr("Height must be an even number")
        return ""
    }

    function label(value) {
        return resolution ? value.replace("x", " × ") : qsTranslate("BasicSettingsPage", "%1 FPS").arg(value)
            + (Presets.aboveRefreshRate(value, refreshRate) ? " ⚠︎" : "")
    }

    function add(value) {
        if (!Presets.valid(value, resolution) || values.indexOf(value) >= 0)
            return
        const updated = values.concat(value).sort(Presets.compare)
        edited(updated)
        first.clear()
        second.clear()
        list.currentIndex = updated.indexOf(value)
        list.positionViewAtIndex(list.currentIndex, ListView.Contain)
        list.forceActiveFocus()
    }

    function removeAt(index) {
        if (index < 0 || index >= values.length)
            return
        const updated = values.slice()
        updated.splice(index, 1)
        if (!updated.length)
            first.forceActiveFocus()
        edited(updated)
        if (updated.length) {
            list.currentIndex = Math.min(index, updated.length - 1)
            list.forceActiveFocus()
        }
    }

    function choose(value) {
        if (!supportsValue(value))
            return
        selected(value)
        accept()
    }

    onOpened: {
        first.clear()
        second.clear()
        list.currentIndex = values.length ? Math.max(0, values.indexOf(currentValue)) : -1
        if (list.currentIndex >= 0)
            list.positionViewAtIndex(list.currentIndex, ListView.Contain)
        first.forceActiveFocus()
    }

    contentItem: ColumnLayout {
        spacing: Theme.spaceMd
        Label {
            Layout.fillWidth: true
            color: Theme.textDim
            wrapMode: Text.Wrap
            text: dialog.resolution
                  ? qsTr("Add presets or custom sizes. Removing the resolution in use from this list keeps the current settings unchanged.")
                  : qsTr("Add presets or custom frame rates. Removing a favorite keeps the current frame rate unchanged.")
        }

        Flow {
            Layout.fillWidth: true
            visible: !dialog.Overlay.overlay || dialog.Overlay.overlay.height >= 480
            spacing: Theme.spaceSm
            Repeater {
                model: dialog.suggestions
                HardButton {
                    required property string modelData
                    implicitWidth: Math.max(dialog.resolution ? 116 : 62, contentItem.implicitWidth + Theme.spaceLg)
                    text: dialog.resolution ? modelData.replace("x", "×") : modelData
                    font.family: Theme.fontMono
                    enabled: dialog.values.indexOf(modelData) < 0
                    onClicked: dialog.add(modelData)
                    Keys.onReturnPressed: clicked()
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            HardTextField {
                id: first
                Layout.fillWidth: true
                Layout.minimumWidth: 60
                placeholderText: dialog.resolution ? qsTr("Width") : "FPS"
                Accessible.name: dialog.resolution ? placeholderText : qsTranslate("BasicSettingsPage", "Stream frame rate")
                inputMethodHints: Qt.ImhDigitsOnly
                // Keep extra digits visible so a value like 10000 cannot silently become 1000.
                validator: RegularExpressionValidator { regularExpression: /[0-9]+/ }
                onAccepted: {
                    if (dialog.resolution)
                        second.forceActiveFocus()
                    else
                        dialog.add(dialog.inputValue)
                }
            }
            Label { visible: dialog.resolution; text: "×"; color: Theme.textDim }
            HardTextField {
                id: second
                visible: dialog.resolution
                Layout.fillWidth: true
                Layout.minimumWidth: 60
                placeholderText: qsTr("Height")
                Accessible.name: placeholderText
                inputMethodHints: Qt.ImhDigitsOnly
                validator: RegularExpressionValidator { regularExpression: /[0-9]+/ }
                onAccepted: dialog.add(dialog.inputValue)
            }
            HardButton {
                text: qsTr("Add")
                primary: true
                enabled: dialog.validInput && !dialog.duplicate
                onClicked: dialog.add(dialog.inputValue)
                Keys.onReturnPressed: clicked()
            }
        }
        Label {
            Layout.fillWidth: true
            color: dialog.inputError || dialog.aboveRefresh ? Theme.danger : Theme.textDim
            wrapMode: Text.Wrap
            text: dialog.inputError || (dialog.aboveRefresh ? dialog.refreshWarning
                  : dialog.resolution && dialog.validInput ? Presets.aspect(dialog.inputValue)
                                                         : dialog.rangeHint)
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: 48 * Math.max(1, Math.min(5, count))
            clip: true
            activeFocusOnTab: count > 0
            model: dialog.values
            ScrollBar.vertical: ScrollBar {}
            highlight: Rectangle {
                color: Theme.accentSoft
                border.color: Theme.accent
                visible: list.activeFocus
            }
            highlightMoveDuration: 0
            Keys.onDeletePressed: dialog.removeAt(currentIndex)
            Keys.onReturnPressed: if (currentItem) dialog.choose(currentItem.modelData)
            Keys.onEnterPressed: if (currentItem) dialog.choose(currentItem.modelData)
            delegate: RowLayout {
                id: row
                required property string modelData
                required property int index
                width: list.width - 14
                height: 48
                spacing: Theme.spaceSm
                HardButton {
                    Layout.fillWidth: true
                    text: dialog.label(row.modelData)
                    primary: row.modelData === dialog.currentValue
                    font.family: Theme.fontMono
                    enabled: dialog.supportsValue(row.modelData)
                    onActiveFocusChanged: if (activeFocus) list.currentIndex = row.index
                    onClicked: dialog.choose(row.modelData)
                    Keys.onReturnPressed: clicked()
                }
                Label {
                    visible: dialog.resolution
                    text: visible ? Presets.aspect(row.modelData) : ""
                    color: Theme.textDim
                    font.family: Theme.fontMono
                }
                HardButton {
                    text: qsTranslate("SelectAddressDialog", "Remove")
                    Accessible.name: text + " " + dialog.label(row.modelData)
                    palette.buttonText: Theme.danger
                    onClicked: dialog.removeAt(row.index)
                    onActiveFocusChanged: if (activeFocus) list.currentIndex = row.index
                    Keys.onReturnPressed: clicked()
                }
            }
        }
    }
}
