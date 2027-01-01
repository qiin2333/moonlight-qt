pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import "../theme"

Rectangle {
    id: bar
    enum Scope { All, Stream, MainWindow, Gamepad }
    property int selection: ShortcutFilterBar.All
    property alias query: field.text
    property string findShortcutText: ""
    readonly property string searchText: query.trim().toLowerCase()
    signal keyboardRequested(var field, var event)
    readonly property var labels: [qsTr("All"), qsTranslate("SettingsView", "Streaming"),
                                    qsTr("Main window"), qsTr("Gamepad")]
    signal scrollRequested(int pixels)
    readonly property real inset: Theme.spaceLg + Theme.accentBar
    readonly property real available: Math.max(0, width - inset - Theme.spaceLg)
    readonly property bool stacked: 176 + Theme.spaceLg + chips.naturalWidth > available
    implicitHeight: chips.y + chips.implicitHeight + Theme.spaceMd
    color: Theme.surface
    border.color: Theme.line
    activeFocusOnTab: true
    Accessible.role: Accessible.Grouping
    Accessible.name: qsTranslate("ShortcutReference", "Shortcuts")

    function includes(scope) {
        return selection === ShortcutFilterBar.All || selection === scope
    }

    function reveal(scope) {
        field.clear()
        if (!includes(scope)) selection = scope
    }

    function focusSearch() {
        field.forceActiveFocus(Qt.ShortcutFocusReason)
        field.selectAll()
    }

    function keyParts(text) {
        return text.toLowerCase().replace(/⌃/g, " ctrl ").replace(/⌥/g, " alt ")
                   .replace(/⇧/g, " shift ").replace(/⌘/g, " cmd ")
                   .replace(/\bcommand\b/g, "cmd").replace(/\bcontrol\b/g, "ctrl")
                   .replace(/\b(?:option|opt)\b/g, "alt")
                   .split(/[\s+＋–-]+/).filter(part => part.length > 0)
    }

    // Compare whole keys so L does not match Ctrl and F1 does not match F10.
    // The display switch row supplies F2 through F12 as aliases for its range.
    function matchesKeys(text, keys, aliases) {
        const requested = keyParts(text)
        if (!requested.length) return false
        const availableKeys = keyParts(keys + " " + (aliases || []).join(" "))
        return requested.every(part => availableKeys.includes(part))
    }

    function matches(row) {
        if (!searchText) return true
        const text = (row.title + " " + row.description + " " +
                      row.searchKeywords.replace(row.keys, "")).toLowerCase()
        const parts = searchText.replace(/\s*[+＋]\s*/g, "+").split(/\s+/)
        return parts.every(word => matchesKeys(word, row.keys, row.searchAliases)
                           || (!/^[a-z0-9]$|^f\d+$/.test(word) && text.includes(word)))
    }

    Keys.onLeftPressed: if (!field.activeFocus) selection = (selection + labels.length - 1) % labels.length
    Keys.onRightPressed: if (!field.activeFocus) selection = (selection + 1) % labels.length
    Keys.onUpPressed: scrollRequested(-140)
    Keys.onDownPressed: scrollRequested(140)
    Keys.onReturnPressed: focusSearch()
    Keys.onEnterPressed: focusSearch()
    Keys.onEscapePressed: function(event) {
        if (field.text) field.clear()
        else event.accepted = false
    }
    Keys.onMenuPressed: function(event) { keyboardRequested(field, event) }
    onVisibleChanged: {
        if (!visible) {
            field.focus = false
            focus = false
        }
    }

    Rectangle {
        width: Theme.accentBar
        height: parent.height
        color: Theme.accent
    }

    TextField {
        id: field
        objectName: "shortcutQuery"
        x: bar.inset
        y: Theme.spaceMd
        width: bar.stacked ? bar.available : bar.available - chips.width - Theme.spaceLg
        height: 36
        leftPadding: 36
        rightPadding: clearButton.visible ? 36 : hint.visible ? hint.width + Theme.spaceMd : Theme.spaceSm
        placeholderText: qsTr("Search shortcuts")
        Accessible.name: placeholderText
        selectByMouse: true
        color: Theme.text
        placeholderTextColor: Theme.textDim
        font.family: Theme.fontSans
        font.pointSize: Theme.fontBody
        background: Rectangle {
            radius: 6
            color: Theme.ink
            border.width: field.activeFocus ? 2 : 1
            border.color: field.activeFocus ? Theme.accent : Theme.lineStrong
        }
        Image {
            anchors.left: parent.left
            anchors.leftMargin: Theme.spaceSm
            anchors.verticalCenter: parent.verticalCenter
            width: 20
            height: 20
            source: "../../res/fluent/tb-search.svg"
            opacity: field.activeFocus ? 1 : 0.7
        }
        TextMetrics {
            id: placeholderSize
            text: field.placeholderText
            font: field.font
        }
        Rectangle {
            id: hint
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: parent.right
            anchors.rightMargin: Theme.spaceSm
            visible: !field.activeFocus && !field.text && !!bar.findShortcutText
                     && field.width > field.leftPadding + placeholderSize.advanceWidth + width + Theme.spaceXl
            width: hintText.implicitWidth + Theme.spaceMd
            height: 22
            color: Theme.surface2
            border.color: Theme.line
            radius: 4
            Text {
                id: hintText
                anchors.centerIn: parent
                text: bar.findShortcutText
                color: Theme.textDim
                font.family: Theme.fontMono
                font.pointSize: Theme.fontCaption
            }
        }
        ToolButton {
            id: clearButton
            objectName: "clearShortcutQuery"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: 36
            height: 36
            visible: field.text.length > 0
            icon.source: "../../res/fluent/menu-close.svg"
            icon.color: hovered ? Theme.accent : Theme.textDim
            icon.width: 16
            icon.height: 16
            background: Item {}
            Accessible.name: qsTranslate("SettingsView", "Clear")
            onClicked: {
                field.clear()
                field.forceActiveFocus()
            }
        }
        onAccepted: bar.forceActiveFocus(Qt.TabFocusReason)
        Keys.onDownPressed: bar.forceActiveFocus(Qt.TabFocusReason)
        Keys.onEscapePressed: {
            if (text) clear()
            else bar.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    Flow {
        id: chips
        // Reserve the check mark's space in every chip so the row never
        // shifts when the user switches filters.
        readonly property real naturalWidth: {
            let total = (bar.labels.length - 1) * spacing
            for (const child of children)
                total += child.implicitWidth
            return total
        }
        width: Math.min(bar.available, naturalWidth)
        x: bar.stacked ? bar.inset : bar.width - Theme.spaceLg - width
        y: bar.stacked ? field.y + field.height + Theme.spaceSm : Theme.spaceMd
        spacing: bar.width < 400 ? Theme.spaceXs : Theme.spaceSm

        Repeater {
            model: bar.labels
            delegate: AbstractButton {
                id: chip
                required property int index
                required property string modelData
                objectName: "shortcutFilter" + index
                readonly property bool selected: bar.selection === index
                implicitWidth: Math.ceil(caption.implicitWidth) + (bar.width < 400 ? 32 : 44)
                width: Math.min(implicitWidth, bar.available)
                height: 36
                text: modelData
                padding: 0
                focusPolicy: Qt.NoFocus
                hoverEnabled: true
                Accessible.role: Accessible.PageTab
                Accessible.selected: selected
                Accessible.name: text
                ToolTip.visible: hovered && caption.truncated
                ToolTip.text: text
                onClicked: {
                    bar.forceActiveFocus(Qt.MouseFocusReason)
                    bar.selection = index
                }
                background: Rectangle {
                    anchors.fill: parent
                    anchors.margins: 1
                    radius: height / 2
                    color: chip.selected ? Theme.accentSoft : chip.hovered ? Theme.line : Theme.surface2
                    border.color: chip.selected ? Theme.accent : chip.hovered ? Theme.lineStrong : Theme.line
                    border.width: chip.selected && bar.activeFocus ? 2 : 1
                    Behavior on color { ColorAnimation { duration: Theme.durFast } }
                }
                contentItem: Item {
                    Text {
                        id: caption
                        anchors.centerIn: parent
                        anchors.horizontalCenterOffset: chip.selected ? 8 : 0
                        width: Math.max(0, parent.width - (chip.selected ? 28 : 16))
                        text: chip.text
                        color: chip.selected ? Theme.accentStrong : chip.hovered ? Theme.text : Theme.textDim
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontBody
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                    }
                    Item {
                        visible: chip.selected
                        x: (parent.width - caption.width) / 2 - 6
                        anchors.verticalCenter: parent.verticalCenter
                        Rectangle { x: 0; y: 0; width: 6; height: 2; color: Theme.accentStrong; rotation: 45 }
                        Rectangle { x: 3; y: -1; width: 10; height: 2; color: Theme.accentStrong; rotation: -45 }
                    }
                }
            }
        }
    }
}
