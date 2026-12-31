import QtQuick
import QtQuick.Window
import "WorkshopScene.js" as Scene

Canvas {
    id: workshop
    property int percent: -1
    property bool downloading: false
    property bool inspected: false
    property real elapsed: 0
    property real assembly: downloading ? Math.max(0, percent) / 100 : 1
    property real outro: inspected ? 1 : 0
    readonly property url atlas: Qt.resolvedUrl("../res/vivi_workshop.webp")
    implicitWidth: 500
    implicitHeight: 300
    Behavior on assembly {
        enabled: workshop.downloading && workshop.percent > 0
        NumberAnimation { duration: 230; easing.type: Easing.OutQuad }
    }
    Behavior on outro {
        enabled: workshop.inspected
        NumberAnimation { duration: 850 }
    }
    onAvailableChanged: if (available) loadImage(atlas)
    onImageLoaded: requestPaint()
    onAssemblyChanged: requestPaint()
    onOutroChanged: requestPaint()
    Timer {
        interval: 42
        running: workshop.visible && workshop.Window.active && workshop.available && workshop.outro < 1
        repeat: true
        onTriggered: {
            workshop.elapsed += interval / 1000
            workshop.requestPaint()
        }
    }
    onPaint: {
        if (!isImageLoaded(atlas)) return
        const ctx = getContext("2d")
        ctx.reset()
        const scale = Math.min(width / 500, height / 300)
        ctx.translate((width - 500 * scale) / 2, (height - 300 * scale) / 2)
        ctx.scale(scale, scale)
        ctx.beginPath()
        ctx.rect(0, 0, 500, 300)
        ctx.clip()
        Scene.draw(ctx, atlas, assembly, elapsed, outro)
    }
}
