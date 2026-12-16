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
        { title: qsTr("Toggle Sunshine video cursor"), keys: SystemProperties.streamingShortcutText(Qt.Key_N),
          description: qsTr("Requires a compatible Sunshine host.") }
    ]

    // Refresh controller labels when entering the category, keeping the rows
    // alive so settings search can still scroll to them.
    readonly property string startButton: visible ? SdlGamepadKeyNavigation.startButtonName() : ""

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
        keys: SdlGamepadKeyNavigation.gamepadQuitComboEnabled() && card.visible
              ? SdlGamepadKeyNavigation.quitComboText(StreamingPreferences.gamepadQuitCombo,
                                                     StreamingPreferences.swapFaceButtons) : ""
        applicable: SdlGamepadKeyNavigation.gamepadQuitComboEnabled()
    }

    ShortcutRow {
        title: qsTr("Toggle performance stats")
        keys: card.visible ? [SdlGamepadKeyNavigation.selectButtonName(),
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
