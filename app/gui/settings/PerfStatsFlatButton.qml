import QtQuick 2.12
import "../theme"

// 设计稿里的 .btn：方角、1px 描边、底色 #1B2D38，没有投影。
// warn   恢复默认类按钮（琥珀色文字）
// ghost  顶栏返回键：平时无边框，hover 才浮出来
// backArrow  在文字前画一个向左的折角箭头
Rectangle {
    id: control

    property string text: ""
    property bool warn: false
    property bool ghost: false
    property bool backArrow: false

    readonly property color fillNormal: ghost ? "transparent"
                               : (warn ? "#26201A" : "#1B2D38")
    readonly property color fillHover: ghost ? Theme.surface2 : (warn ? "#2D251E" : "#253C48")
    readonly property color fillPressed: ghost ? "#213744" : (warn ? "#26201A" : "#16242C")
    readonly property color lineNormal: ghost ? "transparent"
                               : (warn ? "#5C4B38" : Theme.lineStrong)
    readonly property color lineHover: ghost ? "transparent" : (warn ? "#8A6C48" : "#71A6AA")
    readonly property color textColor: warn ? "#F0CB82"
                                         : (ghost ? (mouse.containsMouse ? Theme.text : Theme.textDim) : Theme.text)

    signal clicked()

    implicitWidth: label.implicitWidth + (ghost ? 22 : 28) + (backArrow ? 14 : 0)
    implicitHeight: 32
    activeFocusOnTab: true
    color: mouse.pressed ? fillPressed : (mouse.containsMouse ? fillHover : fillNormal)
    border.width: ghost && !mouse.containsMouse && !activeFocus ? 0 : 1
    border.color: mouse.containsMouse ? lineHover : lineNormal
    Behavior on color { ColorAnimation { duration: Theme.durFast } }

    // 焦点：2px accent2 外框
    Rectangle {
        anchors.fill: parent
        anchors.margins: -2
        z: 2
        color: "transparent"
        border.width: 2
        border.color: Theme.accentStrong
        visible: control.activeFocus
    }

    Row {
        anchors.centerIn: parent
        spacing: 7

        // 向左的折角箭头：两根 1.5px 短杆拼成 "<"
        Item {
            visible: control.backArrow
            width: visible ? 7 : 0
            height: 10
            anchors.verticalCenter: parent.verticalCenter

            // 两根短杆从左侧同一个顶点分别向右上、右下展开
            Rectangle {
                x: 1
                y: 4.25
                width: 5.66
                height: 1.5
                rotation: -45
                transformOrigin: Item.Left
                color: control.textColor
            }
            Rectangle {
                x: 1
                y: 4.25
                width: 5.66
                height: 1.5
                rotation: 45
                transformOrigin: Item.Left
                color: control.textColor
            }
        }

        Text {
            id: label
            anchors.verticalCenter: parent.verticalCenter
            text: control.text
            color: control.textColor
            font.family: Theme.fontSans
            font.pointSize: Theme.fontBody
            font.weight: Font.DemiBold
            Behavior on color { ColorAnimation { duration: Theme.durFast } }
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: control.clicked()
    }

    Keys.onReturnPressed: function(event) { control.clicked(); event.accepted = true }
    Keys.onEnterPressed: function(event) { control.clicked(); event.accepted = true }
    Keys.onSpacePressed: function(event) { control.clicked(); event.accepted = true }
}
