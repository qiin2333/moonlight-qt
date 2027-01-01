pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import ShortcutBindings 1.0
import "."
import ".."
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
    signal editRequested(string action, string title, Item target)
    property string saveError: ""

    function conflict(key, mapping) {
        // Both the local bindings and the physical host key mapping can change.
        return mapping && ShortcutBindings.labels ? ShortcutBindings.hostConflict(key) : ""
    }

    function conflictText(id) {
        return qsTr("Blocked by “%1”. Edit the local shortcut to free these keys.")
                .arg(ShortcutBindings.title(id))
    }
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
        property string actionId: ""
        property string blockedBy: ""
        readonly property bool modified: !!ShortcutBindings.modified[actionId]
        property string keys: ShortcutBindings.labels[actionId] || qsTr("Not set")
        searchFocusTarget: editButton.visible ? editButton : shortcutRow
        property int shortcutScope: ShortcutFilterBar.Stream
        property bool sunshine: false
        readonly property bool matchesFilter: applicable && card.filters.includes(shortcutScope)
                                              && card.filters.matches(shortcutRow)
        // Search indexes applicable rows even when another filter is selected.
        applicable: keys !== ""
        visible: matchesFilter
        searchKeywords: keys + (modified ? " " + qsTr("Modified") : "")
        Accessible.role: Accessible.StaticText
        Accessible.name: title + ", " + keys
        Accessible.description: description

        Row {
            spacing: Theme.spaceMd
            Column {
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spaceXs
                Text {
                    anchors.right: parent.right
                    width: Math.min(implicitWidth, Math.max(1, shortcutRow.width - 2 * Theme.spaceMd
                                    - (editButton.visible ? editButton.width + Theme.spaceMd : 0)))
                    text: shortcutRow.keys
                    textFormat: Text.PlainText
                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    color: keyMouse.containsMouse ? Theme.accent : Theme.text
                    font.family: Theme.fontMono
                    font.pointSize: Theme.fontBody

                    MouseArea {
                        id: keyMouse
                        anchors.fill: parent
                        enabled: !!shortcutRow.actionId
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: editButton.clicked()
                    }
                }
                Text {
                    anchors.right: parent.right
                    visible: shortcutRow.modified
                    text: qsTr("Modified")
                    color: Theme.accent
                    font.family: Theme.fontSans
                    font.pointSize: Theme.fontSettingsSubtitle
                }
            }
            NavigableToolButton {
                id: editButton
                readonly property string editActionId: shortcutRow.blockedBy || shortcutRow.actionId
                readonly property string actionTitle: shortcutRow.blockedBy
                                                      ? ShortcutBindings.title(shortcutRow.blockedBy)
                                                      : shortcutRow.title
                visible: !!editActionId
                anchors.verticalCenter: parent.verticalCenter
                width: 40
                height: 40
                iconSource: "qrc:/res/fluent/tb-edit.svg"
                iconSize: 20
                ToolTip.delay: 600
                ToolTip.visible: hovered
                ToolTip.text: qsTranslate("SelectAddressDialog", "Edit") + " · " + actionTitle
                Accessible.name: ToolTip.text + ", " + shortcutRow.keys
                onClicked: card.editRequested(editActionId, actionTitle, editButton)
            }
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
            actionId: modelData.action
        }
    }

    ShortcutRow {
        title: qsTr("Toggle overlay menu")
        actionId: "O"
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
        blockedBy: card.conflict(Qt.Key_N, keys)
        description: blockedBy ? card.conflictText(blockedBy) : qsTr("Requires a compatible Sunshine host.")
    }

    ShortcutRow {
        sunshine: true
        title: qsTr("Switch host display")
        keys: SystemProperties.sunshineDisplayShortcutText
        searchKeywords: "Sunshine " + keys
        readonly property var searchAliases: ["F1", "F2", "F3", "F4", "F5", "F6", "F7",
                                              "F8", "F9", "F10", "F11", "F12", "F13"]
        readonly property var blockedKeys: searchAliases.filter((name, i) => card.conflict(Qt.Key_F1 + i, keys))
        blockedBy: blockedKeys.length ? card.conflict(Qt.Key_F1 + searchAliases.indexOf(blockedKeys[0]), keys) : ""
        description: blockedBy ? blockedKeys.map(name => name + " · " + card.conflictText(
                                      card.conflict(Qt.Key_F1 + searchAliases.indexOf(name), keys))).join("\n")
                               : qsTr("Unavailable when the host pins the display.")
    }

    ShortcutRow {
        sunshine: true
        title: qsTr("Toggle virtual display (Foundation Sunshine)")
        keys: SystemProperties.sunshineVddShortcutText
        searchKeywords: "Sunshine VDD " + keys
        blockedBy: card.conflict(Qt.Key_V, keys)
        description: blockedBy ? card.conflictText(blockedBy)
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
            applicable: modelData.available !== false
            title: modelData.title
            description: modelData.description || ""
            actionId: modelData.action
        }
    }

    ShortcutRow {
        shortcutScope: ShortcutFilterBar.MainWindow
        title: qsTranslate("ShortcutFilterBar", "Search shortcuts")
        actionId: "find"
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

    Flow {
        width: parent.width
        spacing: Theme.spaceSm
        visible: card.filters.selection !== ShortcutFilterBar.Gamepad && (ShortcutBindings.canUndo || Object.keys(ShortcutBindings.modified).length > 0)
        PerfStatsFlatButton {
            text: qsTr("Restore all defaults")
            visible: Object.keys(ShortcutBindings.modified).length > 0
            warn: true
            onClicked: resetDialog.open()
        }
        PerfStatsFlatButton {
            text: qsTr("Undo")
            visible: ShortcutBindings.canUndo
            onClicked: card.saveError = ShortcutBindings.undo()
        }
        Text {
            width: parent.width
            text: card.saveError
            color: Theme.danger
            visible: !!text
            wrapMode: Text.Wrap
        }
    }

    NavigableMessageDialog {
        id: resetDialog
        title: qsTr("Restore all defaults")
        text: qsTr("Reset keyboard shortcuts in all categories, including hidden results?")
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: card.saveError = ShortcutBindings.resetAll()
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
