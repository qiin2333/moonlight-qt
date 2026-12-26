import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Window 2.12
import ".."
import "."
import "../theme"

import StreamingPreferences 1.0
import PerfStatsPreview 1.0

// 性能统计编辑子页面：顶栏（返回、标题、「预览」按钮、两个开关）+ 编辑面板。
// 页面本身不滚动，指标列表在面板内部滚动；内容限宽居中，超宽屏下列表不会被拉长。
// 「预览」用串流时的 OverlayStatsBar 把统计条真实画在主窗口上，离开页面自动关掉。
// 外层 Diagnostics 卡片保持原样，只通过「编辑性能统计」进来。
FocusScope {
    id: page

    signal backRequested()

    objectName: qsTr("Performance stats")
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0

    readonly property int contentMaxWidth: 900

    function chipChecked(key) {
        if (key === "preview") {
            return PerfStatsPreview.active
        }
        return key === "compact" ? StreamingPreferences.perfStatsCompact
                                 : StreamingPreferences.showPerformanceOverlay
    }

    function setChip(key, value) {
        if (key === "preview") {
            page.setPreview(value)
        }
        else if (key === "compact") {
            StreamingPreferences.perfStatsCompact = value
        }
        else {
            StreamingPreferences.showPerformanceOverlay = value
        }
    }

    // 预览只是页面期间的临时状态，不写入配置
    function setPreview(on) {
        if (on && !PerfStatsPreview.active) {
            PerfStatsPreview.start(page.Window.window, perfPanel.editingLanguage)
        }
        else if (!on && PerfStatsPreview.active) {
            PerfStatsPreview.stop()
        }
    }

    // 进入子页面时焦点落在返回键上，手柄/键盘用户直接按 A 就能回去
    function focusDefault() {
        backButton.forceActiveFocus(Qt.TabFocusReason)
    }

    Item {
        id: content
        anchors {
            top: parent.top
            bottom: parent.bottom
            horizontalCenter: parent.horizontalCenter
            topMargin: Theme.spaceSm
            bottomMargin: Theme.spaceSm
        }
        width: Math.min(parent.width - Theme.spaceLg * 2, page.contentMaxWidth)

        Column {
            anchors.fill: parent
            spacing: Theme.spaceMd

            // 顶栏，36px
            Item {
                id: pageHeader
                width: parent.width
                height: parent.width < 720 ? 72 : 36

                PerfStatsFlatButton {
                    id: backButton
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Back")
                    ghost: true
                    backArrow: true
                    onClicked: page.backRequested()
                }

                Text {
                    id: pageTitle
                    anchors.left: backButton.right
                    anchors.leftMargin: Theme.spaceMd
                    anchors.right: headerTools.left
                    anchors.rightMargin: Theme.spaceMd
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Performance stats")
                    color: Theme.accent
                    font.family: Theme.fontSans
                    font.pointSize: Theme.fontCardTitle
                    font.weight: Font.ExtraBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: Theme.tracking(Theme.fontCardTitle, 0.08)
                    elide: Text.ElideRight
                }

                // 三个开关芯片（设计稿 .switch-chip）
                Row {
                    id: headerTools
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.width >= 720 ? parent.verticalCenter : undefined
                    anchors.top: parent.width < 720 ? parent.top : undefined
                    anchors.topMargin: 40
                    spacing: Theme.spaceSm

                    Repeater {
                        model: [{ key: "preview", label: qsTr("Preview") },
                                { key: "overlay", label: qsTr("Performance stats") },
                                { key: "compact", label: qsTr("Compact labels") }]

                        delegate: Rectangle {
                            id: chip
                            readonly property bool on: page.chipChecked(modelData.key)

                            width: chipRow.implicitWidth + 18
                            height: 30
                            color: Theme.surface
                            border.width: 1
                            border.color: Theme.line

                            Row {
                                id: chipRow
                                anchors.centerIn: parent
                                spacing: 7

                                // 40×22 方轨 + 14×14 方滑块
                                Rectangle {
                                    id: chipSwitch
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 40
                                    height: 22
                                    activeFocusOnTab: true
                                    Accessible.name: modelData.label
                                    color: chip.on ? Theme.accent : Theme.surface
                                    border.width: 1
                                    border.color: chip.on ? Theme.accent : Theme.lineStrong
                                    Behavior on color { ColorAnimation { duration: Theme.durFast } }

                                    // 焦点外框
                                    Rectangle {
                                        anchors.fill: parent
                                        anchors.margins: -2
                                        color: "transparent"
                                        border.width: 2
                                        border.color: Theme.accentStrong
                                        visible: chipSwitch.activeFocus
                                    }

                                    Rectangle {
                                        width: 14
                                        height: 14
                                        y: 3
                                        x: chip.on ? 23 : 3
                                        color: chip.on ? "#062121" : "#AFC8C5"
                                        Behavior on x { NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing } }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: page.setChip(modelData.key, !chip.on)
                                    }

                                    Keys.onReturnPressed: function(event) { page.setChip(modelData.key, !chip.on); event.accepted = true }
                                    Keys.onEnterPressed: function(event) { page.setChip(modelData.key, !chip.on); event.accepted = true }
                                    Keys.onSpacePressed: function(event) { page.setChip(modelData.key, !chip.on); event.accepted = true }
                                }

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: modelData.label
                                    color: Theme.textDim
                                    font.family: Theme.fontSans
                                    font.pointSize: Theme.fontBody
                                }
                            }
                        }
                    }
                }
            }

            PerfStatsEditorPanel {
                id: perfPanel
                width: parent.width
                height: parent.height - pageHeader.height - Theme.spaceMd
            }
        }
    }

    // 预览启动失败：弹窗提示，程序照常运行
    Connections {
        target: PerfStatsPreview
        function onFailed() {
            previewErrorDialog.text = qsTr("Failed to start the preview.")
            previewErrorDialog.open()
        }
    }

    // 名称页切换语言时，屏幕上的预览跟着换
    Connections {
        target: perfPanel
        function onEditingLanguageChanged() {
            PerfStatsPreview.setLanguage(perfPanel.editingLanguage)
        }
    }

    NavigableMessageDialog {
        id: previewErrorDialog
        title: qsTr("Preview")
        standardButtons: Dialog.Ok
    }

    // 离开页面预览自动关掉
    onVisibleChanged: {
        if (!visible) {
            PerfStatsPreview.stop()
        }
    }

    // 父级只是被隐藏（StackView 上再压一页、窗口收进托盘等）时本页的 visible 不变，
    // 沿父链监听 visibleChanged，任何一级不可见都停掉预览。
    property var ancestorWatch: []

    function stopIfHidden() {
        var node = page
        while (node !== null) {
            if (!node.visible) {
                PerfStatsPreview.stop()
                return
            }
            node = node.parent
        }
    }

    Component.onCompleted: {
        var node = parent
        while (node !== null) {
            var handler = function() { page.stopIfHidden() }
            node.visibleChanged.connect(handler)
            ancestorWatch.push({ item: node, handler: handler })
            node = node.parent
        }
    }

    Component.onDestruction: {
        // 引擎退出阶段单例可能已先被销毁
        if (PerfStatsPreview) {
            PerfStatsPreview.stop()
        }
        for (var i = 0; i < ancestorWatch.length; ++i) {
            var watched = ancestorWatch[i].item
            if (watched !== null) {
                watched.visibleChanged.disconnect(ancestorWatch[i].handler)
            }
        }
    }

    Keys.onEscapePressed: function(event) {
        page.backRequested()
        event.accepted = true
    }
}
