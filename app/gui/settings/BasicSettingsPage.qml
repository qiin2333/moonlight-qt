import QtQuick 2.9
import QtQuick.Controls
import QtQuick.Layouts 1.3
import "."
import "../theme"
import "DisplayPresets.js" as Presets
import ".."

import StreamingPreferences 1.0
import SystemProperties 1.0

Column {
    id: basicPage

    signal languageChanged()

    function rebuildDisplayChoices() {
        resolutionComboBox.rebuild()
        fpsComboBox.rebuild()
    }

    onLanguageChanged: Qt.callLater(rebuildDisplayChoices)

    Connections {
        target: SystemProperties
        function onCurrentDisplayModeChanged() { Qt.callLater(basicPage.rebuildDisplayChoices) }
        function onMaximumResolutionChanged() { Qt.callLater(basicPage.rebuildDisplayChoices) }
    }

    Connections {
        target: StreamingPreferences
        function onDisplayModeChanged() { Qt.callLater(basicPage.rebuildDisplayChoices) }
        function onResolutionPresetsChanged() { Qt.callLater(resolutionComboBox.rebuild) }
        function onFrameRatePresetsChanged() { Qt.callLater(fpsComboBox.rebuild) }
        function onStreamResolutionScaleChanged() { Qt.callLater(resolutionComboBox.rebuild) }
        function onStreamResolutionScaleRatioChanged() { Qt.callLater(resolutionComboBox.rebuild) }
    }

    readonly property bool pyrowaveSelected: StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_FORCE_PYROWAVE
    readonly property bool pyrowavePreferred: pyrowaveSelected ||
        (StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_AUTO && StreamingPreferences.pyrowaveForcedByEnvironment)
    readonly property bool pyrowaveCompatible: StreamingPreferences.pyrowaveAvailable &&
        !StreamingPreferences.enableYUV444 && StreamingPreferences.pyrowaveColorOverridesCompatible

    readonly property bool nativeResolutionAvailable: StreamingPreferences.canFollowScreenResolution(
        SystemProperties.currentScreenResolution, SystemProperties.maximumResolution,
        StreamingPreferences.streamResolutionScale ? StreamingPreferences.streamResolutionScaleRatio : 100)

    onNativeResolutionAvailableChanged: Qt.callLater(rebuildDisplayChoices)

    readonly property int displayRecommendedBitrate: {
        const fallback = StreamingPreferences.recommendedBitrateKbps
        const nativeValue = SystemProperties.currentScreenResolution
        const nativeFps = SystemProperties.currentScreenFps
        const useNative = StreamingPreferences.followScreenResolution && nativeResolutionAvailable
        const useNativeFps = StreamingPreferences.followScreenFps && nativeFps > 0
        if (!useNative && !useNativeFps)
            return fallback
        return StreamingPreferences.recommendedBitrateForDisplayMode(
            useNative ? nativeValue.width : StreamingPreferences.width,
            useNative ? nativeValue.height : StreamingPreferences.height,
            useNativeFps ? nativeFps : StreamingPreferences.fps)
    }

    // Piecewise-linear bitrate scale. Values are Kbps.
    readonly property int bitrateMinKbps: 500
    readonly property int bitrateMaxKbps: 800000
    readonly property var bitrateSegments: [
        { maxKbps:   5000, stepKbps:    500 }, // 0.5–5 Mbps: 0.5 Mbps
        { maxKbps:  20000, stepKbps:   1000 }, // 5–20 Mbps: 1 Mbps
        { maxKbps:  50000, stepKbps:   2000 }, // 20–50 Mbps: 2 Mbps
        { maxKbps: 100000, stepKbps:   5000 }, // 50–100 Mbps: 5 Mbps
        { maxKbps: 200000, stepKbps:  10000 }, // 100–200 Mbps: 10 Mbps
        { maxKbps: 400000, stepKbps:  50000 }, // 200–400 Mbps: 50 Mbps
        { maxKbps: 800000, stepKbps: 100000 }  // 400–800 Mbps: 100 Mbps
    ]
    readonly property int bitrateSliderMax: bitrateToSliderValue(bitrateMaxKbps)

    function bitrateToSliderValue(bitrateKbps) {
        var bitrate = Math.max(bitrateMinKbps, Math.min(bitrateMaxKbps, bitrateKbps))
        var position = 0
        var segmentMinKbps = bitrateMinKbps
        for (var i = 0; i < bitrateSegments.length; ++i) {
            var segment = bitrateSegments[i]
            if (bitrate <= segment.maxKbps)
                return position + (bitrate - segmentMinKbps) / segment.stepKbps
            position += (segment.maxKbps - segmentMinKbps) / segment.stepKbps
            segmentMinKbps = segment.maxKbps
        }
        return position
    }

    function sliderValueToBitrate(sliderValue) {
        var position = Math.max(0, Math.min(bitrateSliderMax, Math.round(sliderValue)))
        var segmentStart = 0
        var segmentMinKbps = bitrateMinKbps
        for (var i = 0; i < bitrateSegments.length; ++i) {
            var segment = bitrateSegments[i]
            var segmentSteps = (segment.maxKbps - segmentMinKbps) / segment.stepKbps
            if (position <= segmentStart + segmentSteps)
                return segmentMinKbps + (position - segmentStart) * segment.stepKbps
            segmentStart += segmentSteps
            segmentMinKbps = segment.maxKbps
        }
        return bitrateMaxKbps
    }

    width: parent ? parent.width : 0
    spacing: Theme.spaceLg

    Component.onCompleted: rebuildDisplayChoices()

    function supportsSize(value) {
        const parts = value.split("x")
        return StreamingPreferences.canFollowScreenResolution(
            Qt.size(Number(parts[0]), Number(parts[1])), SystemProperties.maximumResolution,
            StreamingPreferences.streamResolutionScale ? StreamingPreferences.streamResolutionScaleRatio : 100)
    }

    DisplayPresetDialog {
        id: resolutionDialog
        resolution: true
        supportsValue: function(value) { return Presets.valid(value, true) && basicPage.supportsSize(value) }
        currentValue: StreamingPreferences.followScreenResolution ? "" :
                      StreamingPreferences.width + "x" + StreamingPreferences.height
        values: Presets.normalized(StreamingPreferences.resolutionPresets, true, true)
        suggestions: {
            const screen = SystemProperties.currentScreenResolution
            return Presets.normalized(["640x360", "854x480", "1280x720", "1920x1080",
                                       "2560x1440", "3440x1440", "3840x2160",
                                       screen.width + "x" + screen.height, screen.height + "x" + screen.width,
                                       currentValue], true)
        }
        onEdited: function(entries) { StreamingPreferences.resolutionPresets = entries }
        onSelected: function(value) { resolutionComboBox.selectValue(value) }
        onClosed: {
            Qt.callLater(resolutionComboBox.rebuild)
            Qt.callLater(resolutionComboBox.forceActiveFocus)
        }
    }

    DisplayPresetDialog {
        id: fpsDialog
        resolution: false
        refreshRate: SystemProperties.currentScreenFps
        supportsValue: function(value) { return Presets.valid(value, false) }
        currentValue: StreamingPreferences.followScreenFps ? "" : String(StreamingPreferences.fps)
        values: Presets.normalized(StreamingPreferences.frameRatePresets, false, true)
        suggestions: Presets.normalized(["24", "30", "45", "60", "90", "120", "144", "165", "240",
                                         String(SystemProperties.currentScreenFps), currentValue], false)
        onEdited: function(entries) { StreamingPreferences.frameRatePresets = entries }
        onSelected: function(value) { fpsComboBox.selectValue(value) }
        onClosed: {
            Qt.callLater(fpsComboBox.rebuild)
            Qt.callLater(fpsComboBox.forceActiveFocus)
        }
    }

    // ================= 画面 =================
    SettingsCard {
        searchCategory: "basic"
        title: qsTr("Streaming quality")
        SettingsRow {
            id: resolutionRow
            title: qsTr("Stream resolution")
            description: qsTr("Increase to improve image clarity. Decrease for better performance on lower end devices and slower networks.")
            searchKeywords: "Resolution and FPS Stream resolution " + qsTr("Manage resolutions…")
            searchFocusTarget: resolutionComboBox

            AutoResizingComboBox {
                id: resolutionComboBox
                maximumWidth: Math.min(300, resolutionRow.width - Theme.spaceMd * 2)
                textRole: "text"
                Accessible.name: resolutionRow.title
                Accessible.description: resolutionRow.description
                model: ListModel { id: resolutionListModel }

                function formatResolution(value) {
                    const labels = { "1280x720": qsTr("720p"), "1920x1080": qsTr("1080p"),
                                     "2560x1440": qsTr("1440p"), "3840x2160": qsTr("4K") }
                    return labels[value] || value.replace("x", " × ")
                }

                function rebuild() {
                    if (popup.visible || resolutionDialog.visible)
                        return
                    const nativeSize = SystemProperties.currentScreenResolution
                    const safe = SystemProperties.currentScreenSafeArea
                    const safeKey = safe.width + "x" + safe.height
                    const current = resolutionDialog.currentValue
                    const sizes = Presets.choices(Presets.normalized(resolutionDialog.values, true), current)
                    resolutionListModel.clear()
                    if (basicPage.nativeResolutionAvailable || StreamingPreferences.followScreenResolution) {
                        const size = basicPage.nativeResolutionAvailable
                                   ? " (" + nativeSize.width + "x" + nativeSize.height + ")"
                                   : " → " + StreamingPreferences.width + "x" + StreamingPreferences.height
                        resolutionListModel.append({ text: qsTr("Native") + size, value: "native" })
                    }
                    let selected = 0
                    if (safe.width > 0 && safe.height > 0 && sizes.indexOf(safeKey) < 0)
                        sizes.push(safeKey)
                    for (const value of sizes) {
                        if (value !== current && !basicPage.supportsSize(value))
                            continue
                        if (value === current)
                            selected = resolutionListModel.count
                        const label = value === safeKey ? qsTr("Native (Excluding Notch)") + " (" + value + ")"
                                                       : formatResolution(value)
                        resolutionListModel.append({ text: label, value: value })
                    }
                    resolutionListModel.append({ text: qsTr("Manage resolutions…"), value: "manage" })
                    currentIndex = selected
                    recalculateWidth()
                }

                function selectValue(value) {
                    const parts = value.split("x")
                    StreamingPreferences.width = Number(parts[0])
                    StreamingPreferences.height = Number(parts[1])
                    StreamingPreferences.followScreenResolution = false
                }

                onActivated: {
                    const value = resolutionListModel.get(currentIndex).value
                    if (value === "manage")
                        resolutionDialog.open()
                    else if (value === "native")
                        StreamingPreferences.followScreenResolution = true
                    else
                        selectValue(value)
                }
                Connections {
                    target: resolutionComboBox.popup
                    function onClosed() { Qt.callLater(resolutionComboBox.rebuild) }
                }
            }
        }

        SettingsRow {
            id: fpsRow
            title: qsTr("Stream frame rate")
            description: Presets.aboveRefreshRate(fpsDialog.currentValue, fpsDialog.refreshRate)
                         ? "⚠︎ " + fpsDialog.refreshWarning
                         : qsTr("Increase for a smoother video stream. Decrease for better performance on lower end devices.")
            searchKeywords: "FPS Stream frame rate " + qsTr("Edit favorite frame rates…")
            searchFocusTarget: fpsComboBox

            AutoResizingComboBox {
                id: fpsComboBox
                maximumWidth: Math.min(300, fpsRow.width - Theme.spaceMd * 2)
                textRole: "text"
                Accessible.name: fpsRow.title
                Accessible.description: fpsRow.description
                model: ListModel { id: fpsListModel }

                function rebuild() {
                    if (popup.visible || fpsDialog.visible)
                        return
                    const nativeFps = SystemProperties.currentScreenFps
                    const current = fpsDialog.currentValue
                    fpsListModel.clear()
                    if (nativeFps > 0 || StreamingPreferences.followScreenFps) {
                        const text = nativeFps > 0 ? qsTr("Native") + " (" + qsTr("%1 FPS").arg(nativeFps) + ")" : qsTr("Native")
                        fpsListModel.append({ text: text, value: "native" })
                    }
                    let selected = 0
                    for (const value of Presets.choices(Presets.normalized(fpsDialog.values, false), current)) {
                        if (value === current)
                            selected = fpsListModel.count
                        fpsListModel.append({ text: fpsDialog.label(value), value: value })
                    }
                    fpsListModel.append({ text: qsTr("Edit favorite frame rates…"), value: "manage" })
                    currentIndex = selected
                    recalculateWidth()
                }

                function selectValue(value) {
                    StreamingPreferences.fps = Number(value)
                    StreamingPreferences.followScreenFps = false
                }

                onActivated: {
                    const value = fpsListModel.get(currentIndex).value
                    if (value === "manage")
                        fpsDialog.open()
                    else if (value === "native")
                        StreamingPreferences.followScreenFps = true
                    else
                        selectValue(value)
                }
                Connections {
                    target: fpsComboBox.popup
                    function onClosed() { Qt.callLater(fpsComboBox.rebuild) }
                }
            }
        }

        ChoiceRow {
            title: qsTranslate("LegacySettingsPage", "Video codec")
            searchKeywords: "Video codec PyroWave"
            description: !basicPage.pyrowavePreferred ? "" :
                !StreamingPreferences.pyrowaveAvailable
                    ? qsTranslate("LegacySettingsPage", "PyroWave support is not included in this build.")
                    : (qsTr("PyroWave is experimental and designed for high-bandwidth local networks.") +
                       "\n" + qsTr("The decoder and renderer are selected automatically for PyroWave.") +
                       (basicPage.pyrowaveCompatible ? "" : "\n" + qsTr("PyroWave requires compatible 4:2:0 color settings. Otherwise, the stream uses another codec.")) +
                       (!basicPage.pyrowaveSelected && StreamingPreferences.pyrowaveForcedByEnvironment ? "\n" + qsTr("PyroWave is enabled by the launch environment in Automatic mode.") : ""))
            selectedValue: StreamingPreferences.videoCodecConfig
            onValueActivated: function(value) { StreamingPreferences.videoCodecConfig = value }

            model: ListModel {
                ListElement { text: qsTranslate("LegacySettingsPage", "Automatic (Recommended)"); val: StreamingPreferences.VCC_AUTO }
                ListElement { text: qsTranslate("LegacySettingsPage", "H.264"); val: StreamingPreferences.VCC_FORCE_H264 }
                ListElement { text: qsTranslate("LegacySettingsPage", "HEVC (H.265)"); val: StreamingPreferences.VCC_FORCE_HEVC }
                ListElement { text: qsTranslate("LegacySettingsPage", "AV1"); val: StreamingPreferences.VCC_FORCE_AV1 }
                ListElement { text: qsTr("PyroWave (Experimental)"); val: StreamingPreferences.VCC_FORCE_PYROWAVE }
            }
        }

        SettingsRow {
            id: bitrateRow
            title: StreamingPreferences.enableSunshineAbr ? qsTr("Video bitrate limit") : qsTr("Stream bitrate")
            searchKeywords: "Video bitrate limit Video bitrate"
            description: (basicPage.pyrowaveSelected
                          ? qsTr("Recommended PyroWave bitrate scales with resolution and frame rate. Actual encoder bitrate may be limited by the host.") + "\n" +
                            qsTr("Estimated video bandwidth: %1 Mbps with PyroWave FEC, before packet headers and audio.").arg(Math.ceil(StreamingPreferences.bitrateKbps * 17 / 16000)) +
                            (StreamingPreferences.bitrateKbps < basicPage.displayRecommendedBitrate ? "\n" + qsTr("Below the recommended bitrate, fine detail may be lost.") : "")
                          : StreamingPreferences.enableSunshineAbr
                          ? qsTr("The highest video bitrate ABR may select. FEC adds extra bandwidth.")
                          : qsTr("Higher bitrate improves image quality but uses more bandwidth; lower bitrate is better for slower or unstable networks. Lower it first if streaming stutters, and raise it when the image is too soft and the network is stable; for 1080p60, start around 10–20 Mbps.")) + "\n" +
                         qsTr("Your selected value is kept when resolution or frame rate changes.")

            Row {
                spacing: Theme.spaceSm
                SpinBox {
                    id: bitrateInput
                    width: 150
                    from: basicPage.bitrateMinKbps
                    to: basicPage.bitrateMaxKbps
                    stepSize: 500
                    editable: true
                    value: StreamingPreferences.bitrateKbps
                    Accessible.name: bitrateRow.title
                    Accessible.description: bitrateRow.description
                    validator: DoubleValidator {
                        bottom: bitrateInput.from / 1000
                        top: bitrateInput.to / 1000
                        decimals: 3
                        notation: DoubleValidator.StandardNotation
                        locale: bitrateInput.locale.name
                    }
                    textFromValue: function(value, locale) {
                        var decimals = value % 1000 === 0 ? 0 : value % 100 === 0 ? 1 : value % 10 === 0 ? 2 : 3
                        return Number(value / 1000).toLocaleString(locale, 'f', decimals)
                    }
                    valueFromText: function(text, locale) {
                        return Math.round(Number.fromLocaleString(locale, text) * 1000)
                    }
                    onValueModified: StreamingPreferences.bitrateKbps = value
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Mbps"
                }
            }
        }

        // The slider is only a coarse input. Restoring preferences must not
        // round a bitrate entered in the numeric field to a slider step.
        Column {
            width: parent.width
            spacing: Theme.spaceSm
            HardSlider {
                id: bitrateSlider
                width: parent.width - Theme.spaceMd * 2
                anchors.horizontalCenter: parent.horizontalCenter
                value: bitrateToSliderValue(StreamingPreferences.bitrateKbps)
                stepSize: 1
                from: 0
                to: bitrateSliderMax
                snapMode: Slider.SnapOnRelease
                Accessible.name: bitrateRow.title
                Accessible.description: bitrateRow.description
                onMoved: StreamingPreferences.bitrateKbps = sliderValueToBitrate(value)
            }
            HardButton {
                anchors.right: parent.right
                anchors.rightMargin: Theme.spaceMd
                text: qsTr("Use recommended bitrate (%1 Mbps)").arg(bitrateInput.textFromValue(defaultBitrate, bitrateInput.locale))
                readonly property int defaultBitrate: basicPage.displayRecommendedBitrate
                enabled: StreamingPreferences.bitrateKbps !== defaultBitrate
                onClicked: StreamingPreferences.bitrateKbps = defaultBitrate
            }
        }

    }

    SettingsCard {
        searchCategory: "basic"
        title: qsTr("Network and stability")
        subtitle: qsTr("These settings apply to the next stream. Bitrate adjustment and packet loss protection can be used independently.")

        ToggleRow {
            title: qsTr("Automatically adjust bitrate (ABR)")
            searchKeywords: "Automatically adjust bitrate (ABR)"
            description: qsTr("Allows a compatible Sunshine host to lower the video bitrate when the network is congested, up to the selected bitrate.") +
                (basicPage.pyrowavePreferred ? "\n" + qsTr("Lowering PyroWave bitrate may noticeably reduce image quality.") : "")
            checked: StreamingPreferences.enableSunshineAbr
            onToggled: function(value) { StreamingPreferences.enableSunshineAbr = value }
        }

        SettingsRow {
            applicable: basicPage.pyrowavePreferred && basicPage.pyrowaveCompatible
            title: qsTr("Packet loss protection (FEC)")
            description: qsTr("PyroWave uses built-in block-level FEC. Existing FEC settings are retained for fallback codecs.")
        }

        SettingsRow {
            id: fecRow
            applicable: !basicPage.pyrowavePreferred || !basicPage.pyrowaveCompatible
            title: qsTr("Packet loss protection (FEC)")
            searchKeywords: "Packet loss protection (FEC)"
            description: StreamingPreferences.fecPercentage === -2
                         ? qsTr("Use the host's FEC settings. Requires a compatible host; otherwise its default behavior is used.")
                         : StreamingPreferences.fecPercentage === -1
                           ? qsTr("Ask a compatible host to choose redundancy from network feedback. Otherwise its default behavior is used.")
                           : qsTr("Your fixed percentage takes priority over the host's FEC settings. 0% disables FEC; higher values add more bandwidth relative to video data. Requires a compatible host.")

            Row {
                spacing: Theme.spaceSm
                AutoResizingComboBox {
                    anchors.verticalCenter: parent.verticalCenter
                    // Row sizes itself from its children; avoid a parent-width dependency.
                    maximumWidth: 220
                    model: [qsTr("Host default"), qsTr("Automatic"), qsTr("Fixed")]
                    currentIndex: StreamingPreferences.fecPercentage >= 0 ? 2 : StreamingPreferences.fecPercentage === -1 ? 1 : 0
                    Accessible.name: fecRow.title
                    Accessible.description: fecRow.description
                    onActivated: {
                        if (StreamingPreferences.fecPercentage >= 0)
                            StreamingPreferences.fixedFecPercentage = StreamingPreferences.fecPercentage
                        StreamingPreferences.fecPercentage = currentIndex === 0 ? -2 : currentIndex === 1 ? -1 : StreamingPreferences.fixedFecPercentage
                        StreamingPreferences.save()
                    }
                }
                SpinBox {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: StreamingPreferences.fecPercentage >= 0
                    from: 0
                    to: 100
                    editable: true
                    value: StreamingPreferences.fixedFecPercentage
                    Accessible.name: qsTr("Fixed FEC percentage")
                    Accessible.description: fecRow.description
                    onValueModified: {
                        StreamingPreferences.fixedFecPercentage = value
                        StreamingPreferences.fecPercentage = value
                        StreamingPreferences.save()
                    }
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: StreamingPreferences.fecPercentage >= 0
                    text: "%"
                }
            }
        }
    }

    // ================= 画质增强 =================
    SettingsCard {
        searchCategory: "basic"
        title: qsTr("Enhancements")

        ToggleRow {
            readonly property bool enhancementCapable: SystemProperties.isVideoEnhancementCapable()
            readonly property bool softwareDecoderForced:
                StreamingPreferences.videoDecoderSelection === StreamingPreferences.VDS_FORCE_SOFTWARE

            title: !enhancementCapable
                   ? qsTr("Video AI-Enhancement (Not supported by the GPU)")
                   : (SystemProperties.isVideoEnhancementExperimental()
                      ? qsTr("Video AI-Enhancement (Experimental)")
                      : qsTr("Video AI-Enhancement"))
            searchKeywords: "Video AI-Enhancement Video AI-Enhancement (Experimental) Video AI-Enhancement (Not supported by the GPU)"
            description: qsTr("Enhance video quality by utilizing the GPU's AI-Enhancement capabilities.") + "\n" +
                         qsTr("This feature effectively upscales, reduces compression artifacts and enhances the clarity of streamed content.") + "\n" +
                         qsTr("Note:") + "\n" +
                         qsTr("If available, ensure that appropriate settings (i.e. RTX Video enhancement) are enabled in your GPU driver configuration.") + "\n" +
                         qsTr("HDR rendering has diverse issues depending on the GPU used, we are working on it but we advise to currently use Non-HDR.") + "\n" +
                         qsTr("Be advised that using this feature on laptops running on battery power may lead to significant battery drain.")

            controlEnabled: enhancementCapable && !softwareDecoderForced
            checked: controlEnabled && StreamingPreferences.videoEnhancement
            onToggled: function(value) { StreamingPreferences.videoEnhancement = value }
        }

        SettingsRow {
            title: qsTr("Stream Resolution Scale")
            searchKeywords: "Stream Resolution Scale"
            description: qsTr("Renders the stream below the selected resolution and upscales it on the client.")

            Row {
                spacing: Theme.spaceSm

                HardSwitch {
                    id: streamResolutionScaleSwitch
                    anchors.verticalCenter: parent.verticalCenter
                    checked: StreamingPreferences.streamResolutionScale
                    onToggled: {
                        StreamingPreferences.streamResolutionScale = checked
                    }
                }

                HardTextField {
                    id: streamResolutionScaleRatioField
                    anchors.verticalCenter: parent.verticalCenter
                    maximumLength: 3
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator{bottom:20; top:100}
                    width: 64
                    visible: streamResolutionScaleSwitch.checked
                    text: StreamingPreferences.streamResolutionScaleRatio.toString()
                    onTextChanged: {
                        var value = parseInt(text);
                        if (!isNaN(value) && value >= 20 && value <= 100) {
                            StreamingPreferences.streamResolutionScaleRatio = value;
                        }
                    }
                }

                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "%"
                    font.bold: true
                    visible: streamResolutionScaleSwitch.checked
                }
            }
        }
    }

    // ================= 远程覆盖 =================
    SettingsCard {
        searchCategory: "basic"
        title: qsTr("Remote overrides")
        subtitle: qsTr("Used instead of the values above when streaming over the internet.")

        SettingsRow {
            title: qsTr("Remote Resolution")
            searchKeywords: "Remote Resolution"

            Row {
                spacing: Theme.spaceSm

                HardSwitch {
                    id: remoteResolutionSwitch
                    anchors.verticalCenter: parent.verticalCenter
                    checked: StreamingPreferences.remoteResolution
                    onToggled: {
                        StreamingPreferences.remoteResolution = checked
                    }
                }

                HardTextField {
                    id: remoteResolutionWidthField
                    anchors.verticalCenter: parent.verticalCenter
                    maximumLength: 4
                    inputMethodHints: Qt.ImhDigitsOnly
                    placeholderText: "1280"
                    validator: IntValidator{bottom:256; top:8192}
                    width: 96
                    visible: remoteResolutionSwitch.checked
                    text: StreamingPreferences.remoteResolutionWidth > 0 ? StreamingPreferences.remoteResolutionWidth.toString() : ""
                    onEditingFinished: {
                        var value = parseInt(text);
                        if (!isNaN(value)) {
                            StreamingPreferences.remoteResolutionWidth = value;
                        }
                    }
                }

                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "x"
                    font.bold: true
                    visible: remoteResolutionSwitch.checked
                }

                HardTextField {
                    id: remoteResolutionHeightField
                    anchors.verticalCenter: parent.verticalCenter
                    maximumLength: 4
                    inputMethodHints: Qt.ImhDigitsOnly
                    placeholderText: "720"
                    validator: IntValidator{bottom:256; top:8192}
                    width: 96
                    visible: remoteResolutionSwitch.checked
                    text: StreamingPreferences.remoteResolutionHeight > 0 ? StreamingPreferences.remoteResolutionHeight.toString() : ""
                    onEditingFinished: {
                        var value = parseInt(text);
                        if (!isNaN(value)) {
                            StreamingPreferences.remoteResolutionHeight = value;
                        }
                    }
                }
            }
        }

        SettingsRow {
            title: qsTr("Remote Frame Rate")
            searchKeywords: "Remote Frame Rate"

            Row {
                spacing: Theme.spaceSm

                HardSwitch {
                    id: remoteFpsSwitch
                    anchors.verticalCenter: parent.verticalCenter
                    checked: StreamingPreferences.remoteFps
                    onToggled: {
                        StreamingPreferences.remoteFps = checked
                    }
                }

                HardTextField {
                    id: remoteFpsRateField
                    anchors.verticalCenter: parent.verticalCenter
                    maximumLength: 3
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator{bottom:1; top:512}
                    placeholderText: "60"
                    width: 80
                    visible: remoteFpsSwitch.checked
                    text: StreamingPreferences.remoteFpsRate > 0 ? StreamingPreferences.remoteFpsRate.toString() : ""
                    onEditingFinished: {
                        var value = parseInt(text);
                        if (!isNaN(value)) {
                            StreamingPreferences.remoteFpsRate = value;
                        }
                    }
                }

                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("FPS")
                    font.bold: true
                    visible: remoteFpsSwitch.checked
                }
            }
        }
    }
}
