import QtQuick
import QtQuick.Controls
import QtQuick.Layouts 1.3
import QtQuick.Window 2.2
import QtQuick.Controls.Material as MaterialStyle

import ShortcutBindings 1.0
import ComputerManager 1.0
import AutoUpdateChecker 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0
import WindowPlacement 1.0
import WindowsWindowChrome 1.0

import "theme"
import "Brand.js" as Brand

ApplicationWindow {
    property bool pollingActive: false
    property bool revealAfterFirstFrame: false
    property bool configurationChecksStarted: false
    property bool initialBackgroundChoiceHandled: false
    property bool exiting: false
    property Component trayIconComponent: null
    // Only idle desktop pages may use tray close. Stream/QuitSegue own
    // the main window's visibility during session transitions.
    readonly property bool trayCloseAllowed: runConfigChecks && SystemProperties.hasDesktopEnvironment &&
                                             !window.exiting &&
                                             (stackView.currentItem instanceof PcView ||
                                              stackView.currentItem instanceof AppView ||
                                              stackView.currentItem instanceof SettingsView)
    readonly property bool trayIntegrationAvailable: trayState.available
    readonly property var settingsItem: stackView.currentItem instanceof SettingsView
                                         ? stackView.currentItem : null
    readonly property string settingsSearchShortcutText: settingsSearchShortcut.nativeText
    readonly property bool editingShortcut: settingsItem !== null && settingsItem.shortcutEditorOpen
    // StandardKey.Preferences 在 macOS 上是 ⌘,；在 Windows/Linux 上只是单独的
    // Settings 键，普通键盘没有这个键，不值得列进快捷键表。
    readonly property bool settingsShortcutHasModifiers: !!ShortcutBindings.defaultText("settings")
                                                         && ShortcutBindings.defaultText("settings") !== qsTranslate("QShortcut", "Settings")
    readonly property var mainWindowShortcuts: [
        { title: qsTr("Add PC manually"), action: "new",
          description: qsTranslate("ShortcutReference", "On the host list.") },
        { title: qsTr("Help"), action: "help", available: SystemProperties.hasBrowser },
        { title: qsTr("Settings"), action: "settings", available: settingsShortcutHasModifiers },
        { title: qsTranslate("SettingsView", "Search settings..."), action: "search",
          description: qsTranslate("ShortcutReference", "While settings are open.") }
    ]

    // 搜索快捷键属于主窗口级别，避免焦点落在设置控件或文本框时失效。
    // Windows/Linux 使用 Ctrl+K，macOS 使用 Cmd+K，并且只在设置页注册。
    Shortcut {
        id: settingsSearchShortcut
        sequences: ShortcutBindings.sequences.search
        enabled: window.settingsItem !== null && !window.editingShortcut && !portableUpdateDialog.visible
        onActivated: window.settingsItem.openSearch()
    }

    Timer {
        id: revealFallbackTimer
        interval: 1000
        repeat: false
        onTriggered: {
            window.revealAfterFirstFrame = false
            window.opacity = 1
        }
    }

    // Set by SettingsView to force the back operation to pop all
    // pages except the initial view. This is required when doing
    // a retranslate() because AppView breaks for some reason.
    property bool clearOnBack: false

    id: window
    // macOS 原生标题栏会居中显示窗口标题，和工具栏面包屑里的字标叠成双标题；
    // 清空原生标题，让工具栏做唯一的品牌位。Windows/Linux 无此问题。
    title: SystemProperties.isDarwin ? "" : Qt.application.displayName
    width: 1280
    height: 640

    WindowPlacement {
        id: windowPlacement
        window: window
        enabled: StreamingPreferences.rememberWindowPosition &&
                 SystemProperties.hasDesktopEnvironment &&
                 (!SystemProperties.isRunningWayland || SystemProperties.isRunningXWayland)
    }

    WindowsWindowChrome {
        id: windowsWindowChrome
        window: window
        titleBar: titleDragRegion
    }

    // Windows 保留标准顶层窗口状态和系统命令，只由 WindowsWindowChrome 移除
    // 非客户区并绘制自定义标题栏。macOS 和 Linux 保留扩展客户区，由各自窗口
    // 系统继续处理原生标题栏行为。
    flags: Qt.platform.os === "windows"
           ? Qt.Window
           : Qt.Window | Qt.ExpandedClientAreaHint | Qt.NoTitleBarBackgroundHint

    // 加了上面那两个 flag 之后窗口的可绘制区域顶到了最上沿，但 ApplicationWindow 仍然
    // 把 contentItem 往下缩了一个安全区（实测 macOS 上 contentItem.y = 32，正好是系统
    // 标题栏那条带子的高度）。结果是工具栏其实从 32pt 才开始，上面留着一条空带。
    //
    // 我们要的是「工具栏本身就是标题栏」，所以把顶层的几层都往上顶回去，一切仍然从
    // 窗口真正的顶边开始量。全屏时 contentItem.y 会变回 0，这个绑定跟着走。
    readonly property real chromeInset: contentItem.y

    onFrameSwapped: {
        if (revealAfterFirstFrame) {
            revealAfterFirstFrame = false
            revealFallbackTimer.stop()
            opacity = 1
        }
    }

    // FluentWinUI3's ApplicationWindow is just "color: palette.window", and on macOS
    // that palette follows the system appearance regardless of the color scheme we
    // ask for. Pin it so pages we haven't given a background of their own (the
    // connection spinner, the quit page) are never white-on-white.
    color: Theme.ink

    // This function runs prior to creation of the initial StackView item
    function doEarlyInit() {
        // Override the background color to Material 2 colors for Qt 6.5+
        // in order to improve contrast between GFE's placeholder box art
        // and the background of the app grid.
        if (SystemProperties.usesMaterial3Theme) {
            MaterialStyle.Material.background = "#303030"
        }

        SdlGamepadKeyNavigation.enable()
    }

    function startConfigurationChecks() {
        if (configurationChecksStarted) {
            return
        }
        configurationChecksStarted = true

        if (!runConfigChecks) {
            return
        }

        if (StreamingPreferences.autoUpdateCheck) AutoUpdateChecker.start()

        if (SystemProperties.isWow64) {
            wow64Dialog.open()
        }

        // Hardware acceleration and unmapped gamepads are checked asynchronously.
        SystemProperties.hasHardwareAccelerationChanged.connect(hasHardwareAccelerationChanged)
        SystemProperties.unmappedGamepadsChanged.connect(hasUnmappedGamepadsChanged)
        SystemProperties.startAsyncLoad()
    }

    function commitInitialBackgroundSource(source) {
        if (initialBackgroundChoiceHandled) {
            return
        }

        initialBackgroundChoiceHandled = true
        StreamingPreferences.backgroundSource = source
        StreamingPreferences.save()
    }

    Component.onCompleted: {
        // Always fit the initial window to the current screen. When the preference
        // is enabled, restore the last normal window geometry before showing it.
        windowsWindowChrome.activate()
        var startMaximized = windowPlacement.restore(
                    StreamingPreferences.uiDisplayMode === StreamingPreferences.UI_MAXIMIZED)
        SystemProperties.observeDisplayWindow(window)

        // Show the window according to the user's preferences
        if (SystemProperties.hasDesktopEnvironment) {
            if (StreamingPreferences.uiDisplayMode === StreamingPreferences.UI_FULLSCREEN) {
                window.showFullScreen()
            }
            else if (startMaximized) {
                if (Qt.platform.os === "windows") {
                    window.opacity = 0
                    window.revealAfterFirstFrame = true
                    revealFallbackTimer.start()
                }
                window.showMaximized()
            }
            else {
                window.show()
            }
        } else {
            window.showFullScreen()
        }

        // Let a fresh install choose its background before any other startup
        // warning is opened. Existing installs and CLI launches skip this step.
        if (runConfigChecks && !StreamingPreferences.backgroundSetupCompleted) {
            Qt.callLater(function() { backgroundSourceDialog.open() })
        }
        else {
            startConfigurationChecks()
        }
    }

    function exitApplication() {
        exiting = true
        windowPlacement.flush()
        trayState.releaseTray()
        Qt.quit()
    }

    function minimizeToTray(previousFocus) {
        if (!trayCloseAllowed || trayState.minimizedToTray || SystemProperties.isApplicationQuitRequested()) {
            return
        }

        windowPlacement.flush()
        // Query again immediately before registering the tray and hiding the window.
        trayState.rememberFocus(previousFocus, window.Overlay.overlay)
        if (!trayState.beginMinimize()) {
            trayState.restoreFocus(window.activeFocusItem, window.Overlay.overlay, stackView)
            return
        }
        window.hide()
    }

    function restoreFromTray() {
        if (!trayCloseAllowed || !trayState.minimizedToTray || SystemProperties.isApplicationQuitRequested()) {
            return
        }

        trayState.restoreWindow(window)
        window.raise()
        window.requestActivate()
        trayState.restoreFocus(window.activeFocusItem, window.Overlay.overlay, stackView)
    }

    function chooseCloseAction(action, remember, previousFocus) {
        if (remember) {
            StreamingPreferences.closeAction = action
            StreamingPreferences.save()
        }
        if (action === StreamingPreferences.CA_MINIMIZE_TO_TRAY) {
            Qt.callLater(window.minimizeToTray, previousFocus)
        }
        else if (action === StreamingPreferences.CA_EXIT) {
            Qt.callLater(window.exitApplication)
        }
    }

    onClosing: function(close) {
        if (portableUpdateDialog.visible && !SystemProperties.isApplicationQuitRequested() &&
                !portableUpdateDialog.verifying) {
            close.accepted = false
            portableUpdateDialog.later()
            return
        }
        // Application-level quit requests must not be turned into tray close.
        // CLI, streaming transitions and desktops without a tray retain the
        // original close behavior.
        if (SystemProperties.isApplicationQuitRequested() || !trayCloseAllowed || portableUpdateDialog.busy ||
                StreamingPreferences.closeAction === StreamingPreferences.CA_EXIT ||
                !trayState.refreshAvailability()) {
            windowPlacement.flush()
            return
        }

        close.accepted = false
        if (StreamingPreferences.closeAction === StreamingPreferences.CA_MINIMIZE_TO_TRAY) {
            Qt.callLater(window.minimizeToTray, window.activeFocusItem)
        }
        else if (!closeActionDialog.visible) {
            closeActionDialog.openWithFocus(window.activeFocusItem)
        }
    }

    onSettingsItemChanged: {
        if (settingsItem) {
            trayState.refreshAvailability()
        }
    }

    TrayCloseState {
        id: trayState
        enabled: window.trayCloseAllowed
        // Track all visibility changes, including StreamSegue.sessionFinished().
        windowVisible: window.visible
        windowVisibility: window.visibility
        queryBackend: function() { return SystemProperties.systemTrayBackend() }
        createTrayIcon: function(parent) {
            // Steam Link and other embedded builds may not ship Qt.labs.platform.
            // Load the optional module only after desktop tray availability is checked.
            if (!window.trayIconComponent) {
                window.trayIconComponent = Qt.createComponent(Qt.resolvedUrl("TrayIcon.qml"))
            }
            if (window.trayIconComponent.status !== Component.Ready) {
                return null
            }
            return window.trayIconComponent.createObject(parent, {
                restoreWindow: window.restoreFromTray,
                exitMoonlight: window.exitApplication
            })
        }
        onRecoveryRequested: window.restoreFromTray()
    }

    CloseActionDialog {
        id: closeActionDialog
        onMinimizeRequested: function(remember, previousFocus) {
            window.chooseCloseAction(StreamingPreferences.CA_MINIMIZE_TO_TRAY, remember, previousFocus)
        }
        onExitRequested: function(remember) {
            window.chooseCloseAction(StreamingPreferences.CA_EXIT, remember)
        }
        onCancelRequested: function(previousFocus) {
            Qt.callLater(function() {
                if (window.trayCloseAllowed && !closeActionDialog.visible) {
                    trayState.rememberFocus(previousFocus, window.Overlay.overlay)
                    trayState.restoreFocus(window.activeFocusItem, window.Overlay.overlay, stackView)
                }
            })
        }
    }

    function hasHardwareAccelerationChanged() {
        if (!SystemProperties.hasHardwareAcceleration && StreamingPreferences.videoDecoderSelection !== StreamingPreferences.VDS_FORCE_SOFTWARE) {
            if (SystemProperties.isRunningXWayland) {
                xWaylandDialog.open()
            }
            else {
                noHwDecoderDialog.open()
            }
        }
    }

    function hasUnmappedGamepadsChanged() {
        if (SystemProperties.unmappedGamepads) {
            unmappedGamepadDialog.unmappedGamepads = SystemProperties.unmappedGamepads
            unmappedGamepadDialog.open()
        }
    }

    // It would be better to use TextMetrics here, but it always lays out
    // the text slightly more compactly than real Text does in ToolTip,
    // causing unexpected line breaks to be inserted
    Text {
        id: tooltipTextLayoutHelper
        visible: false
        font: ToolTip.toolTip.font
        text: ToolTip.toolTip.text
    }

    function goBackOrQuit() {
        if (stackView.depth > 1) {
            goBack()
        }
        else {
            quitConfirmationDialog.open()
        }
    }

    function goBack() {
        if (editingShortcut) {
            settingsItem.closeShortcutEditor()
            return
        }
        if (clearOnBack) {
            // Pop all items except the first one
            stackView.pop(null)
            clearOnBack = false
        }
        else {
            stackView.pop()
        }
    }

    // 全局壁纸。PcView 负责抓取、缓存和刷新，抓到之后写回这里，
    // 这样连接进度页、退出页、设置页共用同一张背景，而不是各自一片纯色。
    property string backgroundImageUrl: ""

    // PcView / AppView / SettingsView 各自已经按自己的配方铺了一层壁纸（半透明 + 压暗），
    // 它们背后再垫一张全尺寸原图的话两层会错位叠在一起。所以这层只服务于自己不画背景的页面
    // ——连接进度页、退出页。
    readonly property bool showGlobalBackground:
        !(stackView.currentItem && stackView.currentItem.usesOwnBackground === true)

    // 屏幕键盘单例,HardTextField 组件统一从这里取(见 theme/HardTextField.qml)
    readonly property alias gamepadOsk: gamepadKeyboard

    Image {
        anchors.fill: parent
        anchors.topMargin: -window.chromeInset
        source: window.backgroundImageUrl
        visible: source != "" && window.showGlobalBackground
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        cache: true
        z: -3
    }

    // 压暗壁纸，保证上层内容的可读性；强度和各个自绘背景页使用同一设置。
    Rectangle {
        anchors.fill: parent
        anchors.topMargin: -window.chromeInset
        color: Qt.rgba(Theme.ink.r, Theme.ink.g, Theme.ink.b,
                       StreamingPreferences.backgroundOverlayOpacity / 100.0)
        visible: window.showGlobalBackground
        z: -2
    }

    StackView {
        id: stackView
        anchors.fill: parent
        // 各页自己按 72 让出工具栏的高度，那个 72 是从窗口顶边算的
        anchors.topMargin: -window.chromeInset
        focus: true

        // 切页动效：neo-brutalism 要更短更机械，所以不缩放（缩放读起来是「软」的），
        // 改成 12px 横向位移 + 淡入，150ms OutQuad。
        pushEnter: Transition {
            ParallelAnimation {
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.durNormal; easing.type: Theme.easing }
                NumberAnimation { property: "x"; from: 12; to: 0; duration: Theme.durNormal; easing.type: Theme.easing }
            }
        }
        pushExit: Transition {
            ParallelAnimation {
                NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.durFast; easing.type: Easing.InQuad }
                NumberAnimation { property: "x"; from: 0; to: -12; duration: Theme.durFast; easing.type: Easing.InQuad }
            }
        }
        popEnter: Transition {
            ParallelAnimation {
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.durNormal; easing.type: Theme.easing }
                NumberAnimation { property: "x"; from: -12; to: 0; duration: Theme.durNormal; easing.type: Theme.easing }
            }
        }
        popExit: Transition {
            ParallelAnimation {
                NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.durFast; easing.type: Easing.InQuad }
                NumberAnimation { property: "x"; from: 0; to: 12; duration: Theme.durFast; easing.type: Easing.InQuad }
            }
        }

        // This configures the maximum width of the singleton attached QML ToolTip. If left unconstrained,
        // it will never insert a line break and just extend on forever.
        ToolTip.toolTip.contentWidth: Math.min(tooltipTextLayoutHelper.width, 400)
        ToolTip.toolTip.margins: 8

        ToolTip.toolTip.onVisibleChanged: {
            if (ToolTip.toolTip.visible) ToolTip.toolTip.y = toolBar.height - 5
        }

        Component.onCompleted: {
            // Perform our early initialization before constructing
            // the initial view and pushing it to the StackView
            doEarlyInit()
            push(initialView)
        }

        onCurrentItemChanged: {
            // Ensure focus travels to the next view when going back
            if (currentItem) {
                currentItem.forceActiveFocus()
            }
        }

        Keys.onEscapePressed: window.goBackOrQuit()
        Keys.onBackPressed: window.goBackOrQuit()

        Keys.onMenuPressed: {
            settingsButton.clicked()
        }

        // This is a keypress we've reserved for letting the
        // SdlGamepadKeyNavigation object tell us to show settings
        // when Menu is consumed by a focused control.
        Keys.onHangupPressed: {
            settingsButton.clicked()
        }
    }

    // This timer keeps us polling for 5 minutes of inactivity
    // to allow the user to work with Moonlight on a second display
    // while dealing with configuration issues. This will ensure
    // machines come online even if the input focus isn't on Moonlight.
    Timer {
        id: inactivityTimer
        interval: 5 * 60000
        onTriggered: {
            if (!active && pollingActive) {
                ComputerManager.stopPollingAsync()
                pollingActive = false
            }
        }
    }

    onVisibleChanged: {
        // When we become invisible while streaming is going on,
        // stop polling immediately.
        if (!visible) {
            inactivityTimer.stop()

            if (pollingActive) {
                ComputerManager.stopPollingAsync()
                pollingActive = false
            }
        }
        else if (active) {
            // When we become visible and active again, start polling
            inactivityTimer.stop()

            // Restart polling if it was stopped
            if (!pollingActive) {
                ComputerManager.startPolling()
                pollingActive = true
            }
        }

        // Poll for gamepad input only when the window is in focus
        SdlGamepadKeyNavigation.notifyWindowFocus(visible && active)
    }

    onActiveChanged: {
        if (active) {
            if (settingsItem) {
                trayState.refreshAvailability()
            }
            // Stop the inactivity timer
            inactivityTimer.stop()

            // Restart polling if it was stopped
            if (!pollingActive) {
                ComputerManager.startPolling()
                pollingActive = true
            }
        }
        else {
            // Start the inactivity timer to stop polling
            // if focus does not return within a few minutes.
            inactivityTimer.restart()
        }

        // Poll for gamepad input only when the window is in focus
        SdlGamepadKeyNavigation.notifyWindowFocus(visible && active)
    }

    function navigateTo(url, objectType)
    {
        var existingItem = stackView.find(function(item, index) {
            return item instanceof objectType
        })

        if (existingItem !== null) {
            // Pop to the existing item
            stackView.pop(existingItem)
        }
        else {
            // Create a new item
            stackView.push(url)
        }
    }

    // 添加工具栏作为浮动元素
    ToolBar {
        id: toolBar

        // A gamepad can focus a button in the toolbar, outside the StackView.
        Keys.onEscapePressed: window.goBackOrQuit()
        Keys.onBackPressed: window.goBackOrQuit()
        Keys.onMenuPressed: if (settingsButton.visible) settingsButton.clicked()
        Keys.onHangupPressed: if (settingsButton.visible) settingsButton.clicked()

        // 各个 segue 页面用 shown 而不是直接写 visible：直接 visible=false 的话
        // 工具栏会「啪」地消失，而 visible 变假之后就不再渲染，opacity 动画也没机会跑。
        property bool shown: true
        opacity: shown ? 1 : 0
        visible: opacity > 0

        Behavior on opacity {
            NumberAnimation { duration: 220; easing.type: Easing.InOutQuad }
        }

        height: 56
        anchors.top: parent.top
        anchors.topMargin: -window.chromeInset
        anchors.left: parent.left
        anchors.right: parent.right
        z: 1

        // Qt 6.9 起 Control 会把安全区当成 padding 自动加上去（实测这里 topPadding
        // 被设成了 32），于是这条 bar 里能用的高度只剩 24，字标和按钮被挤到下半部分，
        // 和红绿灯对不齐。这层 padding 的用意是「别把内容放到刘海/标题栏底下」，而我们
        // 恰恰是故意把工具栏当标题栏用的 —— 红绿灯的位置由下面 windowButtonInsetLeft
        // 自己让，所以这里四边都归零。
        topPadding: 0
        bottomPadding: 0
        leftPadding: 0
        rightPadding: 0

        // 给系统窗口按钮让位。Qt 的 SafeArea 只报了标题栏那条带子的高度
        // （实测 macOS 上 top=32、left=0），没有给出按钮的水平占位，只能自己留。
        //
        // macOS：红绿灯被 macwindowchrome.mm 挪到了 x=20 起（整组 60pt 宽，到 80 结束），
        // 这里再留一格间距 —— 20 + 60 + 20 = 100，减掉 RowLayout 自带的 spaceLg(16)
        // 就是 84。改动那边的 kButtonLeftMargin 时这个数要跟着改。
        //
        // Windows：右边是三颗 44px 的自绘窗口按钮。
        //
        // 全屏时两边都不留：macOS 全屏会把红绿灯藏起来（要鼠标移到顶边才浮出来），
        // 这时候还留着那段让位就是一段莫名其妙的空档 —— 界面全屏是个偏好项，
        // 真有人这么用。
        readonly property bool windowChromeVisible: window.visibility !== Window.FullScreen
        readonly property int customWindowControlsWidth: 132
        readonly property int windowButtonInsetLeft:
            (SystemProperties.isDarwin && windowChromeVisible) ? 84 : 0
        readonly property int windowButtonInsetRight:
            (Qt.platform.os === "windows" && windowChromeVisible)
                ? customWindowControlsWidth : 0

        // 以前这是一条「浮」在壁纸上的透明工具栏（topMargin: 5 + transparent 背景）。
        // 新风格里它是一条真正的 bar：贴住窗口顶边、底部一条 1px 分隔线，页面内容从
        // 线下面开始。底色留一半透明度让壁纸透上来 —— 全不透明的话这条 bar 会像一块
        // 贴在窗口上的黑板，和下面的壁纸完全割裂。不加模糊（这套风格里没有毛玻璃）。
        background: Rectangle {
            color: Qt.rgba(Theme.ink.r, Theme.ink.g, Theme.ink.b, 0.55)

            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: 1
                color: Theme.line
            }
        }

        RowLayout {
            spacing: Theme.spaceSm
            anchors.leftMargin: Theme.spaceLg + toolBar.windowButtonInsetLeft
            anchors.rightMargin: Theme.spaceLg + toolBar.windowButtonInsetRight
            anchors.fill: parent

            NavigableToolButton {
                // Only make the button visible if the user has navigated somewhere.
                visible: stackView.depth > 1

                iconSource: "qrc:/res/fluent/tb-back.svg"

                onClicked: goBack()

                Keys.onDownPressed: {
                    stackView.currentItem.forceActiveFocus(Qt.TabFocusReason)
                }
            }

            // 标题区域占满工具栏中所有非按钮空间。Windows 读取这块区域做原生
            // 非客户区命中；Linux 继续使用下面的 MouseArea；macOS 由 AppKit 接管。
            Item {
                id: titleDragRegion
                Layout.fillHeight: true
                Layout.fillWidth: true

                RowLayout {
                    anchors.fill: parent
                    spacing: Theme.spaceSm

                    Text {
                        id: wordmark
                        visible: toolBar.width > 700
                        text: "MOONLIGHT V+ FOR PC"
                        color: Theme.text
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontCardTitle
                        font.weight: Font.ExtraBold
                        font.letterSpacing: Theme.tracking(Theme.fontCardTitle, 0.1)
                        verticalAlignment: Text.AlignVCenter
                        Layout.fillHeight: true
                    }

                    Text {
                        visible: wordmark.visible
                        text: "/"
                        color: Theme.textFaint
                        font.family: Theme.fontMono
                        font.pointSize: Theme.fontCardTitle
                        verticalAlignment: Text.AlignVCenter
                        Layout.fillHeight: true
                        Layout.leftMargin: Theme.spaceXs
                        Layout.rightMargin: Theme.spaceXs
                    }

                    Text {
                        id: titleRowLabel
                        text: stackView.currentItem ? stackView.currentItem.objectName : ""
                        color: Theme.accent
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontRowTitle
                        font.weight: Font.Bold
                        font.capitalization: Font.AllUppercase
                        font.letterSpacing: Theme.tracking(Theme.fontRowTitle, 0.14)
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    enabled: Qt.platform.os !== "windows" && !SystemProperties.isDarwin

                    property point pressPosition
                    property bool systemMoveStarted: false

                    onPressed: function(mouse) {
                        pressPosition = Qt.point(mouse.x, mouse.y)
                        systemMoveStarted = false
                    }
                    onPositionChanged: function(mouse) {
                        if (!pressed || systemMoveStarted) {
                            return
                        }

                        var deltaX = Math.abs(mouse.x - pressPosition.x)
                        var deltaY = Math.abs(mouse.y - pressPosition.y)
                        if (Math.max(deltaX, deltaY) >= Qt.styleHints.startDragDistance) {
                            systemMoveStarted = true
                            window.startSystemMove()
                        }
                    }
                    onDoubleClicked: {
                        if (window.visibility === Window.Maximized) {
                            window.showNormal()
                        }
                        else {
                            window.showMaximized()
                        }
                    }
                }

            }

            Text {
                id: versionLabel
                visible: stackView.currentItem instanceof SettingsView
                text: qsTr("Version %1").arg(SystemProperties.versionString)
                color: Theme.textDim
                font.family: Theme.fontMono
                font.pointSize: Theme.fontCaption
                horizontalAlignment: Qt.AlignRight
                verticalAlignment: Text.AlignVCenter
                Layout.fillHeight: true
                Layout.rightMargin: Theme.spaceSm
            }

            NavigableToolButton {
                id: qqButton
                visible: SystemProperties.hasBrowser &&
                         stackView.currentItem instanceof SettingsView

                iconSource: "qrc:/res/qq-2.svg"

                ToolTip.delay: 1000
                ToolTip.timeout: 3000
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Join our QQ group")

                // TODO need to make sure browser is brought to foreground.
                onClicked: Qt.openUrlExternally("https://qm.qq.com/cgi-bin/qm/qr?k=wI7aTvDQdd900n1L_wjjJw3qNP0yOgUa&jump_from=webapi&authKey=CDBn7sGy7HpCKYTcFmoEdNuG/zmkrBWUC/W5A/oZZycKzXwuO/XFCA97IpJRktj3");

                Keys.onDownPressed: {
                    stackView.currentItem.forceActiveFocus(Qt.TabFocusReason)
                }
            }

            // The title absorbs the extra width. Keep Add PC and the buttons
            // to its right in the same place when a check finishes.
            NavigableToolButton {
                id: updateButton
                visible: addPcButton.visible && !!portableUpdateDialog.availableUpdate
                iconSource: "qrc:/res/fluent/tb-update.svg"
                icon.color: Theme.accentStrong
                ToolTip.delay: 500
                ToolTip.timeout: 3000
                ToolTip.visible: hovered && !portableUpdateDialog.visible
                ToolTip.text: portableUpdateDialog.availableUpdate
                              ? qsTranslate("AboutSettingsPage", "Update available: Version %1")
                                .arg(portableUpdateDialog.availableUpdate.version) : ""
                Accessible.name: ToolTip.text
                onClicked: portableUpdateDialog.reopen()
                Keys.onDownPressed: stackView.currentItem.forceActiveFocus(Qt.TabFocusReason)
            }

            NavigableToolButton {
                id: addPcButton
                visible: stackView.currentItem instanceof PcView

                iconSource:  "qrc:/res/fluent/tb-add-pc.svg"

                ToolTip.delay: 1000
                ToolTip.timeout: 3000
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Add PC manually") + (newPcShortcut.nativeText ? (" ("+newPcShortcut.nativeText+")") : "")

                Shortcut {
                    id: newPcShortcut
                    sequences: ShortcutBindings.sequences.new
                    // 与 settingsShortcut 一致：按钮隐藏时同步停用，避免在其他页面弹出添加对话框。
                    enabled: !window.editingShortcut && addPcButton.visible && !portableUpdateDialog.visible && !addPcDialog.visible && !stackView.currentItem.inviting
                    onActivated: addPcButton.clicked()
                }

                onClicked: {
                    addPcDialog.open()
                }

                Keys.onDownPressed: {
                    stackView.currentItem.forceActiveFocus(Qt.TabFocusReason)
                }
            }

            NavigableToolButton {
                id: helpButton
                visible: SystemProperties.hasBrowser

                iconSource: "qrc:/res/fluent/tb-help.svg"

                ToolTip.delay: 1000
                ToolTip.timeout: 3000
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Help") + (helpShortcut.nativeText ? (" ("+helpShortcut.nativeText+")") : "")

                Shortcut {
                    id: helpShortcut
                    sequences: ShortcutBindings.sequences.help
                    enabled: !window.editingShortcut && helpButton.visible && !portableUpdateDialog.visible
                    onActivated: helpButton.clicked()
                }

                // TODO need to make sure browser is brought to foreground.
                onClicked: Qt.openUrlExternally("https://github.com/moonlight-stream/moonlight-docs/wiki/Setup-Guide");

                Keys.onDownPressed: {
                    stackView.currentItem.forceActiveFocus(Qt.TabFocusReason)
                }
            }

            NavigableToolButton {
                id: ipSettingsButton
                visible: stackView.currentItem instanceof AppView

                iconSource: "qrc:/res/fluent/tb-network.svg"

                ToolTip.delay: 1000
                ToolTip.timeout: 3000
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Connection IP")

                onClicked: {
                    if (stackView.currentItem.openIpDialog) {
                        stackView.currentItem.openIpDialog()
                    }
                }

                Keys.onDownPressed: {
                    stackView.currentItem.forceActiveFocus(Qt.TabFocusReason)
                }
            }

            NavigableToolButton {
                id: displaySettingsButton
                visible: stackView.currentItem instanceof AppView

                iconSource: "qrc:/res/fluent/tb-display.svg"

                ToolTip.delay: 1000
                ToolTip.timeout: 3000
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Display Settings")

                onClicked: {
                    if (stackView.currentItem.openDisplayDialog) {
                        stackView.currentItem.openDisplayDialog()
                    }
                }

                Keys.onDownPressed: {
                    stackView.currentItem.forceActiveFocus(Qt.TabFocusReason)
                }
            }

            NavigableToolButton {
                id: settingsButton

                visible: !(stackView.currentItem instanceof SettingsView)

                iconSource:  "qrc:/res/fluent/tb-settings.svg"

                onClicked: navigateTo("qrc:/gui/SettingsView.qml", SettingsView)

                Keys.onDownPressed: {
                    stackView.currentItem.forceActiveFocus(Qt.TabFocusReason)
                }

                Shortcut {
                    id: settingsShortcut
                    sequences: ShortcutBindings.sequences.settings
                    // 设置页隐藏入口时同步停用快捷键，避免重复压入 SettingsView。
                    enabled: !window.editingShortcut && settingsButton.visible && !portableUpdateDialog.visible
                    onActivated: settingsButton.clicked()
                }

                ToolTip.delay: 1000
                ToolTip.timeout: 3000
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Settings") + (settingsShortcut.nativeText ? (" ("+settingsShortcut.nativeText+")") : "")
            }
        }

        Row {
            id: windowControls
            visible: Qt.platform.os === "windows" && toolBar.windowChromeVisible
            anchors.top: parent.top
            anchors.right: parent.right
            height: parent.height
            z: 2

            WindowControlButton {
                controlType: "minimize"
                accessibleName: qsTr("Minimize")
                highlightColor: Theme.acid
                onClicked: windowsWindowChrome.minimize()
            }

            WindowControlButton {
                controlType: windowsWindowChrome.maximized ? "restore" : "maximize"
                accessibleName: windowsWindowChrome.maximized
                                ? qsTr("Restore") : qsTr("Maximize")
                highlightColor: Theme.accent
                onClicked: windowsWindowChrome.toggleMaximized()
            }

            WindowControlButton {
                controlType: "close"
                accessibleName: qsTr("Close")
                highlightColor: Theme.danger
                onClicked: windowsWindowChrome.close()
            }
        }
    }

    ErrorMessageDialog {
        id: noHwDecoderDialog
        text: Brand.text(qsTr("No functioning hardware accelerated video decoder was detected by Moonlight. " +
                              "Your streaming performance may be severely degraded in this configuration."))
        helpText: qsTr("Click the Help button for more information on solving this problem.")
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Fixing-Hardware-Decoding-Problems"
    }

    // A pending result must never take focus from pairing or a running stream.
    Timer {
        interval: 350
        repeat: true
        running: !!portableUpdateDialog.pendingOffer && window.active && window.visible && !window.exiting &&
                 (stackView.currentItem instanceof PcView ||
                  (portableUpdateDialog.pendingOffer.manual && !!window.settingsItem))
        onTriggered: {
            if (stackView.busy || window.Overlay.overlay.visible || portableUpdateDialog.visible) return
            portableUpdateDialog.present(portableUpdateDialog.pendingOffer)
        }
    }

    UpdateDialog {
        id: portableUpdateDialog
        checker: AutoUpdateChecker
        hasBrowser: SystemProperties.hasBrowser
        onNotesRequested: function(version) { AutoUpdateChecker.requestReleaseNotes(version) }
        onOpenLink: function(url) { Qt.openUrlExternally(url) }
        onSkipped: function(version) {
            updateNotice.show(qsTr("Skipped version %1").arg(version), 3000)
        }

        Component.onCompleted: {
            AutoUpdateChecker.updateOffered.connect(portableUpdateDialog.queueOffer)
            AutoUpdateChecker.releaseNotesReady.connect(portableUpdateDialog.receiveNotes)
            AutoUpdateChecker.onUpdateCheckStarted.connect(function() { portableUpdateDialog.pendingOffer = null })
            AutoUpdateChecker.onUpdateCheckFinished.connect(function(available) {
                if (!available) portableUpdateDialog.availableUpdate = null
            })
            AutoUpdateChecker.downloadProgress.connect(function(value) { portableUpdateDialog.progress = value })
            AutoUpdateChecker.verifying.connect(function() {
                portableUpdateDialog.verifying = true
                portableUpdateDialog.downloading = false
                portableUpdateDialog.progress = 100
            })
            AutoUpdateChecker.verified.connect(function() { portableUpdateDialog.inspected = true })
            AutoUpdateChecker.onPortableUpdateStatusChanged.connect(function(message) {
                portableUpdateDialog.status = message
            })
            AutoUpdateChecker.onPortableUpdateFailed.connect(function(message) {
                portableUpdateDialog.failed()
                portableUpdateErrorDialog.text = message
                portableUpdateErrorDialog.open()
            })
        }
    }
    ToolTip {
        id: updateNotice
        parent: window.contentItem
        x: (parent.width - width) / 2
        y: parent.height - height - Theme.spaceXl
    }

    BackgroundSourceDialog {
        id: backgroundSourceDialog

        onSourceChosen: function(source) {
            window.commitInitialBackgroundSource(source)
        }

        Connections {
            target: backgroundSourceDialog
            function onClosed() {
                // Escape and window-manager close mean “decide later”: keep the
                // photography default, mark the picker handled, then continue startup.
                if (!window.initialBackgroundChoiceHandled) {
                    window.commitInitialBackgroundSource(StreamingPreferences.BGS_PHOTOGRAPHY)
                }
                window.startConfigurationChecks()
            }
        }
    }

    ErrorMessageDialog {
        id: portableUpdateErrorDialog
        text: ""
    }

    ErrorMessageDialog {
        id: xWaylandDialog
        text: qsTr("Hardware acceleration doesn't work on XWayland. Continuing on XWayland may result in poor streaming performance. " +
                   "Try running with QT_QPA_PLATFORM=wayland or switch to X11.")
        helpText: qsTr("Click the Help button for more information.")
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Fixing-Hardware-Decoding-Problems"
    }

    NavigableMessageDialog {
        id: wow64Dialog
        standardButtons: Dialog.Ok | Dialog.Cancel
        text: Brand.text(qsTr("This version of Moonlight isn't optimized for your PC. Please download the '%1' version of Moonlight for the best streaming performance.")).arg(SystemProperties.friendlyNativeArchName)
        onAccepted: {
            Qt.openUrlExternally("https://github.com/moonlight-stream/moonlight-qt/releases");
        }
    }

    ErrorMessageDialog {
        id: unmappedGamepadDialog
        property string unmappedGamepads : ""
        text: Brand.text(qsTr("Moonlight detected gamepads without a mapping:")) + "\n" + unmappedGamepads
        helpTextSeparator: "\n\n"
        helpText: qsTr("Click the Help button for information on how to map your gamepads.")
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Gamepad-Mapping"
    }

    // This dialog appears when quitting via keyboard or gamepad button
    NavigableMessageDialog {
        id: quitConfirmationDialog
        standardButtons: Dialog.Yes | Dialog.No
        text: qsTr("Are you sure you want to quit?")
        // For keyboard/gamepad navigation
        onAccepted: window.exitApplication()
    }

    // HACK: This belongs in StreamSegue but keeping a dialog around after the parent
    // dies can trigger bugs in Qt 5.12 that cause the app to crash. For now, we will
    // host this dialog in a QML component that is never destroyed.
    //
    // To repro: Start a stream, cut the network connection to trigger the "Connection
    // terminated" dialog, wait until the app grid times out back to the PC grid, then
    // try to dismiss the dialog.
    ErrorMessageDialog {
        id: streamSegueErrorDialog

        property bool quitAfter: false

        onClosed: {
            if (quitAfter) {
                window.exitApplication()
            }

            // StreamSegue assumes its dialog will be re-created each time we
            // start streaming, so fake it by wiping out the text each time.
            text = ""
        }
    }

    GamepadKeyboard {
        id: gamepadKeyboard
    }

    NavigableDialog {
        id: addPcDialog
        property string label: qsTr("Enter the IP address of your host PC:")

        standardButtons: Dialog.Ok | Dialog.Cancel

        onOpened: {
            // Force keyboard focus on the textbox so keyboard navigation works
            editText.forceActiveFocus()
            // 手柄插拔状态以对话框打开那一刻为准
            oskHint.visible = SdlGamepadKeyNavigation.gamepadUiNavigationEnabled() &&
                              SdlGamepadKeyNavigation.getConnectedGamepads() > 0
        }

        onClosed: {
            editText.clear()
        }

        onAccepted: {
            const input = editText.text.trim()
            if (input.toLowerCase().startsWith("moonlight://")) {
                stackView.currentItem.showInvitation(input)
            } else if (input) {
                ComputerManager.addNewHostManually(input)
            }
        }

        ColumnLayout {
            spacing: Theme.spaceSm

            Text {
                text: addPcDialog.label
                color: Theme.text
                font.family: Theme.fontSans
                font.pointSize: Theme.fontRowTitle
                font.weight: Font.DemiBold
                Layout.fillWidth: true
            }

            HardTextField {
                id: editText
                placeholderText: "192.168.1.100"
                echoMode: text.trim().toLowerCase().startsWith("moonlight://") ? TextInput.Password : TextInput.Normal
                passwordMaskDelay: 0
                KeyNavigation.priority: KeyNavigation.BeforeItem
                KeyNavigation.down: inviteButton.visible ? inviteButton : addPcDialog.standardButton(Dialog.Ok)
                Layout.fillWidth: true
                Layout.minimumWidth: 260
                focus: true

                Keys.onReturnPressed: {
                    addPcDialog.accept()
                }

                Keys.onEnterPressed: {
                    addPcDialog.accept()
                }
            }

            Text {
                id: oskHint
                visible: false
                text: qsTr("No keyboard? Press %1 to open the on-screen keyboard.").arg(SdlGamepadKeyNavigation.faceButtonGlyph(2))
                color: Theme.textFaint
                font.family: Theme.fontMono
                font.pointSize: Theme.fontBody
                Layout.fillWidth: true
            }

            HardButton {
                id: inviteButton
                Layout.fillWidth: true
                visible: ComputerManager.invitationsSupported
                text: qsTr("Use remote invitation link")
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.up: editText
                KeyNavigation.down: addPcDialog.standardButton(Dialog.Ok)
                onClicked: {
                    addPcDialog.close()
                    stackView.currentItem.showInvitation("")
                }
            }

            PartnershipCard {
                Layout.fillWidth: true
                Layout.preferredWidth: 360
                Layout.topMargin: Theme.spaceSm
                visible: StreamingPreferences.language === StreamingPreferences.LANG_ZH_CN ||
                         (StreamingPreferences.language === StreamingPreferences.LANG_AUTO &&
                          Qt.locale().name === "zh_CN")
            }
        }
    }
}
