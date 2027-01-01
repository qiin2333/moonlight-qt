import QtQuick 2.9
import QtQuick.Controls
import Qt.labs.platform 1.1
import "."
import ".."
import "../theme"
import "../Brand.js" as Brand

import StreamingPreferences 1.0
import ShortcutBindings 1.0
import SdlGamepadKeyNavigation 1.0
import ComputerManager 1.0
import SystemProperties 1.0
import ImageUtils 1.0

// 这六个分类保留在同一文件中，以维持现有 LegacySettingsPage 翻译上下文。
// 视觉和交互已经迁移到 SettingsCard / SettingsRow / ToggleRow。
Column {
    id: settingsPage

    signal languageChanged()
    signal performanceStatsEditRequested()

    // 从性能统计子页面返回时把焦点还给入口按钮
    function focusPerformanceStatsEditor() {
        perfStatsEditButton.forceActiveFocus(Qt.TabFocusReason)
    }

    readonly property bool hasMacWindowsKeys: typeof StreamingPreferences.macWindowsKeys === "string"
    readonly property bool pyrowavePreferred: StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_FORCE_PYROWAVE ||
        (StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_AUTO && StreamingPreferences.pyrowaveForcedByEnvironment)
    property string category: ""
    // 关闭捕获时保留用户上次选择的作用范围，重新开启后恢复原模式。
    property int captureSysKeysSelection: StreamingPreferences.CSK_FULLSCREEN
    // Remember the absolute cursor choice while this settings page is open.
    property int lastAbsoluteMouseMode: StreamingPreferences.MM_ABSOLUTE_LOCAL

    function applyLocalBackgroundImage(fileUrl) {
        var validationError = localBackgroundImageUtils.validateLocalBackgroundImage(fileUrl)
        if (validationError !== "") {
            localBackgroundErrorDialog.text = validationError
            localBackgroundErrorDialog.open()
            return
        }

        StreamingPreferences.backgroundImageLocalPath = fileUrl
    }

    width: parent ? parent.width : 0
    spacing: Theme.spaceLg

    // ================= 音频 =================
    SettingsCard {
        searchCategory: "audio"
        visible: settingsPage.category === "audio" && hasVisibleContent
        title: qsTr("Audio Settings")

        ChoiceRow {
            title: qsTr("Audio configuration")
            searchKeywords: "Audio configuration"
            selectedValue: StreamingPreferences.audioConfig
            onValueActivated: function(value) { StreamingPreferences.audioConfig = value }

            model: ListModel {
                ListElement { text: qsTr("Stereo"); val: StreamingPreferences.AC_STEREO }
                ListElement { text: qsTr("5.1 surround sound"); val: StreamingPreferences.AC_51_SURROUND }
                ListElement { text: qsTr("7.1 surround sound"); val: StreamingPreferences.AC_71_SURROUND }
                ListElement { text: qsTr("7.1.4 surround sound"); val: StreamingPreferences.AC_714_SURROUND }
            }
        }

        ChoiceRow {
            applicable: SystemProperties.isDarwin
            title: qsTr("Spatial audio")
            searchKeywords: "Spatial audio"
            description: qsTr("Renders surround sound with Apple's spatial audio on headphones and built-in speakers. Disable it if you don't want binaural processing, such as with USB or Bluetooth speakers.")
            controlEnabled: StreamingPreferences.audioConfig !== StreamingPreferences.AC_STEREO
            selectedValue: StreamingPreferences.spatialAudioConfig
            onValueActivated: function(value) { StreamingPreferences.spatialAudioConfig = value }

            model: ListModel {
                ListElement { text: qsTr("Automatic"); val: StreamingPreferences.SAC_AUTO }
                ListElement { text: qsTr("Disabled"); val: StreamingPreferences.SAC_DISABLED }
            }
        }

        ToggleRow {
            applicable: SystemProperties.isDarwin
            title: qsTr("Head tracking")
            searchKeywords: "Head tracking"
            description: qsTr("Requires supported AirPods or Beats headphones.")
            controlEnabled: StreamingPreferences.audioConfig !== StreamingPreferences.AC_STEREO &&
                            StreamingPreferences.spatialAudioConfig !== StreamingPreferences.SAC_DISABLED
            checked: StreamingPreferences.spatialHeadTracking
            onToggled: function(value) { StreamingPreferences.spatialHeadTracking = value }
        }

        ToggleRow {
            title: qsTr("Mute host PC speakers while streaming")
            searchKeywords: "Mute host PC speakers while streaming"
            description: qsTr("You must restart any game currently in progress for this setting to take effect")
            checked: !StreamingPreferences.playAudioOnHost
            onToggled: function(value) { StreamingPreferences.playAudioOnHost = !value }
        }

        ToggleRow {
            applicable: SystemProperties.hasDesktopEnvironment
            title: Brand.text(qsTr("Mute audio stream when Moonlight is not the active window"))
            searchKeywords: "Mute audio stream when Moonlight is not the active window"
            description: Brand.text(qsTr("Mutes Moonlight's audio when you switch out of the stream with %1 or click on a different window.")
                                     .arg(SystemProperties.appSwitchShortcutText()))
            checked: StreamingPreferences.muteOnFocusLoss
            onToggled: function(value) { StreamingPreferences.muteOnFocusLoss = value }
        }

        ToggleRow {
            title: qsTr("Enable microphone streaming (test)")
            searchKeywords: "Enable microphone streaming (test)"
            checked: StreamingPreferences.enableMicrophone
            onToggled: function(value) { StreamingPreferences.enableMicrophone = value }
        }
    }

    // ================= 主机 =================
    SettingsCard {
        searchCategory: "host"
        searchKeywords: "Screen Combination Mode"
        searchTarget: screenCombinationSelector
        visible: settingsPage.category === "host" && hasVisibleContent
        title: qsTr("Screen Combination Mode")
        subtitle: qsTr("Sunshine Foundation display control")

        ScreenCombinationModeSelector {
            id: screenCombinationSelector
            width: parent.width
        }
    }

    SettingsCard {
        searchCategory: "host"
        visible: settingsPage.category === "host" && hasVisibleContent
        title: qsTr("Host Settings")

        ToggleRow {
            title: qsTr("Optimize game settings for streaming")
            searchKeywords: "Optimize game settings for streaming"
            checked: StreamingPreferences.gameOptimizations
            onToggled: function(value) { StreamingPreferences.gameOptimizations = value }
        }

        ToggleRow {
            title: qsTr("Quit app on host PC after ending stream")
            searchKeywords: "Quit app on host PC after ending stream"
            description: qsTr("This will close the app or game you are streaming when you end your stream. You will lose any unsaved progress!")
            checked: StreamingPreferences.quitAppAfter
            onToggled: function(value) { StreamingPreferences.quitAppAfter = value }
        }

        // macOS only: host file copies are downloaded here immediately, which
        // is wasted traffic when the paste never happens. Windows builds the
        // virtual clipboard lazily instead, so the toggle does not apply.
        ToggleRow {
            applicable: Qt.platform.os === "osx"
            title: qsTr("Download files copied on the host")
            searchKeywords: "Download files copied on the host clipboard file sync 剪贴板 文件同步"
            description: qsTr("When a file is copied on the host PC, download it to this Mac right away so it can be pasted. Turn this off to skip those downloads; text and image clipboard sync keep working. Takes effect from the next streaming session.")
            checked: StreamingPreferences.fileClipboardSyncEnabled
            onToggled: function(value) { StreamingPreferences.fileClipboardSyncEnabled = value }
        }
    }

    // ================= 软件 =================
    SettingsCard {
        searchCategory: "ui"
        visible: settingsPage.category === "ui" && hasVisibleContent
        title: qsTr("Software Settings")

        ChoiceRow {
            id: languageRow
            title: qsTr("Language")
            searchKeywords: "Language"
            // Search in the language the user wants, even if they can't read the current UI.
            readonly property var searchAliases: {
                // Keep translations of the setting title searchable in every UI language,
                // including locales whose catalog still falls back to English.
                var names = ["Език", "زمان", "Jazyk", "Sprache", "Γλώσσα", "Lingvo",
                             "Idioma", "Keel", "Langue", "שפה", "भाषा", "Nyelv", "Lingua",
                             "言語", "언어", "Kalba", "Språk", "Taal", "Język", "Língua",
                             "Язык", "மொழி", "ภาษา", "Dil", "Мова", "Ngôn ngữ",
                             "语言", "語言", "中文", "英语", "英語", "英文",
                             "简体", "簡體", "繁体", "繁體", "Chinese", "locale"]
                if (model) {
                    for (var i = 0; i < model.count; ++i) {
                        if (model.get(i).val !== StreamingPreferences.LANG_AUTO)
                            names.push(model.get(i).text)
                    }
                }
                return names
            }
            maximumControlWidth: 260
            controlWidth: 260
            selectedValue: StreamingPreferences.language
            onValueActivated: function(value) {
                if (StreamingPreferences.language === value) {
                    return
                }

                StreamingPreferences.language = value
                if (!StreamingPreferences.retranslate()) {
                    ToolTip.show(Brand.text(qsTr("You must restart Moonlight for this change to take effect")), 5000)
                }
                else {
                    window.clearOnBack = true
                    settingsPage.languageChanged()
                    languageRow.syncSelection()
                }
            }

            model: ListModel {
                ListElement { text: qsTr("Automatic"); val: StreamingPreferences.LANG_AUTO }
                ListElement { text: "Deutsch"; val: StreamingPreferences.LANG_DE }
                ListElement { text: "English"; val: StreamingPreferences.LANG_EN }
                ListElement { text: "Français"; val: StreamingPreferences.LANG_FR }
                ListElement { text: "简体中文"; val: StreamingPreferences.LANG_ZH_CN }
                ListElement { text: "Norwegian Bokmål"; val: StreamingPreferences.LANG_NB_NO }
                ListElement { text: "русский"; val: StreamingPreferences.LANG_RU }
                ListElement { text: "Español"; val: StreamingPreferences.LANG_ES }
                ListElement { text: "日本語"; val: StreamingPreferences.LANG_JA }
                ListElement { text: "Tiếng Việt"; val: StreamingPreferences.LANG_VI }
                ListElement { text: "ภาษาไทย"; val: StreamingPreferences.LANG_TH }
                ListElement { text: "한국어"; val: StreamingPreferences.LANG_KO }
                ListElement { text: "Magyar"; val: StreamingPreferences.LANG_HU }
                ListElement { text: "Nederlands"; val: StreamingPreferences.LANG_NL }
                ListElement { text: "Svenska"; val: StreamingPreferences.LANG_SV }
                ListElement { text: "Türkçe"; val: StreamingPreferences.LANG_TR }
                ListElement { text: "Українська"; val: StreamingPreferences.LANG_UK }
                ListElement { text: "繁體中文"; val: StreamingPreferences.LANG_ZH_TW }
                ListElement { text: "Português"; val: StreamingPreferences.LANG_PT }
                ListElement { text: "Português do Brasil"; val: StreamingPreferences.LANG_PT_BR }
                ListElement { text: "Ελληνικά"; val: StreamingPreferences.LANG_EL }
                ListElement { text: "Italiano"; val: StreamingPreferences.LANG_IT }
                ListElement { text: "हिन्दी"; val: StreamingPreferences.LANG_HI }
                ListElement { text: "Język polski"; val: StreamingPreferences.LANG_PL }
                ListElement { text: "Čeština"; val: StreamingPreferences.LANG_CS }
                ListElement { text: "עברית"; val: StreamingPreferences.LANG_HE }
                ListElement { text: "کوردیی ناوەندی"; val: StreamingPreferences.LANG_CKB }
                ListElement { text: "Lietuvių"; val: StreamingPreferences.LANG_LT }
                ListElement { text: "Eesti"; val: StreamingPreferences.LANG_ET }
                ListElement { text: "Български"; val: StreamingPreferences.LANG_BG }
                ListElement { text: "Esperanto"; val: StreamingPreferences.LANG_EO }
                ListElement { text: "தமிழ்"; val: StreamingPreferences.LANG_TA }
            }
        }

        ChoiceRow {
            applicable: SystemProperties.hasDesktopEnvironment
            title: qsTr("Window display mode")
            searchKeywords: "Window display mode"
            description: qsTr("Choose how Moonlight opens when the application starts.")
            maximumControlWidth: 260
            controlWidth: 260
            selectedValue: StreamingPreferences.uiDisplayMode
            onValueActivated: function(value) { StreamingPreferences.uiDisplayMode = value }

            model: ListModel {
                ListElement { text: qsTr("Windowed"); val: StreamingPreferences.UI_WINDOWED }
                ListElement { text: qsTr("Maximized"); val: StreamingPreferences.UI_MAXIMIZED }
                ListElement { text: qsTr("Fullscreen"); val: StreamingPreferences.UI_FULLSCREEN }
            }
        }

        ChoiceRow {
            applicable: window.trayIntegrationAvailable
            title: qsTr("When closing the window")
            searchKeywords: "Close window tray exit"
            description: qsTr("Choose whether the close button asks what to do, minimizes Moonlight to the system tray, or exits.")
            maximumControlWidth: 260
            controlWidth: 260
            selectedValue: StreamingPreferences.closeAction
            onValueActivated: function(value) {
                StreamingPreferences.closeAction = value
                StreamingPreferences.save()
            }

            model: ListModel {
                ListElement { text: qsTr("Ask each time"); val: StreamingPreferences.CA_ASK }
                ListElement { text: qsTr("Minimize to tray"); val: StreamingPreferences.CA_MINIMIZE_TO_TRAY }
                ListElement { text: qsTr("Exit"); val: StreamingPreferences.CA_EXIT }
            }
        }

        ToggleRow {
            applicable: SystemProperties.hasDesktopEnvironment &&
                        (!SystemProperties.isRunningWayland || SystemProperties.isRunningXWayland)
            title: qsTr("Remember window position and size")
            searchKeywords: "Remember window position and size"
            description: qsTr("Restore the previous window position and size the next time Moonlight starts.")
            checked: StreamingPreferences.rememberWindowPosition
            onToggled: function(value) { StreamingPreferences.rememberWindowPosition = value }
        }
    }

    SettingsCard {
        searchCategory: "ui"
        visible: settingsPage.category === "ui" && hasVisibleContent
        title: qsTr("Background image")
        subtitle: qsTr("Choose the background shown on the computer list and shared application pages.")

        ChoiceRow {
            id: backgroundSourceRow
            title: qsTr("Background source")
            searchKeywords: "Background source"
            description: qsTr("Choose photography, Anime, a custom API, a local image, or no background.")
            maximumControlWidth: 260
            controlWidth: 260
            selectedValue: StreamingPreferences.backgroundSource
            onValueActivated: function(value) {
                if (value === StreamingPreferences.BGS_LOCAL &&
                        StreamingPreferences.backgroundImageLocalPath === "") {
                    backgroundSourceRow.syncSelection()
                    localBackgroundFileDialog.open()
                    return
                }
                if (value === StreamingPreferences.BGS_API &&
                        StreamingPreferences.backgroundImageApi.trim() === "") {
                    backgroundSourceRow.syncSelection()
                    Qt.callLater(function() {
                        backgroundApiField.forceActiveFocus(Qt.TabFocusReason)
                    })
                    return
                }
                StreamingPreferences.backgroundSource = value
            }

            model: ListModel {
                ListElement { text: qsTr("Photography (Lorem Picsum)"); val: StreamingPreferences.BGS_PHOTOGRAPHY }
                ListElement { text: qsTr("Anime (Pipw)"); val: StreamingPreferences.BGS_ANIME }
                ListElement { text: qsTr("Custom API"); val: StreamingPreferences.BGS_API }
                ListElement { text: qsTr("Local image"); val: StreamingPreferences.BGS_LOCAL }
                ListElement { text: qsTr("No background"); val: StreamingPreferences.BGS_NONE }
            }
        }

        SettingsRow {
            id: backgroundOpacityRow
            title: qsTr("Background overlay opacity")
            searchKeywords: "Background overlay opacity"
            description: qsTr("Adjust the opacity of the dark overlay on background images. 0% keeps the image clear; 100% makes it fully dark.")

            Row {
                width: Math.min(360, Math.max(220, backgroundOpacityRow.width - Theme.spaceMd * 2))
                height: Math.max(backgroundOpacitySlider.implicitHeight,
                                 backgroundOpacityValue.implicitHeight)
                spacing: Theme.spaceSm

                HardSlider {
                    id: backgroundOpacitySlider
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - backgroundOpacityValue.width - parent.spacing
                    from: 0
                    to: 100
                    stepSize: 1
                    snapMode: Slider.SnapAlways
                    value: StreamingPreferences.backgroundOverlayOpacity
                    Accessible.name: backgroundOpacityRow.title
                    onMoved: StreamingPreferences.backgroundOverlayOpacity = Math.round(value)
                }

                Text {
                    id: backgroundOpacityValue
                    anchors.verticalCenter: parent.verticalCenter
                    width: 52
                    text: Math.round(backgroundOpacitySlider.value) + "%"
                    color: Theme.accent
                    font.family: Theme.fontMono
                    font.pointSize: Theme.fontBody
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignRight
                }
            }
        }

        SettingsRow {
            id: backgroundApiRow
            title: qsTr("Background image API")
            searchKeywords: "Background image API"
            searchFocusTarget: backgroundApiField
            description: qsTr("Enter an image API or a direct image URL. Leaving it empty restores Photography.")

            HardTextField {
                id: backgroundApiField
                width: Math.min(360, Math.max(120, backgroundApiRow.width - Theme.spaceMd * 2))
                placeholderText: "https://example.com/image"

                Component.onCompleted: text = StreamingPreferences.backgroundImageApi
                onEditingFinished: {
                    StreamingPreferences.backgroundImageApi = text
                    text = StreamingPreferences.backgroundImageApi
                }

                Connections {
                    target: StreamingPreferences
                    function onBackgroundConfigurationChanged() {
                        if (!backgroundApiField.activeFocus) {
                            backgroundApiField.text = StreamingPreferences.backgroundImageApi
                        }
                    }
                }
            }
        }

        SettingsRow {
            title: qsTr("Local background image")
            searchKeywords: "Local background image"
            description: qsTr("Choose a JPG, PNG, WebP, or BMP image. You can also drag one image onto the computer list to replace the background.")

            HardButton {
                text: qsTr("Choose image")
                onClicked: localBackgroundFileDialog.open()
            }
        }

        SettingsRow {
            title: qsTr("Restore default background")
            searchKeywords: "Restore default background"
            description: qsTr("Clear the custom API and local image, then return to Photography.")

            HardButton {
                text: qsTr("Restore default")
                onClicked: StreamingPreferences.resetBackgroundConfiguration()
            }
        }
    }

    FileDialog {
        id: localBackgroundFileDialog
        title: qsTr("Choose a background image")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("Image files (*.jpg *.jpeg *.png *.webp *.bmp)")]
        onAccepted: {
            settingsPage.applyLocalBackgroundImage(file.toString())
        }
    }

    ImageUtils {
        id: localBackgroundImageUtils
    }

    ErrorMessageDialog {
        id: localBackgroundErrorDialog
        text: ""
    }

    SettingsCard {
        searchCategory: "ui"
        visible: settingsPage.category === "ui" && hasVisibleContent
        title: qsTr("Notifications and integrations")

        ToggleRow {
            title: qsTr("Show connection quality warnings")
            searchKeywords: "Show connection quality warnings"
            checked: StreamingPreferences.connectionWarnings
            onToggled: function(value) { StreamingPreferences.connectionWarnings = value }
        }

        ToggleRow {
            title: qsTr("Show configuration warnings")
            searchKeywords: "Show configuration warnings"
            checked: StreamingPreferences.configurationWarnings
            onToggled: function(value) { StreamingPreferences.configurationWarnings = value }
        }

        ToggleRow {
            applicable: SystemProperties.hasDiscordIntegration
            title: qsTr("Discord Rich Presence integration")
            searchKeywords: "Discord Rich Presence integration"
            description: qsTr("Updates your Discord status to display the name of the game you're streaming.")
            checked: StreamingPreferences.richPresence
            onToggled: function(value) { StreamingPreferences.richPresence = value }
        }

        ToggleRow {
            title: qsTr("Keep the display awake while streaming")
            searchKeywords: "Keep the display awake while streaming"
            description: qsTr("Prevents the screensaver from starting or the display from going to sleep while streaming.")
            checked: StreamingPreferences.keepAwake
            onToggled: function(value) { StreamingPreferences.keepAwake = value }
        }

        ToggleRow {
            title: qsTr("Automatically check for updates")
            searchKeywords: "Automatically check for updates"
            description: Brand.text(qsTr("Check for new versions of Moonlight when the app starts."))
            checked: StreamingPreferences.autoUpdateCheck
            onToggled: function(value) { StreamingPreferences.autoUpdateCheck = value }
        }
    }

    // ================= 输入 =================
    SettingsCard {
        searchCategory: "input"
        visible: settingsPage.category === "input" && hasVisibleContent
        title: qsTr("Mouse")

        ToggleRow {
            title: qsTr("Absolute mouse mode")
            searchKeywords: "Absolute mouse mode relative mouse mode remote desktop games"
            description: (ShortcutBindings.labels.M
                          ? qsTr("Absolute mouse feels more responsive and suits desktop use; turn it off for camera control in games. Press %1 to toggle while streaming.").arg(ShortcutBindings.labels.M)
                          : qsTr("Absolute mouse feels more responsive and suits desktop use; turn it off for camera control in games.")) + "\n\n" +
                         qsTr("NOTE: Due to a bug in GeForce Experience, this option may not work properly if your host PC has multiple monitors.")
            checked: StreamingPreferences.mouseMode !== StreamingPreferences.MM_RELATIVE
            onToggled: function(value) {
                if (value) {
                    StreamingPreferences.mouseMode = settingsPage.lastAbsoluteMouseMode
                }
                else {
                    settingsPage.lastAbsoluteMouseMode = StreamingPreferences.mouseMode === StreamingPreferences.MM_ABSOLUTE_VIDEO
                                                      ? StreamingPreferences.MM_ABSOLUTE_VIDEO
                                                      : StreamingPreferences.MM_ABSOLUTE_LOCAL
                    StreamingPreferences.mouseMode = StreamingPreferences.MM_RELATIVE
                }
            }
        }

        ToggleRow {
            title: qsTr("Display remote cursor locally")
            searchKeywords: "Display remote cursor locally show local cursor pointer"
            description: qsTr("Use the local pointer to show the remote cursor. Cursor shape depends on host support. Requires absolute mouse mode.") + " " +
                         (ShortcutBindings.labels.C ? qsTr("You can toggle this while streaming using %1.").arg(ShortcutBindings.labels.C) : "") + "\n\n" +
                         qsTranslate("MouseModeStatus", "If the desktop cursor is missing, press %1 to toggle the Sunshine video cursor.")
                             .arg(SystemProperties.sunshineCursorShortcutText)
            controlEnabled: StreamingPreferences.mouseMode !== StreamingPreferences.MM_RELATIVE
            checked: StreamingPreferences.mouseMode === StreamingPreferences.MM_ABSOLUTE_LOCAL
            onToggled: function(value) {
                if (StreamingPreferences.mouseMode !== StreamingPreferences.MM_RELATIVE) {
                    StreamingPreferences.mouseMode = value ? StreamingPreferences.MM_ABSOLUTE_LOCAL
                                                          : StreamingPreferences.MM_ABSOLUTE_VIDEO
                }
            }
        }

        ChoiceRow {
            title: qsTr("Pointer region lock")
            searchKeywords: "Pointer region lock confine cursor mouse free multi monitor"
            description: qsTr("Keep the pointer inside the stream to avoid accidental clicks on other screens. Automatic leaves it free even in fullscreen. Choose Always to lock it for every stream.") + "\n" +
                         qsTranslate("ShortcutReference", "Requires absolute mouse mode.") + " " +
                         (ShortcutBindings.labels.L ? qsTr("Use %1 to toggle pointer region lock while streaming.").arg(ShortcutBindings.labels.L) : "")
            controlEnabled: StreamingPreferences.mouseMode !== StreamingPreferences.MM_RELATIVE
            selectedValue: StreamingPreferences.pointerRegionLockMode
            onValueActivated: function(value) {
                StreamingPreferences.pointerRegionLockMode = value
            }

            model: ListModel {
                ListElement { text: qsTr("Automatic"); val: StreamingPreferences.PRL_AUTO }
                ListElement { text: qsTr("Off"); val: StreamingPreferences.PRL_OFF }
                ListElement { text: qsTr("Always"); val: StreamingPreferences.PRL_ALWAYS }
            }
        }

        ToggleRow {
            title: qsTr("Swap left and right mouse buttons")
            searchKeywords: "Swap left and right mouse buttons"
            checked: StreamingPreferences.swapMouseButtons
            onToggled: function(value) { StreamingPreferences.swapMouseButtons = value }
        }

        ToggleRow {
            title: qsTr("Swap Alt and Win keys")
            searchKeywords: "Swap Alt and Win keys"
            controlEnabled: !settingsPage.hasMacWindowsKeys || !StreamingPreferences.macKeyMappingEnabled
            description: settingsPage.hasMacWindowsKeys && StreamingPreferences.macKeyMappingEnabled
                         ? qsTr("Controlled by Mac keyboard mapping while enabled.")
                         : ""
            checked: StreamingPreferences.swapWinAltKeys
            onToggled: function(value) { StreamingPreferences.swapWinAltKeys = value }
        }

        ToggleRow {
            title: qsTr("Reverse mouse scrolling direction")
            searchKeywords: "Reverse mouse scrolling direction"
            checked: StreamingPreferences.reverseScrollDirection
            onToggled: function(value) { StreamingPreferences.reverseScrollDirection = value }
        }
    }

    SettingsCard {
        searchCategory: "input"
        visible: settingsPage.category === "input" && hasVisibleContent
        title: qsTr("Keyboard")

        ToggleRow {
            id: captureSysKeysToggle
            applicable: SystemProperties.hasDesktopEnvironment
            title: qsTr("Capture system keyboard shortcuts")
            searchKeywords: "Capture system keyboard shortcuts"
            description: qsTr("This enables the capture of system-wide keyboard shortcuts like %1 that would normally be handled by the client OS while streaming.")
                             .arg(SystemProperties.appSwitchShortcutText()) +
                         (Qt.platform.os === "windows" ? "\n\n" +
                          Brand.text(qsTr("NOTE: Certain keyboard shortcuts like Ctrl+Alt+Del on Windows cannot be intercepted by any application, including Moonlight.")) : "")
            checked: StreamingPreferences.captureSysKeysMode !== StreamingPreferences.CSK_OFF
            onToggled: function(value) {
                StreamingPreferences.captureSysKeysMode = value
                    ? settingsPage.captureSysKeysSelection
                    : StreamingPreferences.CSK_OFF
            }
        }

        ChoiceRow {
            applicable: SystemProperties.hasDesktopEnvironment
            title: qsTr("Capture mode")
            searchKeywords: "Capture mode"
            description: qsTr("Choose when system keyboard shortcuts are captured.")
            controlEnabled: captureSysKeysToggle.checked
            selectedValue: settingsPage.captureSysKeysSelection
            onValueActivated: function(value) {
                settingsPage.captureSysKeysSelection = value
                if (captureSysKeysToggle.checked) {
                    StreamingPreferences.captureSysKeysMode = value
                }
            }

            model: ListModel {
                ListElement { text: qsTr("in fullscreen"); val: StreamingPreferences.CSK_FULLSCREEN }
                ListElement { text: qsTr("always"); val: StreamingPreferences.CSK_ALWAYS }
            }
        }
    }

    SettingsCard {
        id: macKeys
        readonly property bool applicable: settingsPage.hasMacWindowsKeys
        searchCategory: "input"
        visible: settingsPage.category === "input" && settingsPage.hasMacWindowsKeys
        title: qsTr("Mac keyboard mapping")
        readonly property string mapping: settingsPage.hasMacWindowsKeys ? StreamingPreferences.macWindowsKeys : "CWABD"

        ToggleRow {
            title: qsTr("Enable Mac keyboard mapping")
            searchKeywords: "Mac keyboard mapping Command Option Control"
            description: qsTr("Map Mac keys for all remote hosts. Changes apply to the next stream.")
            checked: settingsPage.hasMacWindowsKeys && StreamingPreferences.macKeyMappingEnabled
            onToggled: function(value) { StreamingPreferences.macKeyMappingEnabled = value }
        }

        SettingsRow {
            title: qsTr("Selecting a key already in use swaps the two mappings.")
            description: qsTr("Some macOS shortcuts may require system keyboard capture and may still be handled by macOS.")
        }

        function assignKey(index, key) {
            const keys = mapping.split("")
            const previous = keys.indexOf(key)
            keys[previous] = keys[index]
            keys[index] = key
            StreamingPreferences.macWindowsKeys = keys.join("")
        }

        ListModel {
            id: modifiersModel
            ListElement { text: "Ctrl"; val: "C" }
            ListElement { text: "Win"; val: "W" }
            ListElement { text: "Alt"; val: "A" }
        }
        ListModel {
            id: deleteModel
            ListElement { text: "Backspace"; val: "B" }
            ListElement { text: "Delete"; val: "D" }
        }

        Repeater {
            model: settingsPage.hasMacWindowsKeys ? ["Command (⌘)", "Option (⌥)", "Control (⌃)", "Delete", "Fn + Delete"] : []
            ChoiceRow {
                title: modelData
                controlEnabled: settingsPage.hasMacWindowsKeys && StreamingPreferences.macKeyMappingEnabled
                selectedValue: macKeys.mapping.charAt(index)
                model: index < 3 ? modifiersModel : deleteModel
                onValueActivated: function(value) { macKeys.assignKey(index, value) }
            }
        }
        SettingsRow {
            title: qsTr("Restore default key mappings")
            HardButton {
                text: qsTr("Restore defaults")
                enabled: settingsPage.hasMacWindowsKeys && StreamingPreferences.macKeyMappingEnabled
                onClicked: StreamingPreferences.macWindowsKeys = "CWABD"
            }
        }
    }

    SettingsCard {
        searchCategory: "input"
        visible: settingsPage.category === "input" && hasVisibleContent
        title: qsTr("Touch input")

        ToggleRow {
            title: qsTr("Use touchscreen as a virtual trackpad")
            searchKeywords: "Use touchscreen as a virtual trackpad"
            description: qsTr("When checked, the touchscreen acts like a trackpad. When unchecked, the touchscreen will directly control the mouse pointer.")
            checked: !StreamingPreferences.absoluteTouchMode
            onToggled: function(value) { StreamingPreferences.absoluteTouchMode = !value }
        }

        ToggleRow {
            title: qsTr("Use precision touchpad input when available")
            searchKeywords: "Use precision touchpad input when available"
            description: qsTr("Sends native multi-touch trackpad contacts to compatible Sunshine hosts. Unsupported devices and hosts fall back to pointer input. Changes apply to the next stream.")
            checked: StreamingPreferences.enableNativeTouchpad
            onToggled: function(value) { StreamingPreferences.enableNativeTouchpad = value }
        }
    }

    SettingsCard {
        searchCategory: "gamepad"
        visible: settingsPage.category === "gamepad" && hasVisibleContent
        title: qsTr("DualSense haptics")

        ChoiceRow {
            id: dualSenseHapticsRow
            title: qsTr("DualSense haptics")
            searchKeywords: "DualSense haptics"
            description: selectedValue === StreamingPreferences.DSHM_PHYSICAL
                ? (Qt.platform.os === "windows"
                   ? qsTr("Sends the original authored PCM to the DualSense: over USB to its audio endpoint, including controller speaker audio; over Bluetooth as HID haptics reports (low-pass filtered, about 2 kHz, 8-bit), haptics only. The controller is checked before connecting. Changes apply to the next stream.")
                   : qsTr("Sends the original authored PCM to channels 3 and 4 of a USB-connected DualSense. The endpoint is checked before connecting. Changes apply to the next stream."))
                : qsTr("Receives a compact analyzed haptics signal and renders it through the connected controller's vibration motors. Changes apply to the next stream.")
            selectedValue: StreamingPreferences.dualSenseHapticsMode
            onValueActivated: function(value) { StreamingPreferences.dualSenseHapticsMode = value }

            model: ListModel {
                id: dualSenseHapticsModeListModel
                ListElement { text: qsTr("Physical DualSense (native HD haptics)"); val: StreamingPreferences.DSHM_PHYSICAL }
                ListElement { text: qsTr("Simulated DualSense (analyzed vibration)"); val: StreamingPreferences.DSHM_EMULATED }
            }
        }

        SettingsRow {
            id: btHapticsGainRow
            applicable: Qt.platform.os === "windows" &&
                        SystemProperties.hasPhysicalDualSenseHaptics &&
                        StreamingPreferences.dualSenseHapticsMode === StreamingPreferences.DSHM_PHYSICAL
            title: qsTr("Bluetooth haptics strength")
            searchKeywords: "Bluetooth haptics strength DualSense gain"
            searchFocusTarget: btHapticsGainSlider
            description: qsTr("Amplifies native haptics for a DualSense connected over Bluetooth, where they are sent as 8-bit samples. Over USB haptics are played unchanged. Changes apply to the next stream.")

            Row {
                width: Math.min(360, Math.max(220, btHapticsGainRow.width - Theme.spaceMd * 2))
                height: Math.max(btHapticsGainSlider.implicitHeight,
                                 btHapticsGainValue.implicitHeight)
                spacing: Theme.spaceSm

                HardSlider {
                    id: btHapticsGainSlider
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - btHapticsGainValue.width - parent.spacing
                    from: 50
                    to: 400
                    stepSize: 25
                    snapMode: Slider.SnapAlways
                    value: StreamingPreferences.dualSenseBtHapticsGain
                    Accessible.name: btHapticsGainRow.title
                    onMoved: StreamingPreferences.dualSenseBtHapticsGain = Math.round(value)
                }

                Text {
                    id: btHapticsGainValue
                    anchors.verticalCenter: parent.verticalCenter
                    width: 52
                    text: Math.round(btHapticsGainSlider.value) + "%"
                    color: Theme.accent
                    font.family: Theme.fontMono
                    font.pointSize: Theme.fontBody
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignRight
                }
            }
        }
    }

    // ================= 手柄 =================
    SettingsCard {
        searchCategory: "gamepad"
        visible: settingsPage.category === "gamepad" && hasVisibleContent
        title: qsTr("Gamepad Settings")

        ToggleRow {
            title: qsTr("Use gamepad to navigate Moonlight UI")
            searchKeywords: "Use gamepad to navigate Moonlight UI"
            description: qsTr("When disabled, gamepads do not control the Moonlight desktop interface. Gamepad input during streaming is unaffected.")
            checked: StreamingPreferences.enableGamepadUiNavigation
            onToggled: function(value) { StreamingPreferences.enableGamepadUiNavigation = value }
        }

        ToggleRow {
            title: qsTr("Swap A/B and X/Y gamepad buttons")
            searchKeywords: "Swap A/B and X/Y gamepad buttons"
            description: qsTr("This switches gamepads into a Nintendo-style button layout")
            checked: StreamingPreferences.swapFaceButtons
            onToggled: function(value) { StreamingPreferences.swapFaceButtons = value }
        }

        SettingsRow {
            id: stickDeadzoneRow
            title: qsTr("Joystick deadzone")
            searchKeywords: "Joystick deadzone"
            searchFocusTarget: stickDeadzoneSlider
            description: qsTr("Ignores stick deflections below this percentage, e.g. to compensate for a drifting stick. 0% sends stick input unmodified.")

            Row {
                width: Math.min(360, Math.max(220, stickDeadzoneRow.width - Theme.spaceMd * 2))
                height: Math.max(stickDeadzoneSlider.implicitHeight,
                                 stickDeadzoneValue.implicitHeight)
                spacing: Theme.spaceSm

                HardSlider {
                    id: stickDeadzoneSlider
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - stickDeadzoneValue.width - parent.spacing
                    from: 0
                    to: 30
                    stepSize: 1
                    snapMode: Slider.SnapAlways
                    value: StreamingPreferences.gamepadDeadzone
                    Accessible.name: stickDeadzoneRow.title
                    onMoved: StreamingPreferences.gamepadDeadzone = Math.round(value)
                }

                Text {
                    id: stickDeadzoneValue
                    anchors.verticalCenter: parent.verticalCenter
                    width: 52
                    text: Math.round(stickDeadzoneSlider.value) + "%"
                    color: Theme.accent
                    font.family: Theme.fontMono
                    font.pointSize: Theme.fontBody
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignRight
                }
            }
        }

        ToggleRow {
            title: qsTr("Force gamepad #1 always connected")
            searchKeywords: "Force gamepad #1 always connected"
            description: qsTr("Forces a single gamepad to always stay connected to the host, even if no gamepads are actually connected to this PC.") + " " +
                         qsTr("Only enable this option when streaming a game that doesn't support gamepads being connected after startup.")
            checked: !StreamingPreferences.multiController
            onToggled: function(value) { StreamingPreferences.multiController = !value }
        }

        ToggleRow {
            title: qsTr("Enable mouse control with gamepads by holding the '%1' button").arg(SdlGamepadKeyNavigation.startButtonName())
            searchKeywords: "Enable mouse control with gamepads by holding the '%1' button"
            description: qsTr("While this is off, holding %1 opens the in-stream overlay menu instead.").arg(SdlGamepadKeyNavigation.startButtonName())
            checked: StreamingPreferences.gamepadMouse
            onToggled: function(value) { StreamingPreferences.gamepadMouse = value }
        }

        ToggleRow {
            applicable: SystemProperties.hasDesktopEnvironment
            title: Brand.text(qsTr("Process gamepad input when Moonlight is in the background"))
            searchKeywords: "Process gamepad input when Moonlight is in the background"
            description: Brand.text(qsTr("Allows Moonlight to capture gamepad inputs even if it's not the current window in focus"))
            checked: StreamingPreferences.backgroundGamepad
            onToggled: function(value) { StreamingPreferences.backgroundGamepad = value }
        }
    }

    SettingsCard {
        searchCategory: "gamepad"
        visible: settingsPage.category === "gamepad" && hasVisibleContent
        title: qsTr("Gamepad quit combo")

        // 按键名按当前连接的手柄风格显示(PS 显示 Options/Share/✕,
        // Switch 显示 +/−/B/A);swapFaceButtons 时补偿到实际要按的物理键。
        // 插拔手柄或切进本页时重建
        function rebuildQuitComboModel() {
            quitComboModel.clear()
            var nav = SdlGamepadKeyNavigation
            var swap = StreamingPreferences.swapFaceButtons
            var face = function(i) { return nav.faceButtonGlyph(swap ? (i ^ 1) : i) }
            var lb = nav.leftShoulderName()
            var rb = nav.rightShoulderName()
            quitComboModel.append({
                text: nav.startButtonName() + "+" + nav.selectButtonName() + "+" + lb + "+" + rb + " " + qsTr("(Default)"),
                val: StreamingPreferences.GQC_DEFAULT
            })
            quitComboModel.append({
                text: nav.selectButtonName() + "+" + lb + "+" + rb + "+" + face(3),
                val: StreamingPreferences.GQC_SELECT_L1_R1_Y
            })
            quitComboModel.append({
                text: nav.startButtonName() + "+" + lb + "+" + rb + "+" + face(0),
                val: StreamingPreferences.GQC_START_L1_R1_A
            })
            quitComboModel.append({
                text: nav.startButtonName() + "+" + lb + "+" + rb + "+" + face(1),
                val: StreamingPreferences.GQC_START_L1_R1_B
            })
            quitComboModel.append({
                text: lb + "+" + rb + "+" + face(2) + "+" + face(3),
                val: StreamingPreferences.GQC_L1_R1_X_Y
            })
            quitComboModel.append({
                text: lb + "+" + rb + "+" + face(0) + "+" + face(1),
                val: StreamingPreferences.GQC_L1_R1_A_B
            })
            quitComboRow.syncSelection()
        }

        Component.onCompleted: rebuildQuitComboModel()
        onVisibleChanged: if (visible) rebuildQuitComboModel()

        ChoiceRow {
            id: quitComboRow
            title: qsTr("Gamepad quit combo")
            searchKeywords: "Gamepad quit combo"
            description: qsTr("Choose which button combination exits streaming. Use alternatives if the default doesn't work on your device.")
            selectedValue: StreamingPreferences.gamepadQuitCombo
            onValueActivated: function(value) { StreamingPreferences.gamepadQuitCombo = value }

            model: ListModel {
                id: quitComboModel
            }
        }
    }

    // ================= 高级 =================
    SettingsCard {
        searchCategory: "advanced"
        visible: settingsPage.category === "advanced" && hasVisibleContent
        title: qsTr("Video pipeline")

        ChoiceRow {
            title: qsTr("Video decoder")
            searchKeywords: "Video decoder"
            description: settingsPage.pyrowavePreferred ? qsTr("Applies to fallback codecs. PyroWave selects its decoder and renderer automatically.") : ""
            selectedValue: StreamingPreferences.videoDecoderSelection
            onValueActivated: function(value) { StreamingPreferences.videoDecoderSelection = value }

            model: ListModel {
                ListElement { text: qsTr("Automatic (Recommended)"); val: StreamingPreferences.VDS_AUTO }
                ListElement { text: qsTr("Force software decoding"); val: StreamingPreferences.VDS_FORCE_SOFTWARE }
                ListElement { text: qsTr("Force hardware decoding"); val: StreamingPreferences.VDS_FORCE_HARDWARE }
            }
        }

        ChoiceRow {
            applicable: SystemProperties.isDarwin
            title: qsTr("Renderer")
            searchKeywords: "Renderer"
            description: settingsPage.pyrowavePreferred ? qsTr("Applies to fallback codecs. PyroWave selects its decoder and renderer automatically.") : ""
            selectedValue: StreamingPreferences.rendererSelection
            onValueActivated: function(value) { StreamingPreferences.rendererSelection = value }

            model: ListModel {
                ListElement { text: qsTr("Automatic (Recommended)"); val: StreamingPreferences.RS_AUTO }
                ListElement { text: "Vulkan"; val: StreamingPreferences.RS_VULKAN }
                ListElement { text: "Metal"; val: StreamingPreferences.RS_METAL }
                ListElement { text: "AVSampleBufferDisplayLayer"; val: StreamingPreferences.RS_AVSBDL }
            }
        }


        ToggleRow {
            title: qsTr("Enable YUV 4:4:4")
            searchKeywords: "Enable YUV 4:4:4"
            description: qsTr("Good for streaming desktop and text-heavy games, but not recommended for fast-paced games.")
            checked: StreamingPreferences.enableYUV444
            onToggled: function(value) {
                if (StreamingPreferences.enableYUV444 === value) {
                    return
                }

                StreamingPreferences.enableYUV444 = value
            }
        }
    }

    SettingsCard {
        searchCategory: "advanced"
        visible: settingsPage.category === "advanced" && hasVisibleContent
        title: qsTr("Network")

        ToggleRow {
            title: qsTr("Automatically find PCs on the local network (Recommended)")
            searchKeywords: "Automatically find PCs on the local network (Recommended)"
            checked: StreamingPreferences.enableMdns
            onToggled: function(value) {
                if (StreamingPreferences.enableMdns === value) {
                    return
                }

                StreamingPreferences.enableMdns = value
                if (window.pollingActive) {
                    ComputerManager.stopPollingAsync()
                    ComputerManager.startPolling()
                }
            }
        }

        ToggleRow {
            applicable: Qt.platform.os === "osx"
            title: qsTr("Disable AWDL at startup")
            description: qsTr("Requires administrator approval on next launch. AirDrop and AirPlay may be unavailable until Moonlight exits. Skipped when local.moonlightqt.awdl is installed.")
            searchKeywords: "AWDL AirDrop AirPlay"
            checked: StreamingPreferences.disableAwdl
            onToggled: function(value) { StreamingPreferences.disableAwdl = value }
        }

        ToggleRow {
            title: qsTr("Automatically detect blocked connections (Recommended)")
            searchKeywords: "Automatically detect blocked connections (Recommended)"
            checked: StreamingPreferences.detectNetworkBlocking
            onToggled: function(value) { StreamingPreferences.detectNetworkBlocking = value }
        }

        ChoiceRow {
            title: qsTr("Video packet size")
            searchKeywords: "Video packet size packetSize MTU VPN"
            description: qsTr("Lower this when streaming through a router-based VPN or mesh network causes bursty frame loss (1200 or 1024 bytes). A custom size also disables the automatic cap for remote hosts.") + "\n\n" +
                         qsTr("Takes effect the next time a stream starts.")
            selectedValue: StreamingPreferences.packetSize
            onValueActivated: function(value) { StreamingPreferences.packetSize = value }

            model: ListModel {
                ListElement { text: qsTr("Automatic (Recommended)"); val: 0 }
                ListElement { text: qsTr("1024 bytes"); val: 1024 }
                ListElement { text: qsTr("1200 bytes"); val: 1200 }
                ListElement { text: qsTr("1392 bytes"); val: 1392 }
            }
        }
    }

    SettingsCard {
        searchCategory: "advanced"
        visible: settingsPage.category === "advanced" && hasVisibleContent
        title: qsTr("Diagnostics")

        ToggleRow {
            title: qsTr("Show performance stats while streaming")
            searchKeywords: "Show performance stats while streaming"
            description: qsTr("Display real-time stream performance information while streaming.") + "\n\n" +
                         (ShortcutBindings.labels.S
                          ? qsTr("You can toggle it at any time while streaming using %1 or %2.").arg(ShortcutBindings.labels.S)
                          : qsTr("You can toggle this while streaming using %1."))
                             .arg(SdlGamepadKeyNavigation.selectButtonName() + "+" +
                                  SdlGamepadKeyNavigation.leftShoulderName() + "+" +
                                  SdlGamepadKeyNavigation.rightShoulderName() + "+" +
                                  SdlGamepadKeyNavigation.faceButtonGlyph(
                                      StreamingPreferences.swapFaceButtons ? 3 : 2)) + "\n\n" +
                         qsTr("The performance overlay is not supported on Steam Link or Raspberry Pi.")
            checked: StreamingPreferences.showPerformanceOverlay
            onToggled: function(value) { StreamingPreferences.showPerformanceOverlay = value }
        }

        SettingsRow {
            title: qsTr("Edit performance stats")
            searchKeywords: "Edit performance stats"

            HardButton {
                id: perfStatsEditButton
                text: qsTr("Open")
                onClicked: settingsPage.performanceStatsEditRequested()
            }
        }
    }

    SettingsCard {
        searchCategory: "advanced"
        visible: settingsPage.category === "advanced" && hasVisibleContent
        title: qsTr("Overlay menu position")

        ChoiceRow {
            title: qsTr("Overlay menu position")
            searchKeywords: "Overlay menu position"
            description: qsTr("With a gamepad connected, holding %1 also opens the menu while this is not Disabled (requires Gamepad Mouse to be off).").arg(SdlGamepadKeyNavigation.startButtonName())
            selectedValue: StreamingPreferences.overlayMenuPosition
            onValueActivated: function(value) { StreamingPreferences.overlayMenuPosition = value }

            model: ListModel {
                ListElement { text: qsTr("Top edge"); val: StreamingPreferences.OMP_TOP_EDGE }
                ListElement { text: qsTr("Right edge"); val: StreamingPreferences.OMP_RIGHT_EDGE }
                ListElement { text: qsTr("Left edge"); val: StreamingPreferences.OMP_LEFT_EDGE }
                ListElement { text: qsTr("Floating button (default)"); val: StreamingPreferences.OMP_BUTTON }
                ListElement { text: qsTr("Disabled"); val: StreamingPreferences.OMP_DISABLED }
            }
        }
    }

    Component.onCompleted: {
        if (StreamingPreferences.captureSysKeysMode !== StreamingPreferences.CSK_OFF) {
            captureSysKeysSelection = StreamingPreferences.captureSysKeysMode
        }

        // Physical haptics needs an OS audio backend for the controller's
        // four-channel endpoint, so it is only compiled in on some platforms.
        if (!SystemProperties.hasPhysicalDualSenseHaptics) {
            for (var i = 0; i < dualSenseHapticsModeListModel.count; i++) {
                if (dualSenseHapticsModeListModel.get(i).val === StreamingPreferences.DSHM_PHYSICAL) {
                    dualSenseHapticsModeListModel.remove(i)
                    break
                }
            }
            dualSenseHapticsRow.syncSelection()
        }
    }
}
