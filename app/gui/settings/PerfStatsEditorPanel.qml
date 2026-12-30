import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Window 2.12

import ".."
import "../theme"

import StreamingPreferences 1.0
import PerfStatsCatalog 1.0
import SdlGamepadKeyNavigation 1.0

// 性能统计编辑面板：设置面板（指标设置 / 指标顺序 / 显示位置）。屏幕上的真实预览
// 由顶栏的「预览」按钮触发（PerfStatsPreview），面板里不再嵌入预览。
// 结构和控件外观对应性能统计编辑页的设计稿：扁平方角、1px 描边、只在面板上
// 用硬投影。页面本身不滚动，列表在面板内部滚动。
//
// 所有修改即时写入 StreamingPreferences，由 SettingsView 离开时统一保存。
Item {
    id: editor

    // ---- 状态：StreamingPreferences 对应字段的内存副本 ----
    // 名称覆盖：{ "zh-CN": { "rtt": { "full": "...", "short": "..." } } }
    property var overrides: ({})
    property var orderList: PerfStatsCatalog.metricIds()
    property var hiddenList: []
    // 名称页正在编辑的语言 = 统计条语言（StreamingPreferences.perfStatsLanguage），
    // 设为「自动」时跟随客户端语言。由 syncEditingLanguage() 从偏好同步。
    property string editingLanguage: PerfStatsCatalog.appLanguage()
    property int selectedTab: 0
    // 拖拽排序的实时状态：源行下标与插入位；-1 表示没有在拖
    property int dragSourceIndex: -1
    property int dragTargetIndex: -1

    // 与客户端语言下拉（LegacySettingsPage 的语言行）同一份列表、同一顺序；
    // code 是统计条目录里的语言代码，"auto" 跟随客户端语言
    readonly property var languageOptions: [
        { code: "auto", label: qsTr("Automatic") },
        { code: "de", label: "Deutsch" },
        { code: "en", label: "English" },
        { code: "fr", label: "Français" },
        { code: "zh-CN", label: "简体中文" },
        { code: "nb-NO", label: "Norwegian Bokmål" },
        { code: "ru", label: "русский" },
        { code: "es", label: "Español" },
        { code: "ja", label: "日本語" },
        { code: "vi", label: "Tiếng Việt" },
        { code: "th", label: "ภาษาไทย" },
        { code: "ko", label: "한국어" },
        { code: "hu", label: "Magyar" },
        { code: "nl", label: "Nederlands" },
        { code: "sv", label: "Svenska" },
        { code: "tr", label: "Türkçe" },
        { code: "uk", label: "Українська" },
        { code: "zh-TW", label: "繁體中文" },
        { code: "pt", label: "Português" },
        { code: "pt-BR", label: "Português do Brasil" },
        { code: "el", label: "Ελληνικά" },
        { code: "it", label: "Italiano" },
        { code: "hi", label: "हिन्दी" },
        { code: "pl", label: "Język polski" },
        { code: "cs", label: "Čeština" },
        { code: "he", label: "עברית" },
        { code: "ckb", label: "کوردیی ناوەندی" },
        { code: "lt", label: "Lietuvių" },
        { code: "et", label: "Eesti" },
        { code: "bg", label: "Български" },
        { code: "eo", label: "Esperanto" },
        { code: "ta", label: "தமிழ்" }
    ]
    readonly property var anchorKeys: ["tl", "tc", "tr", "bl", "bc", "br"]
    // ---- 设计稿里 Theme 之外的几个派生色 ----
    readonly property color barFill: "#121820"        // Tab 条、小按钮的底
    readonly property color selectedFill: "#173439"   // 选中态底
    readonly property color selectedLine: "#4B959A"   // 选中态描边
    readonly property color tableHeadFill: "#131A22"  // 表头、隐藏行
    readonly property color rowFill: "#161B22"        // 列表行
    readonly property color hoverFill: "#213744"      // 图标按钮 hover
    readonly property color iconLine: "#709296"       // 位置小图标描边
    readonly property color gripFill: "#6B858D"       // 拖拽把手

    // ---- 尺寸（设计稿：Tab 34、控件 31~33、行 11px 内边距）----
    readonly property int gap: 14
    readonly property int controlHeight: 32
    readonly property int fieldHeight: 32
    readonly property int orderRowHeight: 48
    readonly property int tabBarHeight: 42
    readonly property int tabHeight: 34
    readonly property int toolbarHeight: 48
    readonly property int headHeight: 30
    // 列表区宽度 = 面板宽 - 两侧描边 - 两侧内边距（面板本身让出了投影位）
    readonly property real listWidth: Math.max(0, width - Theme.shadowOffset - 2 - Theme.spaceLg * 2)
    readonly property bool stacked: listWidth < 640
    // 三列比例 1 : 1 : .78（设计稿 .name-grid）
    readonly property real col1: Math.floor((listWidth - gap * 2) / 2.78)
    readonly property real col2: col1
    readonly property real col3: Math.max(0, listWidth - col1 * 2 - gap * 2)
    // 顺序行中间那列：总宽减去显隐 26、把手 16、上/下 54、三段间距 24
    readonly property real orderCopyWidth: Math.max(120, listWidth - 120)

    // 显示位置页没有列表，面板按内容收口：Tab 条 + 工具栏 + 上留白 16 + 两行 34px 位置按钮 + 下留白 16
    readonly property real positionPanelHeight: tabBarHeight + toolbarHeight + Theme.spaceLg + 34 * 2 + 7 + Theme.spaceLg

    // ---- 数据 ----
    function isNameMap(value) {
        return value !== null && typeof value === "object" && !Array.isArray(value)
    }

    function refreshFromPrefs() {
        try {
            var names = JSON.parse(StreamingPreferences.perfStatsNames || "{}")
            overrides = isNameMap(names) ? names : ({})
        }
        catch (e) {
            overrides = ({})
        }

        // 顺序与 C++ 侧 resolveOrder 一致：丢掉未知 id，缺的按目录顺序补在后面
        var defaults = PerfStatsCatalog.metricIds()
        var parsed = []
        try {
            var order = JSON.parse(StreamingPreferences.perfStatsOrder || "[]")
            parsed = Array.isArray(order) ? order : []
        }
        catch (e) {
            parsed = []
        }
        var normalized = []
        for (var i = 0; i < parsed.length; ++i) {
            if (defaults.indexOf(parsed[i]) >= 0 && normalized.indexOf(parsed[i]) < 0) {
                normalized.push(parsed[i])
            }
        }
        for (var j = 0; j < defaults.length; ++j) {
            if (normalized.indexOf(defaults[j]) < 0) {
                normalized.push(defaults[j])
            }
        }
        orderList = normalized

        try {
            var hidden = JSON.parse(StreamingPreferences.perfStatsHidden || "[]")
            hiddenList = Array.isArray(hidden) ? hidden : []
        }
        catch (e) {
            hiddenList = []
        }
    }

    function persist() {
        StreamingPreferences.perfStatsOrder = JSON.stringify(orderList)
        StreamingPreferences.perfStatsHidden = JSON.stringify(hiddenList)
        StreamingPreferences.perfStatsNames = JSON.stringify(overrides)
    }

    function nameValue(metricId, field) {
        var lang = overrides[editingLanguage]
        var item = lang ? lang[metricId] : null
        if (item && typeof item[field] === "string") {
            return item[field]
        }
        return PerfStatsCatalog.defaultName(metricId, editingLanguage, field === "short")
    }

    function hasNameOverride(metricId, field) {
        var lang = overrides[editingLanguage]
        return !!(lang && lang[metricId] && typeof lang[metricId][field] === "string")
    }

    function setNameOverride(metricId, field, value) {
        var root = JSON.parse(JSON.stringify(overrides || {}))
        var defaultValue = PerfStatsCatalog.defaultName(metricId, editingLanguage, field === "short")
        if (!isNameMap(root[editingLanguage])) {
            root[editingLanguage] = {}
        }
        if (!isNameMap(root[editingLanguage][metricId])) {
            root[editingLanguage][metricId] = {}
        }
        if (value === defaultValue) {
            delete root[editingLanguage][metricId][field]
            if (Object.keys(root[editingLanguage][metricId]).length === 0) {
                delete root[editingLanguage][metricId]
            }
            if (Object.keys(root[editingLanguage]).length === 0) {
                delete root[editingLanguage]
            }
        }
        else {
            // 空串也保留：用户正在清空重打，不能让输入框立刻弹回默认值
            root[editingLanguage][metricId][field] = value
        }
        overrides = root
        persist()
    }

    function resetNameOverride(metricId, field) {
        setNameOverride(metricId, field,
                        PerfStatsCatalog.defaultName(metricId, editingLanguage, field === "short"))
    }

    // 输入框失焦或回车时的提交：空白输入存成明确的空覆盖（统计条只显示数值），
    // 想恢复默认名用旁边的重置按钮。
    function commitName(metricId, field, value) {
        setNameOverride(metricId, field, value.trim())
    }

    function isHidden(metricId) {
        return hiddenList.indexOf(metricId) >= 0
    }

    function setMetricHidden(metricId, hidden) {
        var list = hiddenList.slice()
        var pos = list.indexOf(metricId)
        if (hidden && pos < 0) {
            list.push(metricId)
        }
        else if (!hidden && pos >= 0) {
            list.splice(pos, 1)
        }
        else {
            return
        }
        hiddenList = list
        persist()
    }

    // 把 from 位置的指标挪到 to 位置
    function moveMetric(from, to, focusControl) {
        if (from === to || from < 0 || to < 0 || from >= orderList.length || to >= orderList.length) {
            return
        }
        var list = orderList.slice()
        list.splice(to, 0, list.splice(from, 1)[0])
        orderList = list
        persist()
        if (focusControl) {
            var metricId = list[to]
            Qt.callLater(function() {
                var row = orderRepeater.itemAt(editor.orderList.indexOf(metricId))
                if (!row) {
                    return
                }
                var controls = editor.findChildByObjectName(row, focusControl)
                // 移到顶/底后原方向的按钮会禁用，焦点改落到另一方向的按钮，
                // 键盘和手柄可以继续从挪动后的那一行调整。
                if (controls && !controls.enabled) {
                    var opposite = focusControl === "moveUpButton" ? "moveDownButton" : "moveUpButton"
                    controls = editor.findChildByObjectName(row, opposite)
                }
                if (controls && controls.enabled) {
                    controls.forceActiveFocus(Qt.OtherFocusReason)
                }
            })
        }
    }

    function findChildByObjectName(item, name) {
        if (!item) return null
        if (item.objectName === name) return item
        if (item.children) {
            for (var i = 0; i < item.children.length; ++i) {
                var found = findChildByObjectName(item.children[i], name)
                if (found) return found
            }
        }
        return null
    }

    function resetOrder() {
        orderList = PerfStatsCatalog.metricIds()
        hiddenList = []
        persist()
    }

    function resetAllNames() {
        overrides = ({})
        persist()
    }

    function setLayout(layout) {
        StreamingPreferences.perfStatsLayout = layout
    }

    function setAnchor(key) {
        StreamingPreferences.perfStatsAnchor = key
    }

    function toolbarAction(action) {
        if (action === "resetNames") {
            confirmDialog.mode = "names"
            confirmDialog.open()
        }
        else if (action === "resetOrder") {
            confirmDialog.mode = "order"
            confirmDialog.open()
        }
        else if (action === "viewConfig") {
            configDialog.open()
        }
    }

    function anchorLabel(key) {
        if (key === "tl") return qsTr("Top left")
        if (key === "tc") return qsTr("Top center")
        if (key === "tr") return qsTr("Top right")
        if (key === "bl") return qsTr("Bottom left")
        if (key === "bc") return qsTr("Bottom center")
        return qsTr("Bottom right")
    }

    // 下拉框显示的文字：按设置值（"auto" 或语言代码）查列表
    function languageLabel(setting) {
        for (var i = 0; i < languageOptions.length; ++i) {
            if (languageOptions[i].code === setting) {
                return languageOptions[i].label
            }
        }
        return languageOptions[0].label
    }

    function languageIndex(setting) {
        for (var i = 0; i < languageOptions.length; ++i) {
            if (languageOptions[i].code === setting) {
                return i
            }
        }
        return 0
    }

    function selectLanguage(index) {
        if (index >= 0 && index < languageOptions.length) {
            StreamingPreferences.perfStatsLanguage = languageOptions[index].code
        }
    }

    // 统计条语言改动、客户端语言改动都会改变正在编辑的语言
    function syncEditingLanguage() {
        editingLanguage = PerfStatsCatalog.resolveLanguage(StreamingPreferences.perfStatsLanguage)
    }

    // 「查看配置文件」展示的是 Moonlight.ini 里这项功能的全部键值。打开对话框时现算。
    function configText() {
        return ["showperfoverlay=" + StreamingPreferences.showPerformanceOverlay,
                "perfstats.compact=" + StreamingPreferences.perfStatsCompact,
                "perfstats.language=" + StreamingPreferences.perfStatsLanguage,
                "perfstats.anchor=" + StreamingPreferences.perfStatsAnchor,
                "perfstats.layout=" + StreamingPreferences.perfStatsLayout,
                "perfstats.order=" + JSON.stringify(orderList),
                "perfstats.hidden=" + JSON.stringify(hiddenList),
                "perfstats.names=" + JSON.stringify(overrides)].join("\n")
    }

    // 列表里的控件拿到焦点时（Tab / 手柄）把它滚进视野
    function ensureVisible(flick, item) {
        if (!flick || !item) {
            return
        }
        var node = item
        while (node && node !== flick.contentItem) {
            node = node.parent
        }
        if (node !== flick.contentItem) {
            return
        }
        var pos = item.mapToItem(flick.contentItem, 0, 0)
        var margin = Theme.spaceSm
        if (pos.y - margin < flick.contentY) {
            flick.contentY = Math.max(0, pos.y - margin)
        }
        else if (pos.y + item.height + margin > flick.contentY + flick.height) {
            flick.contentY = Math.min(Math.max(0, flick.contentHeight - flick.height),
                                      pos.y + item.height + margin - flick.height)
        }
    }

    // 对话框关掉后把焦点交还给面板：外壳默认把焦点给 StackView，那会落到隐藏的分类栏上
    function focusPanel() {
        var target = settingsPanel.nextItemInFocusChain(true)
        if (target) {
            target.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    Component.onCompleted: {
        refreshFromPrefs()
        syncEditingLanguage()
    }

    // 设为「自动」时客户端语言一变，正在编辑的语言也要跟着变
    Connections {
        target: StreamingPreferences
        function onPerfStatsLanguageChanged() { editor.syncEditingLanguage() }
        function onLanguageChanged() {
            editor.syncEditingLanguage()
        }
    }

    // ---- 对话框 ----
    // 应用没有装载 Qt 自带的标准按钮翻译，所以按钮文字都自己写。
    NavigableDialog {
        id: confirmDialog
        // names：全部名称恢复默认；order：恢复默认顺序并显示全部指标
        property string mode: "order"

        title: qsTr("Restore defaults?")
        modal: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        standardButtons: Dialog.NoButton

        contentItem: Item {
            implicitWidth: 400
            implicitHeight: confirmText.implicitHeight

            Text {
                id: confirmText
                anchors {
                    left: parent.left
                    right: parent.right
                }
                wrapMode: Text.WordWrap
                color: Theme.textSettingsSubtitle
                font.family: Theme.fontSans
                font.pointSize: Theme.fontRowTitle
                text: confirmDialog.mode === "names"
                      ? qsTr("Reset metric name edits in every language?")
                      : qsTr("Restore the default metric order and make all metrics visible?")
            }
        }

        footer: Item {
            implicitHeight: confirmButtons.height + Theme.spaceLg
            Row {
                id: confirmButtons
                anchors {
                    right: parent.right
                    bottom: parent.bottom
                    rightMargin: Theme.spaceXl
                }
                spacing: Theme.spaceSm
                PerfStatsFlatButton {
                    text: qsTr("Cancel")
                    onClicked: confirmDialog.reject()
                }
                PerfStatsFlatButton {
                    text: qsTr("Restore defaults")
                    warn: true
                    onClicked: confirmDialog.accept()
                }
            }
        }

        onAccepted: {
            if (mode === "names") {
                editor.resetAllNames()
            }
            else {
                editor.resetOrder()
            }
        }
        onClosed: editor.focusPanel()
    }

    NavigableDialog {
        id: configDialog
        title: qsTr("Performance stats configuration")
        modal: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        standardButtons: Dialog.NoButton
        onAboutToShow: configTextItem.text = "Moonlight.ini\n\n" + editor.configText()

        contentItem: Rectangle {
            implicitWidth: Math.min(640, (Overlay.overlay ? Overlay.overlay.width : 800) - 160)
            implicitHeight: 360
            color: "#0B1420"
            border.width: 1
            border.color: "#2D4250"

            Flickable {
                anchors.fill: parent
                anchors.margins: Theme.spaceMd
                contentWidth: width
                contentHeight: configTextItem.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                Text {
                    id: configTextItem
                    width: parent.width
                    text: ""
                    color: "#D8E9DF"
                    font.family: Theme.fontMono
                    font.pointSize: Theme.fontBody
                    wrapMode: Text.WrapAnywhere
                }

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                    padding: 0
                    contentItem: Rectangle { implicitWidth: 6; color: Theme.lineStrong }
                    background: Rectangle { implicitWidth: 6; color: editor.barFill }
                }
            }
        }

        footer: Item {
            implicitHeight: configClose.height + Theme.spaceLg
            PerfStatsFlatButton {
                id: configClose
                anchors {
                    right: parent.right
                    bottom: parent.bottom
                    rightMargin: Theme.spaceXl
                }
                text: qsTr("Close")
                onClicked: configDialog.close()
            }
        }

        onClosed: editor.focusPanel()
    }

    // ---- 版面 ----
    Column {
        id: layout
        anchors.fill: parent
        spacing: Theme.spaceMd

        // ---- 设置面板 ----
        Item {
            width: parent.width
            height: parent.height

            Panel {
                id: settingsPanel
                width: parent.width - Theme.shadowOffset
                height: (selectedTab === 2 ? Math.min(positionPanelHeight, parent.height)
                    : parent.height) - Theme.shadowOffset
                fill: Theme.surface
                borderColor: Theme.line
                // 粗条在内容之上自己画：Tab 条和列表要铺满面板宽度，不能被粗条挤窄
                accentBarWidth: 0

                Column {
                    id: panelContent
                    anchors.fill: parent

                    // ---- Tab 条 ----
                    Rectangle {
                        width: parent.width
                        height: editor.tabBarHeight
                        color: editor.barFill

                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width
                            height: 1
                            color: Theme.line
                        }

                        Row {
                            x: Theme.spaceXs
                            y: Theme.spaceXs
                            spacing: Theme.spaceSm

                            Repeater {
                                model: [qsTr("Metric names"), qsTr("Metric order"), qsTr("Position")]

                                delegate: Rectangle {
                                    id: tab
                                    readonly property bool selected: editor.selectedTab === index

                                    width: tabLabel.implicitWidth + 26
                                    height: editor.tabHeight
                                    activeFocusOnTab: true
                                    color: selected ? editor.selectedFill
                                                    : (tabHover.containsMouse ? Theme.surface2 : "transparent")
                                    Behavior on color { ColorAnimation { duration: Theme.durFast } }

                                    // 选中指示条压到 Tab 条底部那根分隔线上
                                    Rectangle {
                                        visible: tab.selected
                                        anchors.bottom: parent.bottom
                                        anchors.bottomMargin: -5
                                        width: parent.width
                                        height: 2
                                        color: Theme.accent
                                    }

                                    // 焦点外框
                                    Rectangle {
                                        anchors.fill: parent
                                        anchors.margins: -2
                                        color: "transparent"
                                        border.width: 2
                                        border.color: Theme.accentStrong
                                        visible: tab.activeFocus
                                    }

                                    Text {
                                        id: tabLabel
                                        anchors.centerIn: parent
                                        text: modelData
                                        color: tab.selected ? Theme.accent : Theme.textDim
                                        font.family: Theme.fontSans
                                        font.pointSize: Theme.fontBody
                                        font.weight: Font.DemiBold
                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                    }

                                    MouseArea {
                                        id: tabHover
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: editor.selectedTab = index
                                    }

                                    Keys.onReturnPressed: function(event) { editor.selectedTab = index; event.accepted = true }
                                    Keys.onEnterPressed: function(event) { editor.selectedTab = index; event.accepted = true }
                                    Keys.onSpacePressed: function(event) { editor.selectedTab = index; event.accepted = true }
                                }
                            }
                        }
                    }

                    // ---- Tab 1：指标设置 ----
                    Column {
                        width: parent.width
                        visible: editor.selectedTab === 0

                        // 工具栏：语言下拉在左，恢复默认 / 查看配置在右
                        Item {
                            id: namesToolbar
                            width: parent.width
                            height: editor.stacked ? 88 : editor.toolbarHeight

                            Rectangle {
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 1
                                color: Theme.line
                            }

                            // 语言标签 + 统计条语言下拉（设计稿 .toolbar select：扁平方框 + 弹出面板），
                            // 选中的语言也是下表正在编辑的语言
                            Row {
                                id: languageRow
                                x: Theme.spaceLg
                                y: editor.stacked ? 8 : (editor.toolbarHeight - editor.controlHeight) / 2
                                spacing: Theme.spaceSm

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Language")
                                    color: Theme.textDim
                                    font.family: Theme.fontSans
                                    font.pointSize: Theme.fontBody
                                }

                                Rectangle {
                                    id: languageBox
                                    width: 236
                                    height: editor.controlHeight
                                    activeFocusOnTab: true
                                    readonly property int currentIndex: editor.languageIndex(StreamingPreferences.perfStatsLanguage)
                                    color: languageHover.containsMouse ? Theme.surface : Theme.surface2
                                    border.width: languageBox.activeFocus ? 2 : 1
                                    border.color: languageBox.activeFocus ? Theme.accentStrong
                                              : (languageHover.containsMouse ? Theme.accent : Theme.lineStrong)
                                    Behavior on border.color { ColorAnimation { duration: Theme.durFast } }

                                    Text {
                                        anchors {
                                            left: parent.left
                                            leftMargin: Theme.spaceSm
                                            right: parent.right
                                            rightMargin: 24
                                            verticalCenter: parent.verticalCenter
                                        }
                                        text: editor.languageLabel(StreamingPreferences.perfStatsLanguage)
                                        color: Theme.text
                                        font.family: Theme.fontSans
                                        font.pointSize: Theme.fontBody
                                        elide: Text.ElideRight
                                    }

                                    // 向下的折角
                                    Item {
                                        anchors.right: parent.right
                                        anchors.rightMargin: 9
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 9
                                        height: 6
                                        Rectangle {
                                            x: 0.75
                                            y: 0.25
                                            width: 5.3
                                            height: 1.5
                                            rotation: 45
                                            transformOrigin: Item.Left
                                            color: Theme.textDim
                                        }
                                        Rectangle {
                                            x: 4.5
                                            y: 4
                                            width: 5.3
                                            height: 1.5
                                            rotation: -45
                                            transformOrigin: Item.Left
                                            color: Theme.textDim
                                        }
                                    }

                                    MouseArea {
                                        id: languageHover
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: languagePopup.open()
                                    }

                                    Keys.onReturnPressed: function(event) { languagePopup.open(); event.accepted = true }
                                    Keys.onEnterPressed: function(event) { languagePopup.open(); event.accepted = true }
                                    Keys.onSpacePressed: function(event) { languagePopup.open(); event.accepted = true }

                                    Popup {
                                        id: languagePopup
                                        y: languageBox.height + Theme.spaceSm
                                        width: Math.max(languageBox.width, 260)
                                        height: Math.min(editor.languageOptions.length * editor.controlHeight + 2, 326)
                                        padding: 1
                                        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

                                        // 展开期间挂起 UI 导航模式，让上下键回到真正的方向键
                                        onAboutToShow: {
                                            SdlGamepadKeyNavigation.suspendUiNavMode()
                                            // 方向键会改掉 ListView.currentIndex 并断开绑定，
                                            // 每次展开都从已保存的语言开始。
                                            languageList.currentIndex = languageBox.currentIndex
                                            Qt.callLater(function() { languageList.forceActiveFocus() })
                                        }
                                        onClosed: {
                                            SdlGamepadKeyNavigation.resumeUiNavMode()
                                            languageBox.forceActiveFocus()
                                        }

                                        background: Panel {
                                            fill: Theme.surface
                                            borderColor: Theme.line
                                        }

                                        contentItem: ListView {
                                            id: languageList
                                            clip: true
                                            model: editor.languageOptions
                                            currentIndex: languageBox.currentIndex
                                            boundsBehavior: Flickable.StopAtBounds
                                            boundsMovement: Flickable.StopAtBounds

                                            ScrollBar.vertical: ScrollBar {
                                                policy: ScrollBar.AsNeeded
                                                padding: 0
                                                contentItem: Rectangle { implicitWidth: 6; color: Theme.lineStrong }
                                                background: Rectangle { implicitWidth: 6; color: editor.barFill }
                                            }

                                            delegate: Rectangle {
                                                // current：已保存的语言（左侧 accent 粗条）
                                                // navigated：方向键当前停留的行（底色）
                                                readonly property bool current: languageBox.currentIndex === index
                                                readonly property bool navigated: ListView.isCurrentItem

                                                width: languageList.width
                                                height: editor.controlHeight
                                                color: itemHover.containsMouse ? Theme.surface2
                                                     : (navigated || current ? editor.selectedFill : "transparent")

                                                // 当前值左侧一条 accent 粗条
                                                Rectangle {
                                                    anchors {
                                                        left: parent.left
                                                        top: parent.top
                                                        bottom: parent.bottom
                                                    }
                                                    width: parent.current ? Theme.accentBar : 0
                                                    color: Theme.accent
                                                }

                                                Text {
                                                    anchors {
                                                        left: parent.left
                                                        leftMargin: Theme.spaceMd
                                                        right: parent.right
                                                        rightMargin: Theme.spaceSm
                                                        verticalCenter: parent.verticalCenter
                                                    }
                                                    text: modelData.label
                                                    color: (parent.current || parent.navigated) ? Theme.accent : Theme.text
                                                    font.family: Theme.fontSans
                                                    font.pointSize: Theme.fontBody
                                                    elide: Text.ElideRight
                                                }

                                                MouseArea {
                                                    id: itemHover
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: {
                                                        editor.selectLanguage(index)
                                                        languagePopup.close()
                                                    }
                                                }
                                            }

                                            Keys.onReturnPressed: function(event) {
                                                editor.selectLanguage(currentIndex)
                                                languagePopup.close()
                                                event.accepted = true
                                            }
                                            Keys.onEnterPressed: function(event) {
                                                editor.selectLanguage(currentIndex)
                                                languagePopup.close()
                                                event.accepted = true
                                            }
                                        }
                                    }
                                }

                            }

                            // 恢复默认 / 查看配置紧跟在语言下拉后面，都靠左
                            Row {
                                x: editor.stacked ? Theme.spaceLg : languageRow.x + languageRow.width + Theme.spaceMd
                                y: editor.stacked ? 48 : (editor.toolbarHeight - editor.controlHeight) / 2
                                spacing: Theme.spaceSm

                                Repeater {
                                    model: [{ label: qsTr("Reset all names"), warn: true, action: "resetNames" },
                                            { label: qsTr("View configuration"), warn: false, action: "viewConfig" }]

                                    delegate: PerfStatsFlatButton {
                                        readonly property string action: modelData.action
                                        text: modelData.label
                                        warn: modelData.warn
                                        onClicked: editor.toolbarAction(action)
                                    }
                                }
                            }
                        }

                        // 表头：指标 | 完整显示名称 | 精简名称
                        Rectangle {
                            id: namesHeader
                            width: parent.width
                            height: editor.stacked ? 0 : editor.headHeight
                            visible: !editor.stacked
                            color: editor.tableHeadFill

                            Row {
                                x: Theme.spaceLg
                                spacing: editor.gap
                                anchors.verticalCenter: parent.verticalCenter

                                Repeater {
                                    model: [qsTr("Metric"), qsTr("Full display name"), qsTr("Compact name")]

                                    delegate: Text {
                                        width: index === 0 ? editor.col1 : (index === 1 ? editor.col2 : editor.col3)
                                        text: modelData
                                        color: Theme.textDim
                                        font.family: Theme.fontSans
                                        font.pointSize: Theme.fontBody
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            Rectangle {
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 1
                                color: Theme.line
                            }
                        }

                        // 列表在面板内部滚动，页面本身不动
                        Flickable {
                            id: namesFlick
                            width: parent.width
                            height: Math.max(editor.fieldHeight + 16,
                                             panelContent.height - namesToolbar.height - namesHeader.height - Theme.spaceLg)
                            contentWidth: width
                            // 列表底部留一段空白，滚到底时最后一行不贴着面板边
                            contentHeight: namesRows.height + Theme.spaceLg
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds

                            Column {
                                id: namesRows
                                width: parent.width

                                Repeater {
                                    model: editor.orderList

                                    delegate: Rectangle {
                                        id: nameRow
                                        readonly property string metricId: modelData

                                        width: parent.width
                                        height: nameGrid.implicitHeight + 16
                                        color: nameHover.hovered ? Theme.surface2 : editor.rowFill
                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }

                                        HoverHandler { id: nameHover }

                                        Rectangle {
                                            anchors.bottom: parent.bottom
                                            width: parent.width
                                            height: 1
                                            color: Theme.line
                                        }

                                        // 宽时三列一行，窄时三列竖排
                                        Grid {
                                            id: nameGrid
                                            x: Theme.spaceLg
                                            y: 8
                                            columns: editor.stacked ? 1 : 3
                                            columnSpacing: editor.gap
                                            rowSpacing: Theme.spaceSm
                                            verticalItemAlignment: Grid.AlignVCenter

                                            Column {
                                                width: editor.stacked ? editor.listWidth : editor.col1
                                                spacing: 2

                                                Text {
                                                    width: parent.width
                                                    text: PerfStatsCatalog.defaultName(nameRow.metricId, editor.editingLanguage, false)
                                                    color: Theme.text
                                                    font.family: Theme.fontSans
                                                    font.pointSize: Theme.fontBody
                                                    font.weight: Font.DemiBold
                                                    elide: Text.ElideRight
                                                }

                                                Text {
                                                    width: parent.width
                                                    text: PerfStatsCatalog.description(nameRow.metricId, editor.editingLanguage)
                                                    color: Theme.textDim
                                                    font.family: Theme.fontSans
                                                    font.pointSize: Theme.fontBody
                                                    elide: Text.ElideRight
                                                }
                                            }

                                            Repeater {
                                                model: ["full", "short"]

                                                delegate: Item {
                                                    width: editor.stacked ? editor.listWidth : (index === 0 ? editor.col2 : editor.col3)
                                                    height: editor.fieldHeight
                                                    readonly property bool overridden: editor.hasNameOverride(nameRow.metricId, modelData)

                                                    // 设计稿 .fieldbox input：surface2 底、line2 描边、聚焦 2px accent2
                                                    TextField {
                                                        id: nameField
                                                        clip: true
                                                        anchors.fill: parent
                                                        // 关掉 FluentWinUI3 的圆角焦点环，焦点由背景的 2px 描边表达
                                                        readonly property Item __focusFrameTarget: null
                                                        color: Theme.text
                                                        placeholderTextColor: Theme.textFaint
                                                        selectByMouse: true
                                                        font.family: Theme.fontSans
                                                        font.pointSize: Theme.fontBody
                                                        leftPadding: Theme.spaceSm
                                                        rightPadding: 34
                                                        topPadding: 0
                                                        bottomPadding: 0
                                                        verticalAlignment: Text.AlignVCenter

                                                        // 外部值（语言切换、重置）只在没有焦点时同步到输入框，
                                                        // 正在输入时回写会让光标跳位
                                                        property string externalText: editor.nameValue(nameRow.metricId, modelData)
                                                        Component.onCompleted: text = externalText
                                                        onExternalTextChanged: {
                                                            if (!activeFocus) {
                                                                text = externalText
                                                            }
                                                        }
                                                        onActiveFocusChanged: {
                                                            if (!activeFocus) {
                                                                text = externalText
                                                            }
                                                        }
                                                        onTextEdited: editor.setNameOverride(nameRow.metricId, modelData, text)
                                                        onEditingFinished: {
                                                            editor.commitName(nameRow.metricId, modelData, text)
                                                            text = externalText
                                                        }

                                                        // 手柄 X 呼出屏幕键盘（同 HardTextField）
                                                        Keys.onMenuPressed: function(event) {
                                                            if (typeof window !== "undefined" && window.gamepadOsk !== null &&
                                                                    SdlGamepadKeyNavigation.gamepadUiNavigationEnabled() &&
                                                                    SdlGamepadKeyNavigation.getConnectedGamepads() > 0) {
                                                                window.gamepadOsk.openFor(nameField)
                                                            }
                                                            else {
                                                                event.accepted = false
                                                            }
                                                        }

                                                        background: Rectangle {
                                                            color: nameField.activeFocus ? "#242A33" : Theme.surface2
                                                            border.width: nameField.activeFocus ? 2 : 1
                                                            border.color: nameField.activeFocus ? Theme.accentStrong
                                                                      : parent.overridden ? Theme.accent
                                                                      : (nameField.hovered ? "#52656F" : Theme.lineStrong)
                                                            Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
                                                        }
                                                    }

                                                    // 重置：始终可见；这一格有自定义值时点亮（同顺序页的眼睛按钮），
                                                    // 没有自定义值时变淡且不参与 Tab
                                                    Rectangle {
                                                        id: resetButton
                                                        enabled: parent.overridden
                                                        anchors.right: parent.right
                                                        anchors.rightMargin: 1
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        width: 28
                                                        height: editor.fieldHeight - 2
                                                        activeFocusOnTab: true
                                                        opacity: parent.overridden ? 1 : 0.45
                                                        color: !parent.overridden ? "transparent"
                                                               : resetHover.containsMouse ? editor.hoverFill : editor.selectedFill
                                                        border.width: parent.overridden ? 1 : 0
                                                        border.color: resetHover.containsMouse ? Theme.accent : editor.selectedLine
                                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                                        Behavior on border.color { ColorAnimation { duration: Theme.durFast } }

                                                        Text {
                                                            anchors.centerIn: parent
                                                            text: "\u21BA"
                                                            color: resetHover.containsMouse ? Theme.accent
                                                                   : (parent.parent.overridden ? Theme.text : Theme.textFaint)
                                                            font.family: Theme.fontSans
                                                            font.pointSize: Theme.fontBody
                                                            font.weight: Font.DemiBold
                                                            Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                                        }

                                                        // 焦点外框
                                                        Rectangle {
                                                            anchors.fill: parent
                                                            anchors.margins: -2
                                                            color: "transparent"
                                                            border.width: 2
                                                            border.color: Theme.accentStrong
                                                            visible: resetButton.activeFocus
                                                        }

                                                        MouseArea {
                                                            id: resetHover
                                                            anchors.fill: parent
                                                            hoverEnabled: true
                                                            cursorShape: Qt.PointingHandCursor
                                                            onClicked: {
                                                                editor.resetNameOverride(nameRow.metricId, modelData)
                                                                nameField.text = nameField.externalText
                                                            }
                                                        }

                                                        Accessible.name: qsTr("Reset")
                                                        Keys.onReturnPressed: function(event) { editor.resetNameOverride(nameRow.metricId, modelData); event.accepted = true }
                                                        Keys.onEnterPressed: function(event) { editor.resetNameOverride(nameRow.metricId, modelData); event.accepted = true }
                                                        Keys.onSpacePressed: function(event) { editor.resetNameOverride(nameRow.metricId, modelData); event.accepted = true }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                                padding: 0
                                contentItem: Rectangle { implicitWidth: 6; color: Theme.lineStrong }
                                background: Rectangle { implicitWidth: 6; color: editor.barFill }
                            }
                            Window.onActiveFocusItemChanged: editor.ensureVisible(namesFlick, Window.activeFocusItem)
                        }
                    }

                    // ---- Tab 2：指标顺序 ----
                    Column {
                        width: parent.width
                        visible: editor.selectedTab === 1

                        Item {
                            id: orderToolbar
                            width: parent.width
                            height: editor.toolbarHeight

                            Rectangle {
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 1
                                color: Theme.line
                            }

                            Row {
                                x: Theme.spaceLg
                                y: (editor.toolbarHeight - editor.controlHeight) / 2
                                spacing: Theme.spaceSm

                                Repeater {
                                    model: [{ label: qsTr("Restore defaults"), warn: true, action: "resetOrder" }]

                                    delegate: PerfStatsFlatButton {
                                        readonly property string action: modelData.action
                                        text: modelData.label
                                        warn: modelData.warn
                                        onClicked: editor.toolbarAction(action)
                                    }
                                }
                            }
                        }

                        // 表头：可见 | 指标顺序
                        Rectangle {
                            id: orderHeader
                            width: parent.width
                            height: editor.stacked ? 0 : editor.headHeight
                            visible: !editor.stacked
                            color: editor.tableHeadFill

                            // 表头对齐行内的列：眼睛 26 + 间距之后是名称列
                            Text {
                                id: visibleHeader
                                x: Theme.spaceLg
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Visible")
                                color: Theme.textDim
                                font.family: Theme.fontSans
                                font.pointSize: Theme.fontBody
                            }
                            Text {
                                // 「可见」比眼睛列宽时（如英文）让出位置，避免两个表头叠在一起
                                x: Math.max(Theme.spaceLg + 26 + Theme.spaceSm,
                                            visibleHeader.x + visibleHeader.implicitWidth + Theme.spaceSm)
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Metric order")
                                color: Theme.textDim
                                font.family: Theme.fontSans
                                font.pointSize: Theme.fontBody
                            }

                            Rectangle {
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 1
                                color: Theme.line
                            }
                        }

                        // 列表在面板内部滚动，页面本身不动
                        Flickable {
                            id: orderFlick
                            width: parent.width
                            height: Math.max(editor.orderRowHeight,
                                             panelContent.height - orderToolbar.height - orderHeader.height - Theme.spaceLg)
                            contentWidth: width
                            contentHeight: orderRows.height + Theme.spaceLg
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds

                            Column {
                                id: orderRows
                                width: parent.width

                                Repeater {
                                    id: orderRepeater
                                    model: editor.orderList

                                    delegate: Rectangle {
                                        id: orderRow
                                        readonly property string metricId: modelData
                                        // 嵌套 Repeater 里的 index 是内层下标，行号要用这个
                                        readonly property int rowIndex: index
                                        readonly property bool metricHidden: editor.isHidden(metricId)
                                        readonly property bool dragging: editor.dragSourceIndex === index
                                        // 插入位落在本行之前 / 之后
                                        readonly property bool dropAbove: editor.dragSourceIndex > index && editor.dragTargetIndex === index
                                        readonly property bool dropBelow: editor.dragSourceIndex >= 0 && editor.dragSourceIndex < index && editor.dragTargetIndex === index

                                        width: parent.width
                                        height: editor.orderRowHeight
                                        z: dragging ? 2 : 0
                                        opacity: dragging ? 0.55 : 1
                                        color: metricHidden ? editor.tableHeadFill
                                           : orderHover.hovered ? Theme.surface2 : editor.rowFill
                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }

                                        HoverHandler { id: orderHover }

                                        // 整行都是拖拽区域；显隐、上移下移按钮在它上面各自接管点击。
                                        // 触摸屏合成的鼠标事件不接管，留给 Flickable 滚动列表。
                                        MouseArea {
                                            anchors.fill: parent
                                            preventStealing: true
                                            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                            drag.target: orderRow
                                            drag.axis: Drag.YAxis
                                            drag.minimumY: 0
                                            drag.maximumY: orderRows.height - orderRow.height
                                            drag.smoothed: false

                                            onPressed: function(mouse) {
                                                if (mouse.source !== Qt.MouseEventNotSynthesized) {
                                                    mouse.accepted = false
                                                    return
                                                }
                                                editor.dragSourceIndex = index
                                                editor.dragTargetIndex = -1
                                            }
                                            onPositionChanged: {
                                                if (!pressed) {
                                                    return
                                                }
                                                var slot = Math.round(orderRow.y / orderRow.height)
                                                editor.dragTargetIndex = Math.max(0, Math.min(editor.orderList.length - 1, slot))
                                                // 拖到列表上下边缘时自动滚动
                                                var viewY = orderRow.mapToItem(orderFlick, 0, 0).y
                                                if (viewY < 8) {
                                                    orderFlick.contentY = Math.max(0, orderFlick.contentY - 6)
                                                }
                                                else if (viewY + orderRow.height > orderFlick.height - 8) {
                                                    orderFlick.contentY = Math.min(Math.max(0, orderFlick.contentHeight - orderFlick.height),
                                                                                  orderFlick.contentY + 6)
                                                }
                                            }
                                            onReleased: {
                                                // 先清拖拽状态再改模型：moveMetric 会让 Repeater 重建所有行
                                                var from = index
                                                var to = editor.dragTargetIndex
                                                editor.dragSourceIndex = -1
                                                editor.dragTargetIndex = -1
                                                orderRow.y = orderRow.rowIndex * orderRow.height
                                                if (to >= 0 && to !== from) {
                                                    editor.moveMetric(from, to)
                                                }
                                            }
                                            onCanceled: {
                                                editor.dragSourceIndex = -1
                                                editor.dragTargetIndex = -1
                                                orderRow.y = orderRow.rowIndex * orderRow.height
                                            }
                                        }

                                        Rectangle {
                                            anchors.bottom: parent.bottom
                                            width: parent.width
                                            height: 1
                                            color: Theme.line
                                        }

                                        Rectangle {
                                            visible: orderRow.dropAbove
                                            anchors.top: parent.top
                                            width: parent.width
                                            height: 2
                                            color: Theme.accent
                                        }

                                        Rectangle {
                                            visible: orderRow.dropBelow
                                            anchors.bottom: parent.bottom
                                            width: parent.width
                                            height: 2
                                            color: Theme.accent
                                        }

                                        Row {
                                            x: Theme.spaceLg
                                            anchors.verticalCenter: parent.verticalCenter
                                            spacing: Theme.spaceSm

                                            // 显隐（设计稿 .eye）
                                            Rectangle {
                                                id: eye
                                                width: 26
                                                height: 28
                                                activeFocusOnTab: true
                                                readonly property bool on: !orderRow.metricHidden
                                                color: on ? editor.selectedFill : editor.barFill
                                                border.width: eye.activeFocus ? 2 : 1
                                                border.color: eye.activeFocus ? Theme.accentStrong
                                                      : on ? editor.selectedLine
                                                      : eyeHover.containsMouse ? "#6C989D" : Theme.lineStrong
                                                Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                                Behavior on border.color { ColorAnimation { duration: Theme.durFast } }

                                                // 眼睛：胶囊轮廓 + 瞳孔；隐藏态再加一道斜线
                                                Rectangle {
                                                    anchors.centerIn: parent
                                                    width: 14
                                                    height: 9
                                                    radius: 4.5
                                                    color: "transparent"
                                                    border.width: 1
                                                    border.color: eye.on ? Theme.accent : Theme.textDim
                                                    Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
                                                }
                                                Rectangle {
                                                    anchors.centerIn: parent
                                                    width: 4
                                                    height: 4
                                                    radius: 2
                                                    color: eye.on ? Theme.accent : Theme.textDim
                                                    Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                                }
                                                Rectangle {
                                                    visible: !eye.on
                                                    anchors.centerIn: parent
                                                    width: 16
                                                    height: 1
                                                    rotation: -45
                                                    color: Theme.textDim
                                                }

                                                MouseArea {
                                                    id: eyeHover
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: editor.setMetricHidden(orderRow.metricId, eye.on)
                                                }

                                                Accessible.name: eye.on ? qsTr("Hide") : qsTr("Show")
                                                Keys.onReturnPressed: function(event) { editor.setMetricHidden(orderRow.metricId, eye.on); event.accepted = true }
                                                Keys.onEnterPressed: function(event) { editor.setMetricHidden(orderRow.metricId, eye.on); event.accepted = true }
                                                Keys.onSpacePressed: function(event) { editor.setMetricHidden(orderRow.metricId, eye.on); event.accepted = true }
                                            }

                                            // 名称 + 说明
                                            Column {
                                                width: editor.orderCopyWidth
                                                spacing: 2

                                                Text {
                                                    width: parent.width
                                                    text: PerfStatsCatalog.defaultName(orderRow.metricId, editor.editingLanguage, false)
                                                    color: orderRow.metricHidden ? Theme.textDim : Theme.text
                                                    font.family: Theme.fontSans
                                                    font.pointSize: Theme.fontBody
                                                    font.weight: Font.DemiBold
                                                    elide: Text.ElideRight
                                                }

                                                Text {
                                                    width: parent.width
                                                    text: PerfStatsCatalog.description(orderRow.metricId, editor.editingLanguage)
                                                    color: Theme.textDim
                                                    font.family: Theme.fontSans
                                                    font.pointSize: Theme.fontBody
                                                    elide: Text.ElideRight
                                                }
                                            }

                                            // 拖拽把手（只是视觉提示，整行都能拖）
                                            Item {
                                                width: 16
                                                height: 28

                                                Grid {
                                                    anchors.centerIn: parent
                                                    columns: 2
                                                    rowSpacing: 3
                                                    columnSpacing: 3
                                                    Repeater {
                                                        model: 6
                                                        Rectangle { width: 3; height: 3; color: editor.gripFill }
                                                    }
                                                }
                                            }

                                            // 上移 / 下移
                                            Row {
                                                spacing: 2

                                                Repeater {
                                                    model: [-1, 1]

                                                    delegate: Rectangle {
                                                        readonly property int step: modelData
                                                        readonly property bool available: orderRow.rowIndex + step >= 0
                                                                                                && orderRow.rowIndex + step < editor.orderList.length

                                                        width: 26
                                                        height: 28
                                                        activeFocusOnTab: true
                                                        objectName: step < 0 ? "moveUpButton" : "moveDownButton"
                                                        enabled: available
                                                        opacity: available ? 1 : 0.32
                                                        color: stepHover.containsMouse ? editor.hoverFill : "transparent"
                                                        border.width: stepHover.containsMouse ? 1 : 0
                                                        border.color: "#3C5966"

                                                        // 箭头：两根 1.5px 短杆拼成的折角
                                                        Item {
                                                            anchors.centerIn: parent
                                                            width: 11.5
                                                            height: 8
                                                            rotation: step > 0 ? 180 : 0
                                                            Rectangle {
                                                                x: 0.75
                                                                y: 5.75
                                                                width: 7.07
                                                                height: 1.5
                                                                rotation: -45
                                                                transformOrigin: Item.Left
                                                                color: stepHover.containsMouse ? Theme.accent : Theme.textDim
                                                            }
                                                            Rectangle {
                                                                x: 5.75
                                                                y: 0.75
                                                                width: 7.07
                                                                height: 1.5
                                                                rotation: 45
                                                                transformOrigin: Item.Left
                                                                color: stepHover.containsMouse ? Theme.accent : Theme.textDim
                                                            }
                                                        }

                                                        MouseArea {
                                                            id: stepHover
                                                            anchors.fill: parent
                                                            hoverEnabled: true
                                                            cursorShape: Qt.PointingHandCursor
                                                            onClicked: editor.moveMetric(orderRow.rowIndex, orderRow.rowIndex + step, objectName)
                                                        }

                                                        Accessible.name: step < 0 ? qsTr("Up") : qsTr("Down")
                                                        Keys.onReturnPressed: function(event) { editor.moveMetric(orderRow.rowIndex, orderRow.rowIndex + step, objectName); event.accepted = true }
                                                        Keys.onEnterPressed: function(event) { editor.moveMetric(orderRow.rowIndex, orderRow.rowIndex + step, objectName); event.accepted = true }
                                                        Keys.onSpacePressed: function(event) { editor.moveMetric(orderRow.rowIndex, orderRow.rowIndex + step, objectName); event.accepted = true }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                                padding: 0
                                contentItem: Rectangle { implicitWidth: 6; color: Theme.lineStrong }
                                background: Rectangle { implicitWidth: 6; color: editor.barFill }
                            }
                            Window.onActiveFocusItemChanged: editor.ensureVisible(orderFlick, Window.activeFocusItem)
                        }
                    }

                    // ---- Tab 3：显示位置 ----
                    Column {
                        width: parent.width
                        visible: editor.selectedTab === 2

                        // 工具栏：布局 水平 / 垂直
                        Item {
                            width: parent.width
                            height: editor.toolbarHeight

                            Rectangle {
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 1
                                color: Theme.line
                            }

                            Row {
                                x: Theme.spaceLg
                                y: (editor.toolbarHeight - editor.controlHeight) / 2
                                height: editor.controlHeight
                                spacing: Theme.spaceSm

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Layout")
                                    color: Theme.textDim
                                    font.family: Theme.fontSans
                                    font.pointSize: Theme.fontBody
                                }

                                Row {
                                    spacing: Theme.spaceSm

                                    Repeater {
                                        model: [{ key: "horizontal", label: qsTr("Horizontal") },
                                                { key: "vertical", label: qsTr("Vertical") }]

                                        delegate: Rectangle {
                                            id: seg
                                            readonly property bool on: StreamingPreferences.perfStatsLayout === modelData.key

                                            width: segLabel.implicitWidth + 20
                                            height: editor.controlHeight
                                            activeFocusOnTab: true
                                            color: on ? editor.selectedFill : editor.barFill
                                            border.width: seg.activeFocus ? 2 : 1
                                            border.color: seg.activeFocus ? Theme.accentStrong
                                                  : on ? editor.selectedLine : Theme.lineStrong
                                            Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                            Behavior on border.color { ColorAnimation { duration: Theme.durFast } }

                                            Text {
                                                id: segLabel
                                                anchors.centerIn: parent
                                                text: modelData.label
                                                color: seg.on ? Theme.accent : Theme.textDim
                                                font.family: Theme.fontSans
                                                font.pointSize: Theme.fontBody
                                                font.weight: Font.DemiBold
                                                Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: editor.setLayout(modelData.key)
                                            }

                                            Keys.onReturnPressed: function(event) { editor.setLayout(modelData.key); event.accepted = true }
                                            Keys.onEnterPressed: function(event) { editor.setLayout(modelData.key); event.accepted = true }
                                            Keys.onSpacePressed: function(event) { editor.setLayout(modelData.key); event.accepted = true }
                                        }
                                    }
                                }
                            }
                        }

                        Item { width: 1; height: Theme.spaceLg }

                        // 六处位置
                        Grid {
                            x: Theme.spaceLg
                            width: editor.listWidth
                            columns: 3
                            columnSpacing: 7
                            rowSpacing: 7

                            Repeater {
                                model: editor.anchorKeys

                                delegate: Rectangle {
                                    id: pos
                                    readonly property bool on: StreamingPreferences.perfStatsAnchor === modelData

                                    width: (editor.listWidth - 14) / 3
                                    height: 34
                                    activeFocusOnTab: true
                                    color: on ? editor.selectedFill : posHover.containsMouse ? Theme.surface2 : editor.barFill
                                    border.width: pos.activeFocus ? 2 : 1
                                    border.color: pos.activeFocus ? Theme.accentStrong
                                          : on ? editor.selectedLine : Theme.lineStrong
                                    Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                    Behavior on border.color { ColorAnimation { duration: Theme.durFast } }

                                    Rectangle {
                                        visible: pos.on
                                        anchors.bottom: parent.bottom
                                        anchors.bottomMargin: -1
                                        x: 10
                                        width: parent.width - 20
                                        height: 2
                                        color: Theme.accent
                                    }

                                    Row {
                                        anchors.centerIn: parent
                                        spacing: 6

                                        // 画面框 + 一个表示统计条位置的小块
                                        Item {
                                            width: 17
                                            height: 14

                                            Rectangle {
                                                anchors.fill: parent
                                                color: "transparent"
                                                border.width: 1
                                                border.color: editor.iconLine
                                            }
                                            Rectangle {
                                                width: 5
                                                height: 4
                                                color: pos.on ? Theme.accent : Theme.textDim
                                                x: modelData.charAt(1) === "c" ? 6 : (modelData.charAt(1) === "l" ? 2 : 10)
                                                y: modelData.charAt(0) === "t" ? 2 : 8
                                                Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                            }
                                        }

                                        Text {
                                            text: editor.anchorLabel(modelData)
                                            color: pos.on ? Theme.accent : Theme.textDim
                                            font.family: Theme.fontSans
                                            font.pointSize: Theme.fontBody
                                            elide: Text.ElideRight
                                            Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                        }
                                    }

                                    MouseArea {
                                        id: posHover
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: editor.setAnchor(modelData)
                                    }

                                    Keys.onReturnPressed: function(event) { editor.setAnchor(modelData); event.accepted = true }
                                    Keys.onEnterPressed: function(event) { editor.setAnchor(modelData); event.accepted = true }
                                    Keys.onSpacePressed: function(event) { editor.setAnchor(modelData); event.accepted = true }
                                }
                            }
                        }
                    }

                    // 面板底部留白
                    Item { width: 1; height: Theme.spaceLg }
                }

                Rectangle {
                    anchors {
                        left: parent.left
                        top: parent.top
                        bottom: parent.bottom
                    }
                    width: Theme.accentBar
                    color: Theme.accent
                    z: 5
                }
            }
        }
    }
}
