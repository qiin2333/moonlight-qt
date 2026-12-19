import QtQuick
import "."
import "../theme"

import SdlGamepadKeyNavigation 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0

SettingsCard {
    id: card
    title: qsTr("Shortcuts")
    searchCategory: "shortcuts"
    searchKeywords: "Shortcuts Hotkeys Keyboard Gamepad"

    property var mainWindowShortcuts: []
    readonly property var keyboardShortcuts: SystemProperties.streamingKeyboardShortcuts()

    readonly property var extraKeyboardShortcuts: [
        { title: qsTr("Toggle overlay menu"), keys: SystemProperties.streamingShortcutText(Qt.Key_O),
          description: qsTr("Requires the overlay menu to be enabled.") },
        { title: qsTr("Toggle Sunshine video cursor"), keys: SystemProperties.streamingForwardedShortcutText(Qt.Key_N),
          description: qsTr("Requires a compatible Sunshine host.") }
    ]

    // 手柄文案的刷新锚点：gamepadUiStyle 是带 NOTIFY 的属性（恒 >= 0），
    // 绑定里引用它后，插拔手柄或风格变化时按键名会重新求值。未连接时按
    // Xbox 名称回落，保证隐藏分类时设置搜索的关键词快照也有值。
    readonly property int gamepadUiStyle: SdlGamepadKeyNavigation.gamepadUiStyle
    readonly property string startButton: gamepadUiStyle >= 0
                                          ? SdlGamepadKeyNavigation.startButtonName() : ""

    // 只读列表没有行内可聚焦控件：整卡作为键盘/手柄的滚动焦点目标，
    // 进入分类时由 SettingsView 把焦点交到卡上（Esc 回到分类栏）。
    activeFocusOnTab: true
    signal scrollByRequested(int pixels)
    Keys.onUpPressed: scrollByRequested(-140)
    Keys.onDownPressed: scrollByRequested(140)

    // 设置页 UI 导航模式下手柄上下发的是 Tab/Shift+Tab；卡片持有焦点期间
    // 挂起 UI 导航，让上下键变回真实方向键驱动滚动（resumeUiNavMode 有
    // 下界钳制，重复恢复也安全）。Esc/B 仍会回到分类栏。
    onActiveFocusChanged: {
        if (activeFocus) {
            SdlGamepadKeyNavigation.suspendUiNavMode()
        }
        else {
            SdlGamepadKeyNavigation.resumeUiNavMode()
        }
    }

    // 分类切走后整页会隐藏；主动清掉焦点标记，避免隐藏的卡片继续持有
    // 焦点（挂着 UI 导航会挡住其他页面的手柄操作）。
    onVisibleChanged: {
        if (!visible) {
            focus = false
        }
    }

    // 分组标题。字号和字重与卡片标题同档，否则会淹没在下面一排同是亮色的行标题里；
    // 用正文亮色而不是强调色，避免和卡片标题「快捷键」看起来是同一级。
    component SectionTitle: Item {
        id: sectionTitle

        property string text: ""
        // 首个分组紧随卡片标题，其余分组上方多留一格把段落切开。
        property int topSpacing: 0

        width: parent ? parent.width : 0
        implicitHeight: topSpacing + sectionText.implicitHeight

        Rectangle {
            y: sectionTitle.topSpacing
            width: Theme.accentBar
            height: sectionText.implicitHeight
            color: Theme.accent
        }

        Text {
            id: sectionText
            x: Theme.accentBar + Theme.spaceSm
            y: sectionTitle.topSpacing
            width: Math.max(0, parent.width - x)
            text: sectionTitle.text
            color: Theme.text
            font.family: Theme.fontSans
            font.pointSize: Theme.fontCardTitle
            font.weight: Font.ExtraBold
            font.capitalization: Font.AllUppercase
            font.letterSpacing: Theme.tracking(Theme.fontCardTitle, 0.08)
            wrapMode: Text.Wrap
        }
    }

    component ShortcutRow: SettingsRow {
        id: shortcutRow
        required property string keys
        applicable: keys !== ""
        searchKeywords: keys
        Accessible.role: Accessible.StaticText
        Accessible.name: title + ", " + keys
        Accessible.description: description

        Text {
            width: Math.min(implicitWidth, Math.max(1, shortcutRow.width - 2 * Theme.spaceMd))
            text: shortcutRow.keys
            textFormat: Text.PlainText
            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            color: Theme.text
            font.family: Theme.fontMono
            font.pointSize: Theme.fontBody
        }
    }

    SectionTitle { text: qsTr("Keyboard shortcuts while streaming") }

    Repeater {
        model: card.keyboardShortcuts
        ShortcutRow {
            required property var modelData
            title: qsTranslate("ShortcutReference", modelData.title)
            description: modelData.description ? qsTranslate("ShortcutReference", modelData.description) : ""
            keys: modelData.keys
        }
    }

    Repeater {
        model: card.extraKeyboardShortcuts
        ShortcutRow {
            required property var modelData
            title: modelData.title
            description: modelData.description
            keys: modelData.keys
        }
    }

    SectionTitle {
        text: qsTr("Keyboard shortcuts in the main window")
        visible: card.mainWindowShortcuts.length > 0
        topSpacing: Theme.spaceMd
    }

    Repeater {
        model: card.mainWindowShortcuts
        ShortcutRow {
            required property var modelData
            title: modelData.title
            description: modelData.description || ""
            keys: modelData.keys
        }
    }

    SectionTitle {
        text: qsTr("Gamepad shortcuts while streaming")
        topSpacing: Theme.spaceMd
    }

    ShortcutRow {
        title: qsTr("Disconnect stream")
        keys: gamepadUiStyle >= 0 && SdlGamepadKeyNavigation.gamepadQuitComboEnabled()
              ? SdlGamepadKeyNavigation.quitComboText(StreamingPreferences.gamepadQuitCombo,
                                                     StreamingPreferences.swapFaceButtons) : ""
        applicable: SdlGamepadKeyNavigation.gamepadQuitComboEnabled()
    }

    ShortcutRow {
        title: qsTr("Toggle performance stats")
        keys: gamepadUiStyle >= 0 ? [SdlGamepadKeyNavigation.selectButtonName(),
                              SdlGamepadKeyNavigation.leftShoulderName(),
                              SdlGamepadKeyNavigation.rightShoulderName(),
                              SdlGamepadKeyNavigation.faceButtonGlyph(StreamingPreferences.swapFaceButtons ? 3 : 2)].join(" + ") : ""
        applicable: true
    }

    ShortcutRow {
        title: qsTr("Open overlay menu")
        description: qsTr("Requires the overlay menu to be enabled and Gamepad Mouse to be off.")
        keys: qsTr("Hold %1").arg(card.startButton)
    }

    ShortcutRow {
        title: qsTr("Toggle Gamepad Mouse")
        description: qsTr("Requires Gamepad Mouse to be enabled.")
        keys: qsTr("Hold %1").arg(card.startButton)
    }

}
