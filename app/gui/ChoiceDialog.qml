import QtQuick
import QtQuick.Controls
import "theme"

NavigableDialog {
    required property int preferredWidth
    required property bool compact
    required property int rowHeight

    // The custom panel draws its own shadow inside the window margins.
    leftInset: 0
    rightInset: 0
    topInset: 0
    bottomInset: 0
    width: Overlay.overlay ? Math.min(preferredWidth, Overlay.overlay.width - 32) : preferredWidth
    height: Overlay.overlay ? Math.min(implicitHeight, Overlay.overlay.height - 24) : implicitHeight
    topPadding: compact ? Theme.spaceMd : Theme.spaceXl
    bottomPadding: compact ? Theme.spaceMd : Theme.spaceXl

    function listHeight(count, spacing) {
        return (rowHeight + spacing) * Math.max(1, Math.min(5, count)) - spacing
    }
}
