import QtQuick 2.9
import QtQuick.Controls
import QtQuick.Window 2.2

import ShortcutBindings 1.0
import StreamingPreferences 1.0
import SdlGamepadKeyNavigation 1.0
import SystemProperties 1.0

import "settings"
import "theme"

// 设置页外壳：左侧分类 rail + 右侧卡片内容。
// 「基本设置」「显示」使用独立页面；其余 6 组保留在 LegacySettingsPage.qml
// 中以维持翻译上下文，但内部也已经迁移到卡片和设置行。
// 根用 FocusScope 而不是 Item：工具栏的 Keys.onDownPressed 走的是
// stackView.currentItem.forceActiveFocus()，落在普通 Item 上会停在一个看不见的
// 死点上（PcView / AppView 是 GridView + activeFocusOnTab，所以没这问题）。
// FocusScope 会把焦点转交给内部真正持焦的控件。
FocusScope {
    id: settingsPage
    // 这一页自带壁纸，main.qml 不用再垫一层
    readonly property bool usesOwnBackground: true
    objectName: qsTr("Settings")

    signal languageChanged()
    signal searchFocusRequested()

    // 窄窗口时 rail 折叠成顶部横向 tab 条
    readonly property bool compact: width < Theme.compactBreakpoint

    property string category: "basic"
    property string searchQuery: ""
    property bool searchExpanded: false
    property bool performanceStatsEditorOpen: false
    property bool shortcutEditorOpen: false
    property Item shortcutReturnTarget
    readonly property bool editorOpen: performanceStatsEditorOpen || shortcutEditorOpen

    function closeShortcutEditor() {
        shortcutEditorOpen = false
        Qt.callLater(function() {
            shortcutPage.forceContentLayout()
            const item = settingsPage.shortcutReturnTarget
            if (item && item.visible) {
                item.forceActiveFocus(Qt.TabFocusReason)
            } else {
                shortcutFilters.forceActiveFocus(Qt.TabFocusReason)
            }
        })
    }

    Connections {
        target: ShortcutBindings
        function onBindingsChanged() { Qt.callLater(settingsPage.rebuildSearchIndex) }
    }
    property var searchIndex: []
    property var searchResults: []

    // 图标取自 Microsoft Fluent UI System Icons（MIT），和 FluentWinUI3 是同一套设计语言。
    // 之前用 emoji，各平台字体不同，渲染出来大小、粗细、配色都对不齐。
    readonly property var rawCategories: [
        { key: "basic",    icon: "qrc:/res/fluent/cat-basic.svg",    title: qsTr("Streaming") },
        { key: "display",  icon: "qrc:/res/fluent/cat-display.svg",  title: qsTr("Display Settings") },
        { key: "audio",    icon: "qrc:/res/fluent/cat-audio.svg",    title: qsTr("Audio Settings") },
        { key: "host",     icon: "qrc:/res/fluent/cat-host.svg",     title: qsTr("Host Settings") },
        { key: "input",    icon: "qrc:/res/fluent/cat-input.svg",    title: qsTr("Input Settings") },
        { key: "gamepad",  icon: "qrc:/res/fluent/cat-gamepad.svg",  title: qsTr("Gamepad Settings") },
        { key: "peripherals", icon: "qrc:/res/fluent/cat-peripherals.svg", title: qsTr("Peripherals Settings") },
        { key: "advanced", icon: "qrc:/res/fluent/cat-advanced.svg", title: qsTr("Compatibility and diagnostics") },
        { key: "shortcuts", icon: "qrc:/res/fluent/cat-shortcuts.svg", title: qsTr("Shortcuts") },
        { key: "ui",       icon: "qrc:/res/fluent/cat-ui.svg",       title: qsTr("Interface") },
        { key: "ecosystem",icon: "qrc:/res/fluent/cat-ecosystem.svg",title: qsTr("AlkaidLab Ecosystem") },
        { key: "about",    icon: "qrc:/res/fluent/cat-about.svg",    title: qsTr("About") }
    ]

    // USB 设备转发只在有本地 USB/IP 后端的平台提供（Windows/macOS）；
    // 没有的平台连分类一起隐藏，避免出现空页。
    readonly property var categories: rawCategories.filter(
        function(c) {
            return c.key !== "peripherals" || SystemProperties.usbForwardingAvailable
        })

    function categoryTitle(key) {
        for (var i = 0; i < rawCategories.length; ++i) {
            if (rawCategories[i].key === key) {
                return rawCategories[i].title
            }
        }
        return key
    }

    function fuzzyMatch(query, value) {
        var q = query.toLocaleLowerCase()
        var text = value.toLocaleLowerCase()
        if (text.indexOf(q) >= 0) {
            return true
        }
        var cursor = 0
        for (var i = 0; i < text.length && cursor < q.length; ++i) {
            if (text[i] === q[cursor]) {
                ++cursor
            }
        }
        return cursor === q.length
    }

    function rebuildSearchIndex() {
        var entries = []

        function walk(node, inheritedCategory) {
            if (!node) {
                return
            }
            var categoryKey = inheritedCategory
            if (node.searchCategory !== undefined && node.searchCategory !== "") {
                categoryKey = node.searchCategory
            }
            if (categoryKey === "peripherals" && !SystemProperties.usbForwardingAvailable) {
                return
            }
            if (node.applicable !== undefined && !node.applicable) {
                return
            }
            var hasRowSearchData = node.hoverable !== undefined
            var hasExplicitSearchData = node.searchKeywords !== undefined &&
                                        node.searchKeywords !== ""
            if ((hasRowSearchData || hasExplicitSearchData) &&
                    node.title !== undefined && node.title !== "") {
                entries.push({
                    title: node.title,
                    description: node.description || "",
                    searchKeywords: node.searchKeywords || "",
                    category: categoryKey,
                    categoryTitle: settingsPage.categoryTitle(categoryKey),
                    row: node,
                    target: node.searchTarget || node.searchFocusTarget || node
                })
            }
            if (node.children) {
                for (var i = 0; i < node.children.length; ++i) {
                    walk(node.children[i], categoryKey)
                }
            }
        }

        walk(basicPage, "basic")
        walk(displayPage, "display")
        walk(legacyPage, "")
        walk(shortcutPage, "shortcuts")
        walk(ecosystemPage, "ecosystem")
        walk(aboutPage, "about")
        walk(peripheralsPage, "peripherals")
        settingsPage.searchIndex = entries
        updateSearchResults()
    }

    function updateSearchResults() {
        var query = searchQuery.trim()
        if (query === "") {
            searchResults = []
            return
        }
        var direct = []
        var results = []
        var normalized = query.toLocaleLowerCase()
        for (var i = 0; i < searchIndex.length; ++i) {
            var entry = searchIndex[i]
            var title = entry.row && entry.row.title !== undefined
                    ? entry.row.title : entry.title
            var description = entry.row && entry.row.description !== undefined
                    ? entry.row.description : entry.description
            var keywords = entry.row && entry.row.searchKeywords || entry.searchKeywords
            var haystack = title + " " + description + " " +
                    keywords + " " + entry.categoryTitle
            var aliases = entry.row && entry.row.searchAliases || []
            if ((entry.category === "shortcuts" && entry.row && entry.row.keys &&
                 shortcutFilters.matchesKeys(query, entry.row.keys, aliases)) ||
                    title.toLocaleLowerCase() === normalized ||
                    keywords.toLocaleLowerCase() === normalized ||
                    aliases.some(function(name) { return name.toLocaleLowerCase().indexOf(normalized) >= 0 })) {
                direct.push(entry)
            } else if (results.length < 30 && fuzzyMatch(query, haystack)) {
                results.push(entry)
            }
        }
        searchResults = direct.concat(results).slice(0, 30)
    }

    function openSearch() {
        // 性能统计编辑器盖住了搜索框所在的区域，先按返回路径关掉它，再展开搜索。
        if (performanceStatsEditorOpen) {
            closePerformanceStatsEditor()
        }
        searchExpanded = true
        searchFocusRequested()
    }

    function closeSearch() {
        searchExpanded = false
        searchQuery = ""
    }

    function openPerformanceStatsEditor() {
        performanceStatsEditorOpen = true
        Qt.callLater(function() { perfStatsEditorPage.focusDefault() })
    }

    function closePerformanceStatsEditor() {
        performanceStatsEditorOpen = false
        Qt.callLater(function() {
            if (settingsPage.category === "advanced") {
                legacyPage.focusPerformanceStatsEditor()
            }
            else {
                settingsPage.focusContent()
            }
        })
    }

    function openSearchResult(result) {
        category = result.category
        if (category === "shortcuts") {
            const scope = result.row && result.row.shortcutScope
            shortcutFilters.reveal(scope === undefined ? ShortcutFilterBar.All : scope)
            shortcutPage.forceContentLayout()
        }
        searchExpanded = false
        searchQuery = ""
        Qt.callLater(function() {
            var target = result.target || result.row
            target = target.searchFocusTarget || target
            scrollArea.scrollToItem(target)
            if (result.category === "shortcuts") {
                shortcutFilters.forceActiveFocus(Qt.TabFocusReason)
            } else if (target && target.forceActiveFocus) {
                target.forceActiveFocus(Qt.TabFocusReason)
            }
        })
    }

    onSearchQueryChanged: updateSearchResults()

    StackView.onActivated: {
        // This enables Tab and BackTab based navigation rather than arrow keys.
        // It is required to shift focus between controls on the settings page.
        if (SdlGamepadKeyNavigation.gamepadUiNavigationEnabled()) {
            SdlGamepadKeyNavigation.setUiNavMode(true)
        }

        // 手柄进来时把焦点放在分类栏的当前分类上，而不是内容区第一个控件。
        //
        // 以前是直接点基本设置页的分辨率下拉，于是用户进设置的第一下左右输入就把
        // 分辨率改了（issue #144）。落在分类栏上就没这个问题：分类栏不吃左右键，
        // 而且 category 是跨次保留的，从分类栏出发永远是可见、可用的那一项。
        if (SdlGamepadKeyNavigation.gamepadUiNavigationEnabled() &&
            SdlGamepadKeyNavigation.getConnectedGamepads() > 0) {
            rail.focusCurrent()
        }
    }

    Connections {
        target: StreamingPreferences

        function onEnableGamepadUiNavigationChanged() {
            SdlGamepadKeyNavigation.setUiNavMode(StreamingPreferences.enableGamepadUiNavigation)
        }

        function onDualSenseHapticsModeChanged() {
            Qt.callLater(settingsPage.rebuildSearchIndex)
        }
    }

    Connections {
        target: SdlGamepadKeyNavigation

        // 手柄连接变化会改变按键名（LB/L1 之类），设置搜索的关键词
        // 快照需要跟着重建，否则新风格的按键名搜不到对应行。
        function onGamepadUiStyleChanged() {
            settingsPage.rebuildSearchIndex()
        }
    }

    // 焦点在内容区时，B / Esc 先退回分类栏；已经在分类栏了才放行给 main.qml
    // 去弹出整个设置页。之前不分级，手柄用户在内容区随手一个 B 就整页退出了。
    Keys.onEscapePressed: function(event) {
        if (shortcutEditorOpen) {
            closeShortcutEditor()
            event.accepted = true
            return
        }
        if (performanceStatsEditorOpen) {
            closePerformanceStatsEditor()
            event.accepted = true
            return
        }
        event.accepted = !rail.railFocused
        if (event.accepted) {
            rail.focusCurrent()
        }
    }

    // 把焦点交给内容区的第一个可聚焦控件。
    //
    // 不直接引用某个页面的首个控件：那只对基本设置页有效，其余六组还在
    // LegacySettingsPage 里，而且随分类切换。scrollArea 在声明顺序上排在分类栏
    // 之后，往后走一格 Tab 就是它内部第一个可聚焦控件 —— 焦点链本身会跳过
    // 不可见的分类。
    function focusContent() {
        var first = scrollArea.nextItemInFocusChain(true)
        if (first) {
            first.forceActiveFocus(Qt.TabFocusReason)
        }
    }

    StackView.onDeactivating: {
        SdlGamepadKeyNavigation.setUiNavMode(false)

        // Save the prefs so the Session can observe the changes
        StreamingPreferences.save()
    }

    Component.onDestruction: {
        // Also save preferences on destruction, since we won't get a
        // deactivating callback if the user just closes Moonlight
        StreamingPreferences.save()
    }

    // 焦点落到 FocusScope 壳自己身上时（工具栏按向下、或 StackView 切页回来），
    // 转交给分类栏。停在壳上是个看不见的死点，用户得多按一次才有反应。
    onActiveFocusChanged: {
        if (activeFocus && Window.window && Window.window.activeFocusItem === settingsPage) {
            rail.focusCurrent()
        }
    }

    // 手柄 LB/RB 映射成 PageUp/PageDown，用来切分类
    Keys.onPressed: function(event) {
        // 编辑器打开时分类栏和内容区都被盖住，此时切分类只会让用户关掉编辑器后
        // 落进另一个分类，所以直接吞掉。
        if (editorOpen) {
            event.accepted = true
            return
        }
        if (event.key === Qt.Key_PageUp) {
            rail.step(-1)
            // 切完分类要把焦点收回分类栏：原来持焦的控件已经随着旧分类隐藏了，
            // 焦点会凭空消失，手柄看起来就像失灵。
            rail.focusCurrent()
            event.accepted = true
        }
        else if (event.key === Qt.Key_PageDown) {
            rail.step(1)
            rail.focusCurrent()
            event.accepted = true
        }
    }

    // Reuse the background already owned by the application window. Creating a
    // hidden PcView here duplicated its model, network work, and scene graph.
    Image {
        anchors.fill: parent
        visible: StreamingPreferences.backgroundSource !== StreamingPreferences.BGS_NONE
        source: Window.window && Window.window.backgroundImageUrl !== ""
                ? Window.window.backgroundImageUrl
                : "qrc:/res/gura.png"
        fillMode: Image.PreserveAspectCrop
        z: -2
    }

    Rectangle {
        anchors.fill: parent
        visible: StreamingPreferences.backgroundSource !== StreamingPreferences.BGS_NONE
        color: Qt.rgba(Theme.ink.r, Theme.ink.g, Theme.ink.b,
                       StreamingPreferences.backgroundOverlayOpacity / 100.0)
        z: -1
    }

    Item {
        id: body

        anchors {
            fill: parent
            // 让出顶部工具栏（56）+ 一格间距
            topMargin: 72
            leftMargin: Theme.spaceLg
            rightMargin: Theme.spaceLg
            bottomMargin: Theme.spaceSm
        }

        Rectangle {
            id: railBackground
            visible: !settingsPage.editorOpen

            anchors {
                left: parent.left
                top: parent.top
            }
            width: settingsPage.compact ? body.width : Theme.railWidth
            height: settingsPage.compact ? 96 : body.height

            // 分类栏底板。方角 + 1px 描边，不用硬投影：它贴着窗口左边，
            // 投影只会在右侧和内容区挤在一起。
            radius: 0
            color: Theme.surfaceLayer
            border.width: 1
            border.color: Theme.line

            CategoryRail {
                id: rail
                anchors {
                    left: parent.left
                    right: parent.right
                    bottom: parent.bottom
                    leftMargin: Theme.spaceXs
                    rightMargin: Theme.spaceXs
                    bottomMargin: Theme.spaceXs
                    top: sidebarSearch.bottom
                    topMargin: Theme.spaceXs
                }
                compact: settingsPage.compact
                categories: settingsPage.categories
                currentCategory: settingsPage.category
                onCategoryPicked: function(category) {
                    settingsPage.category = category
                    scrollArea.contentY = 0
                }
                onContentRequested: {
                    if (settingsPage.category === "shortcuts") {
                        shortcutFilters.forceActiveFocus(Qt.TabFocusReason)
                    }
                    else {
                        settingsPage.focusContent()
                    }
                }
            }

            SettingsSearchControl {
                id: sidebarSearch
                anchors {
                    top: parent.top
                    left: parent.left
                    topMargin: Theme.spaceXs
                    leftMargin: Theme.spaceXs
                }
                width: parent.width - Theme.spaceXs * 2
                page: settingsPage
                shortcutText: settingsPage.ApplicationWindow.window
                              ? settingsPage.ApplicationWindow.window.settingsSearchShortcutText : ""
                z: 10
            }
        }

        ShortcutFilterBar {
            id: shortcutFilters
            findShortcutText: findShortcut.nativeText
            onKeyboardRequested: function(field, event) {
                const appWindow = settingsPage.ApplicationWindow.window
                if (appWindow && appWindow.gamepadOsk && SdlGamepadKeyNavigation.gamepadUiNavigationEnabled()
                        && SdlGamepadKeyNavigation.getConnectedGamepads() > 0) {
                    field.forceActiveFocus()
                    appWindow.gamepadOsk.openFor(field)
                } else event.accepted = false
            }
            visible: settingsPage.category === "shortcuts" && !settingsPage.editorOpen
            anchors {
                left: scrollArea.left
                right: scrollArea.right
                rightMargin: Theme.shadowOffset
                top: settingsPage.compact ? railBackground.bottom : parent.top
                topMargin: settingsPage.compact ? Theme.spaceMd : 0
            }
            function resetScroll() {
                scrollArea.cancelFlick()
                scrollArea.scrollByPixels(-scrollArea.contentY)
            }
            onSelectionChanged: resetScroll()
            onQueryChanged: resetScroll()
            onScrollRequested: (pixels) => scrollArea.scrollByPixels(pixels)
            // Keep the D-pad as arrows while the shortcut list owns focus.
            onActiveFocusChanged: {
                if (activeFocus) SdlGamepadKeyNavigation.suspendUiNavMode()
                else SdlGamepadKeyNavigation.resumeUiNavMode()
            }
        }

        Shortcut {
            id: findShortcut
            sequences: ShortcutBindings.sequences.find
            enabled: shortcutFilters.visible && !settingsPage.searchExpanded && settingsPage.activeFocus
            onActivated: shortcutFilters.focusSearch()
        }

        SettingsScrollArea {
            id: scrollArea
            visible: !settingsPage.editorOpen

            anchors {
                top: shortcutFilters.visible ? shortcutFilters.bottom
                                             : settingsPage.compact ? railBackground.bottom : parent.top
                topMargin: !shortcutFilters.visible && settingsPage.compact ? Theme.spaceMd : 0
                left: settingsPage.compact ? parent.left : railBackground.right
                leftMargin: settingsPage.compact ? 0 : Theme.spaceLg
                right: parent.right
                bottom: parent.bottom
            }

            BasicSettingsPage {
                id: basicPage
                width: parent.width
                visible: settingsPage.category === "basic"
                height: visible ? implicitHeight : 0
            }

            DisplaySettingsPage {
                id: displayPage
                y: basicPage.height
                width: parent.width
                visible: settingsPage.category === "display"
                height: visible ? implicitHeight : 0
            }

            LegacySettingsPage {
                id: legacyPage
                // 已迁移的新页面都在上面按顺序堆着，隐藏时高度为 0，所以这里累加即可
                y: basicPage.height + displayPage.height
                width: parent.width
                category: settingsPage.category

                onLanguageChanged: settingsPage.languageChanged()
                onPerformanceStatsEditRequested: settingsPage.openPerformanceStatsEditor()
            }

            ShortcutReference {
                id: shortcutPage
                y: basicPage.height + displayPage.height + legacyPage.height
                width: parent.width
                visible: settingsPage.category === "shortcuts" && hasVisibleContent
                mainWindowShortcuts: settingsPage.ApplicationWindow.window
                                     ? settingsPage.ApplicationWindow.window.mainWindowShortcuts || [] : []
                filters: shortcutFilters
                onEditRequested: function(action, title, target) {
                    settingsPage.shortcutReturnTarget = target
                    settingsPage.shortcutEditorOpen = true
                    shortcutEditor.openEditor(action, title)
                }
            }

            EcosystemSettingsPage {
                id: ecosystemPage
                y: basicPage.height + displayPage.height + legacyPage.height + shortcutPage.height
                width: parent.width
                visible: settingsPage.category === "ecosystem"
                height: visible ? implicitHeight : 0
                onAboutRequested: {
                    settingsPage.category = "about"
                    rail.focusCurrent()
                    scrollArea.contentY = 0
                }
            }

            AboutSettingsPage {
                id: aboutPage
                y: basicPage.height + displayPage.height + legacyPage.height + shortcutPage.height
                   + ecosystemPage.height
                width: parent.width
                visible: settingsPage.category === "about"
                height: visible ? implicitHeight : 0
                onScrollToEndRequested: scrollArea.scrollToEnd()
            }

            PeripheralsSettingsPage {
                id: peripheralsPage
                y: basicPage.height + displayPage.height + legacyPage.height + shortcutPage.height
                   + ecosystemPage.height + aboutPage.height
                width: parent.width
                visible: settingsPage.category === "peripherals"
                height: visible ? implicitHeight : 0
            }

        }

        ShortcutEditorPage {
            id: shortcutEditor
            anchors.fill: parent
            visible: settingsPage.shortcutEditorOpen
            z: 20
            onBackRequested: settingsPage.closeShortcutEditor()
        }

        PerfStatsSettingsPage {
            id: perfStatsEditorPage
            anchors.fill: parent
            visible: settingsPage.performanceStatsEditorOpen
            z: 20
            onBackRequested: settingsPage.closePerformanceStatsEditor()
        }

    }

    Component.onCompleted: {
        // 语言切换需要重建若干下拉的模型
        settingsPage.languageChanged.connect(basicPage.languageChanged)
        settingsPage.languageChanged.connect(displayPage.languageChanged)
        settingsPage.languageChanged.connect(settingsPage.rebuildSearchIndex)
        Qt.callLater(settingsPage.rebuildSearchIndex)
    }
}
