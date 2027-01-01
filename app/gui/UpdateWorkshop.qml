import QtQuick
import "theme"

Image {
    id: vivi
    property int percent: -1
    property bool downloading: false
    property bool inspected: false
    property real celebration: 0

    source: Qt.resolvedUrl("../res/vivi_update.png")
    fillMode: Image.PreserveAspectFit
    mipmap: true
    smooth: true

    // A completed check on opening already shows the original artwork.
    // Only animate the transition from a live download to a verified package.
    onInspectedChanged: {
        if (inspected && downloading)
            flash.restart()
    }
    NumberAnimation {
        id: flash
        target: vivi
        property: "celebration"
        from: 0
        to: 1
        duration: 660
        easing.type: Easing.OutQuad
    }
    Rectangle {
        readonly property real diameter: vivi.width * 178 / 600
        width: diameter
        height: diameter
        radius: diameter / 2
        x: vivi.width * 38 / 600
        y: vivi.height * 120 / 600
        scale: 1 + .37 * vivi.celebration
        opacity: flash.running ? 1 - vivi.celebration : 0
        color: "transparent"
        border.color: "#ffdb83"
        border.width: 2
    }

    // The original sign reads 100. Keep its crown and outline visible while
    // displaying live progress, then reveal the original after verification.
    Rectangle {
        id: sign
        objectName: "updateSign"
        visible: !vivi.inspected
        x: vivi.width * 51 / 600
        y: vivi.height * 178 / 600
        width: vivi.width * 154 / 600
        height: vivi.height * 82 / 600
        rotation: -8
        radius: height * 0.35
        color: "#fdf5f2"
        antialiasing: true
        Text {
            objectName: "updateSignText"
            anchors.fill: parent
            text: !vivi.downloading ? "V+" : vivi.percent < 0 || vivi.percent >= 100
                  ? "…" : vivi.percent + "%"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.family: Theme.fontSans
            font.pixelSize: Math.max(1, Math.round(parent.height * (text.length > 2 ? .77 : .94)))
            font.weight: Font.ExtraBold
            color: "#df554a"
        }
    }
}
