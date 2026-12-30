import QtQuick
import QtQuick.Controls
import "."

AbstractButton {
    id: button

    property bool outlined: false
    property bool destructive: false
    readonly property color tint: destructive ? Theme.danger : Theme.accentStrong

    property int minimumWidth: 0
    implicitWidth: Math.max(56, minimumWidth, implicitContentWidth + 20)
    implicitHeight: Math.max(32, implicitContentHeight + 8)
    hoverEnabled: true
    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()

    contentItem: Text {
        text: button.text
        font.family: button.outlined ? Theme.fontMono : Theme.fontSans
        font.pointSize: Theme.fontBody
        font.weight: Font.DemiBold
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        color: !button.enabled ? Theme.textFaint
             : button.destructive || button.hovered || button.visualFocus ? button.tint : Theme.text
    }
    background: Rectangle {
        color: button.down || button.hovered
               ? Qt.rgba(button.tint.r, button.tint.g, button.tint.b, button.down ? 0.22 : 0.10)
               : button.outlined && button.enabled ? Theme.surface2 : "transparent"
        border.width: button.visualFocus ? 2 : button.outlined ? 1 : 0
        border.color: button.visualFocus || button.hovered ? button.tint
                    : button.enabled ? Theme.lineStrong : Theme.line
    }
}
