import QtQuick
import QtTest
import "../../app/gui/settings"
import "../../app/gui/settings/DisplayPresets.js" as Presets

TestCase {
    name: "SettingsLocalization"
    width: 760
    height: 640
    when: windowShown

    FontLoader { source: "../../app/res/fonts/Manrope-Regular.ttf" }
    FontLoader { source: "../../app/res/fonts/Manrope-ExtraBold.ttf" }

    Component {
        id: shortcutBar
        ShortcutFilterBar {}
    }

    function test_shortcutFilters() {
        const bar = createTemporaryObject(shortcutBar, Window.window.contentItem, { width: 320 })
        verify(bar)
        compare(bar.labels.join("/"), "全部/串流/主窗口/手柄")
        compare(bar.selection, ShortcutFilterBar.All)
        verify(bar.includes(ShortcutFilterBar.Gamepad))
        const main = findChild(bar, "shortcutFilter2")
        verify(main)
        mouseClick(main)
        compare(bar.selection, ShortcutFilterBar.MainWindow)
        verify(!bar.includes(ShortcutFilterBar.Stream))
        keyClick(Qt.Key_Right)
        compare(bar.selection, ShortcutFilterBar.Gamepad)
        keyClick(Qt.Key_Right)
        compare(bar.selection, ShortcutFilterBar.All)
        keyClick(Qt.Key_Left)
        compare(bar.selection, ShortcutFilterBar.Gamepad)
        bar.reveal(ShortcutFilterBar.Stream)
        compare(bar.selection, ShortcutFilterBar.Stream)
        bar.selection = ShortcutFilterBar.All
        bar.reveal(ShortcutFilterBar.MainWindow)
        compare(bar.selection, ShortcutFilterBar.All)
    }

    function test_shortcutSearch() {
        const bar = createTemporaryObject(shortcutBar, Window.window.contentItem, { width: 680 })
        const field = findChild(bar, "shortcutQuery")
        const clearButton = findChild(bar, "clearShortcutQuery")
        compare(field.placeholderText, "搜索快捷键")
        verify(!bar.stacked)
        const display = { title: "切换主机显示器", description: "", keys: "Ctrl+Alt+Shift+F1–F13",
                          searchKeywords: "Sunshine", searchAliases: ["F9"] }
        bar.query = "显示器"
        verify(bar.matches(display))
        bar.query = "Sunshine f9"
        verify(bar.matches(display))
        bar.query = "Ctrl + Alt + Shift + F9"
        verify(bar.matches(display))
        bar.query = "L"
        verify(!bar.matches(display))
        verify(bar.matchesKeys("ctrl shift L", "⌃⌥⇧L"))
        verify(bar.matchesKeys("Control+Option+Shift+L", "⌃⌥⇧L"))
        verify(bar.matchesKeys("Command+Option+Shift+N", "⌥⇧⌘N"))
        verify(bar.matchesKeys("Cmd+Opt+N", "⌥⇧⌘N"))
        verify(bar.matchesKeys("Command+,", "⌘,"))
        verify(bar.matchesKeys("⌘F", "⌘F"))
        verify(!bar.matchesKeys("Command+K", "⌃⌥⇧K"))
        verify(!bar.matchesKeys("F1", "Ctrl+Alt+Shift+F10"))
        verify(bar.matchesKeys("LB + RB", "Start+Select+LB+RB"))
        bar.selection = ShortcutFilterBar.Gamepad
        bar.reveal(ShortcutFilterBar.Stream)
        compare(bar.query, "")
        compare(bar.selection, ShortcutFilterBar.Stream)
        bar.focusSearch()
        keyClick(Qt.Key_M)
        compare(bar.query.toLowerCase(), "m")
        keyClick(Qt.Key_Escape)
        compare(bar.query, "")
        bar.query = "Mouse"
        mouseClick(clearButton)
        compare(bar.query, "")
        verify(field.activeFocus)
        bar.width = 320
        verify(bar.stacked)
        tryVerify(() => findChild(bar, "shortcutFilter0").mapToItem(bar, 0, 0).y >= field.y + field.height)
    }

    function test_displayPresets() {
        const sizes = Presets.normalized(["3840x2160", "1080x1920", "1080x1920", "invalid",
                                         "320x240", "7680x4320", "7682x400", "320x238",
                                         "318x240", "320x4322", "321x240", "320x241"], true)
        compare(sizes, ["320x240", "1080x1920", "3840x2160", "7680x4320"])
        compare(Presets.aspect("1080x1920"), "9:16")
        compare(Presets.aspect("1920x1200"), "16:10")
        compare(Presets.aspect("3440x1440"), "21.5:9")
        verify(!Presets.valid("19200x1080", true))
        verify(!Presets.valid("1920x10800", true))
        verify(!Presets.valid("10000", false))
        const rates = Presets.normalized(["120", "9", "60", "120", "10", "1000", "1001", "12.5"], false)
        compare(rates, ["10", "60", "120", "1000"])
        compare(Presets.choices(rates, "90"), ["10", "60", "90", "120", "1000"])
        compare(Presets.choices(rates, "60"), rates)
        compare(Presets.choices([], "117"), ["117"])
        compare(Presets.choices([], ""), [])
        compare(Presets.choices([], "9999"), ["9999"])
        compare(Presets.choices([], "1921x1081"), ["1921x1081"])
        compare(Presets.normalized(["1921x1081", "320x240", "bad"], true, true), ["320x240", "1921x1081"])
        compare(Presets.normalized(["9999", "60", "60"], false, true), ["60", "9999"])
        compare(rates, ["10", "60", "120", "1000"])
        verify(!Presets.aboveRefreshRate("120", 0))
        verify(!Presets.aboveRefreshRate("63", 60))
        verify(Presets.aboveRefreshRate("64", 60))
    }

    Component {
        id: toggleComponent
        ToggleRow { title: "ABR"; description: "Adjust video bitrate"; checked: true }
    }

    function test_toggleAccessibleWithoutInitializationWriteback() {
        var row = createTemporaryObject(toggleComponent, this, { width: 740 })
        verify(row)
        var control = row.controlContent[0]
        compare(control.Accessible.name, row.title)
        compare(control.Accessible.description, row.description)
        compare(control.checked, true)
        var emissions = 0
        row.toggled.connect(function() { emissions++ })
        row.checked = false
        compare(control.checked, false)
        compare(emissions, 0)
    }

    Component {
        id: railComponent
        CategoryRail {
            height: 600
            categories: [
                { key: "basic", title: qsTranslate("SettingsView", "Streaming"), icon: "" },
                { key: "advanced", title: qsTranslate("SettingsView", "Compatibility and diagnostics"), icon: "" },
                { key: "shortcuts", title: qsTranslate("SettingsView", "Shortcuts"), icon: "" },
                { key: "ui", title: qsTranslate("SettingsView", "Interface"), icon: "" },
                { key: "gamepad", title: "Gamepad Settings", icon: "" },
                { key: "peripherals", title: "Peripherals Settings", icon: "" },
                { key: "host", title: qsTranslate("SettingsView", "Host Settings"), icon: "" },
                { key: "ecosystem", title: "AlkaidLab Ecosystem", icon: "" }
            ]
        }
    }

    function test_compiledChinese() {
        compare(qsTranslate("BasicSettingsPage", "Stream resolution"), "串流分辨率")
        compare(qsTranslate("BasicSettingsPage", "Stream frame rate"), "串流帧率")
        compare(qsTranslate("DisplayPresetDialog", "Resolution list"), "分辨率列表")
        compare(qsTranslate("DisplayPresetDialog", "Favorite frame rates"), "常用帧率")
        compare(qsTranslate("SettingsView", "Settings"), "设置")
        compare(qsTranslate("SettingsView", "Streaming"), "串流")
        compare(qsTranslate("SettingsView", "Compatibility and diagnostics"), "兼容性与诊断")
        compare(qsTranslate("SettingsView", "Interface"), "界面")
        compare(qsTranslate("SettingsView", "Shortcuts"), "快捷键")
        compare(qsTranslate("ShortcutReference", "Keyboard shortcuts while streaming"), "串流中的键盘快捷键")
        compare(qsTranslate("ShortcutReference", "Toggle mouse capture"), "切换鼠标捕获")
        compare(qsTranslate("ShortcutReference", "Hold %1").arg("LB"), "长按 LB")
        compare(qsTranslate("ShortcutReference", "Requires the overlay menu to be enabled."), "需要启用悬浮菜单。")
        compare(qsTranslate("LegacySettingsPage", "Language"), "语言")
        compare(qsTranslate("LegacySettingsPage", "You can toggle this while streaming using %1.").arg("LB"),
                "串流时按 LB 即可切换此功能。")
        compare(qsTranslate("LegacySettingsPage", "Software Settings"), "软件设置")
        compare(qsTranslate("LegacySettingsPage", "Video packet size"), "视频包大小")
        compare(qsTranslate("OverlayMenuPanel", "Compact labels"), "精简模式")
        compare(qsTranslate("StylusReplayController", "Line %1 has an invalid format.").arg(7), "第 7 行格式无效。")
        compare(qsTranslate("LegacySettingsPage", "Absolute mouse mode"), "绝对鼠标模式")
        compare(qsTranslate("LegacySettingsPage", "Display remote cursor locally"), "在本地显示远程光标")
        compare(qsTranslate("LegacySettingsPage", "Pointer region lock"), "指针区域锁定")
        var prefix = Qt.platform.os === "osx" ? "⌃⌥⇧" : "Ctrl+Alt+Shift+"
        var mouseMode = prefix + "M"
        compare(qsTranslate("OverlayMenuPanel", "Toggle Sunshine cursor"), "切换 Sunshine 光标")
        compare(qsTranslate("MouseModeStatus", "Absolute mouse mode is on. Press %1 to switch to relative mouse.").arg(mouseMode), "已开启绝对鼠标模式，按 " + mouseMode + " 切换为相对鼠标")
        compare(qsTranslate("MouseModeStatus", "Relative mouse mode is on. Press %1 to switch to absolute mouse.").arg(mouseMode), "已开启相对鼠标模式，按 " + mouseMode + " 切换为绝对鼠标")
        compare(qsTranslate("Session", "Physical DualSense haptics was selected, but no DualSense was found yet, neither over USB nor over Bluetooth. Moonlight will keep checking during this stream."), "已选择实体 DualSense 触觉反馈，但尚未通过 USB 或蓝牙发现 DualSense 手柄。Moonlight 将在本次串流期间继续检测。")
        compare(qsTranslate("LegacySettingsPage", "Bluetooth haptics strength"), "蓝牙触觉反馈强度")
        compare(qsTranslate("LegacySettingsPage", "Absolute mouse feels more responsive and suits desktop use; turn it off for camera control in games. Press %1 to toggle while streaming.").arg(mouseMode), "绝对鼠标更跟手，适合操作桌面；玩游戏转视角时请关闭。快捷键 " + mouseMode + " 切换。")
        compare(qsTranslate("BasicSettingsPage", "Streaming quality"), "串流质量")
        compare(qsTranslate("BasicSettingsPage", "PyroWave (Experimental)"), "PyroWave（实验性）")
        compare(qsTranslate("LegacySettingsPage", "PyroWave support is not included in this build."), "当前版本未编入 PyroWave 支持。")
        compare(qsTranslate("BasicSettingsPage", "PyroWave is enabled by the launch environment in Automatic mode."), "自动模式下，PyroWave 已由启动环境启用。")
        compare(qsTranslate("Session", "Using PyroWave video"), "正在使用 PyroWave 视频")
        compare(qsTranslate("Session", "PyroWave negotiation failed. Using %1 video."), "PyroWave 协商失败，正在使用 %1 视频。")
        compare(qsTranslate("AboutSettingsPage", "About"), "关于")
        verify(qsTranslate("OverlayMenuPanel", "Connected — select to release") !== "Connected — select to release")
        verify(qsTranslate("StylusReplayTest", "Stylus replay stopped.") !== "Stylus replay stopped.")
    }

    function test_titlesFit_data() {
        return [
            { tag: "narrow-rail", railWidth: 168, compact: false },
            { tag: "standard-rail", railWidth: 200, compact: false },
            { tag: "horizontal-tabs", railWidth: 740, compact: true }
        ]
    }

    function test_titlesFit(data) {
        var rail = createTemporaryObject(railComponent, this, {
            width: data.railWidth, compact: data.compact,
            height: data.compact ? 46 : 600
        })
        verify(rail)
        var list = rail.children[0]
        for (var i = 0; i < rail.categories.length; ++i) {
            rail.currentCategory = rail.categories[i].key
            rail.ensureCurrentVisible()
            tryVerify(function() { return list.itemAtIndex(i) !== null })
            wait(50)
            var row = list.itemAtIndex(i)
            compare(row.Accessible.name, rail.categories[i].title)
            var label = row.contentItem.children[1]
            verify(!label.truncated, label.text + " is truncated")
            verify(label.contentWidth <= label.width + 1, label.text + " overflows horizontally")
            verify(label.height <= row.availableHeight + 1, label.text + " overflows vertically")
            verify(label.x + label.width <= row.contentItem.width + 1)
        }
    }

    // 默认窗口（高 640）下分类栏的可用高度：640 - 72（工具栏让位）- 8 底边距
    // - 4 - 40 搜索框 - 4 - 4。
    readonly property real defaultRailHeight: 508

    Component {
        id: fullRailComponent
        CategoryRail {
            categories: [
                { key: "basic", title: qsTranslate("SettingsView", "Streaming"), icon: "" },
                { key: "display", title: qsTranslate("SettingsView", "Display Settings"), icon: "" },
                { key: "audio", title: qsTranslate("SettingsView", "Audio Settings"), icon: "" },
                { key: "host", title: qsTranslate("SettingsView", "Host Settings"), icon: "" },
                { key: "input", title: qsTranslate("SettingsView", "Input Settings"), icon: "" },
                { key: "gamepad", title: qsTranslate("SettingsView", "Gamepad Settings"), icon: "" },
                { key: "peripherals", title: qsTranslate("SettingsView", "Peripherals Settings"), icon: "" },
                { key: "advanced", title: qsTranslate("SettingsView", "Compatibility and diagnostics"), icon: "" },
                { key: "shortcuts", title: qsTranslate("SettingsView", "Shortcuts"), icon: "" },
                { key: "ui", title: qsTranslate("SettingsView", "Interface"), icon: "" },
                { key: "ecosystem", title: qsTranslate("SettingsView", "AlkaidLab Ecosystem"), icon: "" },
                { key: "about", title: qsTranslate("SettingsView", "About"), icon: "" }
            ]
        }
    }

    function test_railItemHeights() {
        var rail = createTemporaryObject(fullRailComponent, this, { width: 208, height: defaultRailHeight })
        verify(rail)
        var list = rail.children[0]
        tryCompare(list, "count", 12)
        wait(100)
        for (var i = 0; i < list.count; ++i) {
            var item = list.itemAtIndex(i)
            verify(item !== null, "rail item " + i + " is not instantiated")
            compare(item.height, 42)
        }
        compare(list.contentHeight, 12 * 42 + 11 * 4)
    }
}
