pragma ComponentBehavior: Bound
import QtQuick
import "."
import "../theme"

import SdlGamepadKeyNavigation 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0

SettingsCard {
    id: card
    title: qsTr("Shortcuts")
    showHeader: false // The fixed filter header displays the searchable card title.
    searchCategory: "shortcuts"
    searchKeywords: "Shortcuts Hotkeys Keyboard Gamepad"

    required property ShortcutFilterBar filters
    property var mainWindowShortcuts: []
    readonly property var keyboardShortcuts: SystemProperties.streamingKeyboardShortcuts()

    // Use explicit row matches, not visible: hiding the settings category
    // temporarily hides all descendants, including the search results.
    function hasRows(scope, sunshine) {
        for (const row of cardContent) {
            if (row.shortcutScope === scope && row.sunshine === sunshine && row.matchesFilter)
                return true
        }
        return false
    }
    readonly property bool hasStream: hasRows(ShortcutFilterBar.Stream, false)
    readonly property bool hasSunshine: hasRows(ShortcutFilterBar.Stream, true)
    readonly property bool hasWindow: hasRows(ShortcutFilterBar.MainWindow, false)
    readonly property bool hasGamepad: hasRows(ShortcutFilterBar.Gamepad, false)

    // 手柄文案的刷新锚点：gamepadUiStyle 是带 NOTIFY 的属性（恒 >= 0），
    // 绑定里引用它后，插拔手柄或风格变化时按键名会重新求值。未连接时按
    // Xbox 名称回落，保证隐藏分类时设置搜索的关键词快照也有值。
    readonly property int gamepadUiStyle: SdlGamepadKeyNavigation.gamepadUiStyle
    readonly property string startButton: gamepadUiStyle >= 0
                                          ? SdlGamepadKeyNavigation.startButtonName() : ""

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
        property int shortcutScope: ShortcutFilterBar.Stream
        property bool sunshine: false
        readonly property bool matchesFilter: applicable && card.filters.includes(shortcutScope)
                                              && card.filters.matches(shortcutRow)
        // Search indexes applicable rows even when another filter is selected.
        applicable: keys !== ""
        visible: matchesFilter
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

    SectionTitle {
        text: qsTr("Keyboard shortcuts while streaming")
        visible: card.hasStream
    }

    Repeater {
        model: card.keyboardShortcuts
        ShortcutRow {
            required property var modelData
            title: qsTranslate("ShortcutReference", modelData.title)
            description: modelData.description ? qsTranslate("ShortcutReference", modelData.description) : ""
            keys: modelData.keys
        }
    }

    ShortcutRow {
        title: qsTr("Toggle overlay menu")
        keys: SystemProperties.streamingShortcutText(Qt.Key_O)
        description: qsTr("Requires the overlay menu to be enabled.")
    }

    SectionTitle {
        text: qsTr("Sunshine host shortcuts")
        visible: card.hasSunshine
        topSpacing: card.hasStream ? Theme.spaceMd : 0
    }

    ShortcutRow {
        sunshine: true
        title: qsTr("Toggle Sunshine video cursor")
        keys: SystemProperties.sunshineCursorShortcutText
        description: qsTr("Requires a compatible Sunshine host.")
    }

    ShortcutRow {
        sunshine: true
        title: qsTr("Switch host display")
        keys: SystemProperties.sunshineDisplayShortcutText
        searchKeywords: "Sunshine " + keys
        readonly property var searchAliases: ["F1", "F2", "F3", "F4", "F5", "F6", "F7",
                                              "F8", "F9", "F10", "F11", "F12", "F13"]
        description: qsTr("Unavailable when the host pins the display.")
    }

    ShortcutRow {
        sunshine: true
        title: qsTr("Toggle virtual display (Foundation Sunshine)")
        keys: SystemProperties.sunshineVddShortcutText
        searchKeywords: "Sunshine VDD " + keys
        description: keys === SystemProperties.streamingShortcutText(Qt.Key_V)
                     ? qsTr("Moonlight uses this shortcut to paste text. It does not reach the host.")
                     : qsTr("Requires the virtual display driver on the host.")
    }

    SectionTitle {
        text: qsTr("Keyboard shortcuts in the main window")
        visible: card.filters.selection === ShortcutFilterBar.All && card.hasWindow
        topSpacing: card.hasStream || card.hasSunshine ? Theme.spaceMd : 0
    }

    Repeater {
        model: card.mainWindowShortcuts
        ShortcutRow {
            shortcutScope: ShortcutFilterBar.MainWindow
            required property var modelData
            title: modelData.title
            description: modelData.description || ""
            keys: modelData.keys
        }
    }

    ShortcutRow {
        shortcutScope: ShortcutFilterBar.MainWindow
        title: qsTranslate("ShortcutFilterBar", "Search shortcuts")
        keys: card.filters.findShortcutText
    }

    SectionTitle {
        text: qsTr("Gamepad shortcuts while streaming")
        visible: card.filters.selection === ShortcutFilterBar.All && card.hasGamepad
        topSpacing: card.hasStream || card.hasSunshine || card.hasWindow ? Theme.spaceMd : 0
    }

    ShortcutRow {
        shortcutScope: ShortcutFilterBar.Gamepad
        title: qsTr("Disconnect stream")
        keys: gamepadUiStyle >= 0 && SdlGamepadKeyNavigation.gamepadQuitComboEnabled()
              ? SdlGamepadKeyNavigation.quitComboText(StreamingPreferences.gamepadQuitCombo,
                                                     StreamingPreferences.swapFaceButtons) : ""
        applicable: SdlGamepadKeyNavigation.gamepadQuitComboEnabled()
    }

    ShortcutRow {
        shortcutScope: ShortcutFilterBar.Gamepad
        title: qsTr("Toggle performance stats")
        keys: gamepadUiStyle >= 0 ? [SdlGamepadKeyNavigation.selectButtonName(),
                              SdlGamepadKeyNavigation.leftShoulderName(),
                              SdlGamepadKeyNavigation.rightShoulderName(),
                              SdlGamepadKeyNavigation.faceButtonGlyph(StreamingPreferences.swapFaceButtons ? 3 : 2)].join(" + ") : ""
        applicable: true
    }

    ShortcutRow {
        shortcutScope: ShortcutFilterBar.Gamepad
        title: qsTr("Open overlay menu")
        description: qsTr("Requires the overlay menu to be enabled and Gamepad Mouse to be off.")
        keys: qsTr("Hold %1").arg(card.startButton)
    }

    ShortcutRow {
        shortcutScope: ShortcutFilterBar.Gamepad
        title: qsTr("Toggle Gamepad Mouse")
        description: qsTr("Requires Gamepad Mouse to be enabled.")
        keys: qsTr("Hold %1").arg(card.startButton)
    }

    Text {
        visible: !card.hasStream && !card.hasSunshine && !card.hasWindow && !card.hasGamepad
        width: parent ? parent.width : 0
        topPadding: Theme.spaceXl
        bottomPadding: Theme.spaceXl
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        text: qsTr("No matching shortcuts")
        color: Theme.textDim
        font.family: Theme.fontSans
        font.pointSize: Theme.fontBody
    }

}
