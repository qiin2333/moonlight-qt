import QtQuick
import QtQuick.Controls
import QtTest
import "../../app/gui"

TestCase {
    id: testCase
    name: "ContextMenu"
    width: 720
    height: 540
    visible: true
    when: windowShown

    GridView { id: hostGrid }

    NavigableItemDelegate {
        id: tile
        x: 106
        y: 73
        width: 240
        height: 240
        grid: hostGrid
        menuLoader: loader
        Loader {
            id: loader
            asynchronous: true
            sourceComponent: NavigableMenu {
                initiator: tile
                MenuItem { text: "Menu" }
            }
        }
    }

    function checkPosition(x, y) {
        tryVerify(function() { return loader.item && loader.item.opened })
        const menu = loader.item
        const point = menu.contentItem.mapToItem(tile, -menu.leftPadding, -menu.topPadding)
        fuzzyCompare(point.x, x, 1)
        fuzzyCompare(point.y, y, 1)
    }

    function cleanup() {
        if (loader.item) {
            loader.item.close()
            tryCompare(loader.item, "visible", false)
        }
        tile.x = 106
        tile.y = 73
    }

    function test_windowEdge() {
        tile.x = width - tile.width
        tile.y = height - tile.height
        mouseClick(tile, 230, 230, Qt.RightButton)
        tryVerify(function() { return loader.item && loader.item.opened })
        const menu = loader.item
        const p = menu.contentItem.mapToItem(testCase, -menu.leftPadding, -menu.topPadding)
        verify(p.x >= 0 && p.x + menu.width <= width + 1)
        verify(p.y >= 0 && p.y + menu.height <= height + 1)
    }

    function test_touchHold() {
        mouseMove(testCase, 620, 450)
        const touch = touchEvent(tile)
        touch.press(0, tile, 64, 91).commit()
        tryVerify(function() { return loader.item && loader.item.visible }, 3000)
        touch.release(0, tile, 64, 91).commit()
        checkPosition(64, 91)
    }

    function test_rightClickThenKeyboard() {
        mouseClick(tile, 153, 88, Qt.RightButton)
        checkPosition(153, 88)
        cleanup()
        tile.forceActiveFocus()
        keyClick(Qt.Key_Menu)
        checkPosition(0, 0)
    }
}
