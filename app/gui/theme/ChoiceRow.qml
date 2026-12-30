import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Rectangle {
    id: row

    required property int index
    required property string title
    required property bool selected
    property string subtitle: ""
    property string detail: ""
    property string warning: ""
    property bool selectable: true
    property alias editButton: edit
    property alias removeButton: remove
    signal chosen()

    readonly property ListView view: ListView.view
    readonly property bool scrolling: view && view.contentHeight > view.height
    width: view ? view.width - (scrolling ? view.ScrollBar.vertical.width + Theme.spaceXs : 0) : 0
    readonly property bool focused: ListView.isCurrentItem && view.activeFocus
                                    && !edit.activeFocus && !remove.activeFocus
    color: selected ? Theme.accentSoft : choose.hovered ? Theme.surface2 : Theme.surface
    border.color: focused ? Theme.accent : Theme.line

    readonly property bool stackActions: edit.visible && width < 320

    GridLayout {
        columns: row.stackActions ? 2 : 3
        rowSpacing: 0
        columnSpacing: Theme.spaceXs
        anchors.fill: parent
        anchors.leftMargin: Theme.spaceMd
        anchors.rightMargin: Theme.spaceSm
        AbstractButton {
            Layout.columnSpan: row.stackActions ? 2 : 1
            id: choose
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.fillHeight: true
            activeFocusOnTab: false
            enabled: row.selectable
            hoverEnabled: true
            opacity: enabled ? 1 : 0.55
            Accessible.name: row.title
            Accessible.description: row.subtitle || row.warning || row.detail
            Accessible.role: Accessible.RadioButton
            Accessible.checked: row.selected
            onClicked: row.chosen()
            ToolTip.visible: hovered && (titleText.truncated || row.warning !== "")
            ToolTip.text: titleText.truncated ? row.title + (row.warning ? "\n" + row.warning : "") : row.warning
            ToolTip.delay: 400
            contentItem: RowLayout {
                spacing: Theme.spaceMd
                Rectangle {
                    implicitWidth: 14
                    implicitHeight: 14
                    radius: 7
                    color: "transparent"
                    border.color: row.selected ? Theme.accent : Theme.textFaint
                    border.width: row.selected ? 4 : 1
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        id: titleText
                        Layout.fillWidth: true
                        text: row.title
                        textFormat: Text.PlainText
                        elide: Text.ElideMiddle
                        font.family: Theme.fontMono
                        font.pointSize: Theme.fontRowTitle
                        color: row.selected ? Theme.accentStrong : Theme.text
                    }
                    Text {
                        visible: text.length > 0
                        Layout.fillWidth: true
                        text: row.subtitle
                        textFormat: Text.PlainText
                        color: Theme.textDim
                        elide: Text.ElideRight
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontCaption
                    }
                }
                Text {
                    visible: text.length > 0
                    text: row.warning ? "⚠︎" : row.detail
                    color: row.warning ? Theme.danger : Theme.textDim
                    font.family: Theme.fontMono
                    font.pointSize: Theme.fontBody
                    Layout.rightMargin: Theme.spaceMd
                }
            }
        }
        CompactButton {
            id: edit
            Layout.alignment: Qt.AlignRight
            visible: text.length > 0
            Accessible.name: text + " " + row.title
            onActiveFocusChanged: if (activeFocus) row.view.currentIndex = row.index
            KeyNavigation.left: row.view
            KeyNavigation.right: remove
        }
        CompactButton {
            id: remove
            visible: text.length > 0
            destructive: true
            Accessible.name: text + " " + row.title
            onActiveFocusChanged: if (activeFocus) row.view.currentIndex = row.index
            KeyNavigation.left: edit.visible ? edit : row.view
        }
    }
}
