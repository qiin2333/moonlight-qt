import QtQuick 2.9
import QtQuick.Controls
import QtQuick.Layouts 1.3
import "."
import "../theme"
import ".."

import StreamingPreferences 1.0
import SystemProperties 1.0

// 「基本设置」——第一个迁移到新架构的分类。
// 逻辑与旧 SettingsView 的 basicSettingsGroupBox 完全一致，只是换成卡片 + 设置行。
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
        const native = SystemProperties.currentScreenResolution
        const nativeFps = SystemProperties.currentScreenFps
        const useNative = StreamingPreferences.followScreenResolution && nativeResolutionAvailable
        const useNativeFps = StreamingPreferences.followScreenFps && nativeFps > 0
        if (!useNative && !useNativeFps)
            return fallback
        return StreamingPreferences.recommendedBitrateForDisplayMode(
            useNative ? native.width : StreamingPreferences.width,
            useNative ? native.height : StreamingPreferences.height,
            useNativeFps ? nativeFps : StreamingPreferences.fps)
    }
    readonly property int displayBitrate: StreamingPreferences.autoAdjustBitrate &&
        (StreamingPreferences.followScreenResolution || StreamingPreferences.followScreenFps)
        ? displayRecommendedBitrate : StreamingPreferences.bitrateKbps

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

    // ================= 画面 =================
    SettingsCard {
        searchCategory: "basic"
        title: qsTr("Streaming quality")
        subtitle: qsTr("Setting values too high for your PC or network connection may cause lag, stuttering, or errors.")

        SettingsRow {
            title: qsTr("Resolution and FPS")
            searchKeywords: "Resolution and FPS"

            Row {
                spacing: Theme.spaceSm

                AutoResizingComboBox {
                    id: resolutionComboBox

                    maximumWidth: 300
                    textRole: "text"

                    function rebuild() {
                        if (popup.visible || customResolutionDialog.visible)
                            return

                        const native = SystemProperties.currentScreenResolution
                        const safe = SystemProperties.currentScreenSafeArea
                        const follow = StreamingPreferences.followScreenResolution
                        const savedWidth = StreamingPreferences.width
                        const savedHeight = StreamingPreferences.height
                        const max = SystemProperties.maximumResolution
                        const maxPixels = max.width > 0 && max.height > 0 ? max.width * max.height : 0
                        const presets = [
                            [qsTr("720p"), 1280, 720],
                            [qsTr("1080p"), 1920, 1080],
                            [qsTr("1440p"), 2560, 1440],
                            [qsTr("4K"), 3840, 2160]
                        ]
                        if (safe.width > 0) {
                            presets.push([formatResolution(qsTr("Native (Excluding Notch)"), safe.width, safe.height),
                                          safe.width, safe.height])
                        }

                        resolutionListModel.clear()
                        if (basicPage.nativeResolutionAvailable) {
                            addResolution(formatResolution(qsTr("Native"), native.width, native.height),
                                          native.width, native.height, true, false)
                        } else if (follow) {
                            const text = qsTr("Native") + " → " + savedWidth + "x" + savedHeight
                            addResolution(text, savedWidth, savedHeight, true, false)
                        }

                        let selected = follow ? 0 : -1
                        for (const preset of presets) {
                            const [label, width, height] = preset
                            if (maxPixels > 0 && width * height > maxPixels)
                                continue
                            if (!follow && width === savedWidth && height === savedHeight && selected < 0)
                                selected = resolutionListModel.count
                            addResolution(label, width, height, false, false)
                        }

                        const isCustom = selected < 0
                        if (isCustom)
                            selected = resolutionListModel.count
                        addResolution(isCustom ? formatResolution(qsTr("Custom"), savedWidth, savedHeight) : qsTr("Custom"),
                                      savedWidth, savedHeight, false, true)
                        currentIndex = selected
                        recalculateWidth()
                    }

                    function formatResolution(label, width, height) {
                        return label + " (" + width + "x" + height + ")"
                    }

                    function addResolution(text, width, height, follow, custom) {
                        resolutionListModel.append({
                            "text": text,
                            "video_width": width,
                            "video_height": height,
                            "follow": follow,
                            "is_custom": custom
                        })
                    }

                    model: ListModel { id: resolutionListModel }

                    Component.onCompleted: rebuild()

                    Connections {
                        target: resolutionComboBox.popup
                        function onClosed() { Qt.callLater(resolutionComboBox.rebuild) }
                    }

                    onActivated: {
                        const entry = resolutionListModel.get(currentIndex)
                        if (entry.is_custom) {
                            customResolutionDialog.open()
                        } else if (entry.follow) {
                            StreamingPreferences.followScreenResolution = true
                        } else {
                            setFixedResolution(entry.video_width, entry.video_height)
                        }
                    }

                    function setFixedResolution(width, height) {
                        StreamingPreferences.width = width
                        StreamingPreferences.height = height
                        StreamingPreferences.followScreenResolution = false
                    }

                    NavigableDialog {
                        id: customResolutionDialog
                        standardButtons: Dialog.Ok | Dialog.Cancel
                        onOpened: {
                            // Force keyboard focus on the textbox so keyboard navigation works
                            widthField.forceActiveFocus()

                            // standardButton() was added in Qt 5.10, so we must check for it first
                            if (customResolutionDialog.standardButton) {
                                customResolutionDialog.standardButton(Dialog.Ok).enabled = customResolutionDialog.isInputValid()
                            }
                        }

                        onClosed: {
                            widthField.clear()
                            heightField.clear()
                            Qt.callLater(resolutionComboBox.rebuild)
                        }

                        function isInputValid() {
                            // If we have text in either textbox that isn't valid,
                            // reject the input.
                            if ((!widthField.acceptableInput && widthField.text) ||
                                    (!heightField.acceptableInput && heightField.text)) {
                                return false
                            }

                            // The textboxes need to have text or placeholder text
                            if ((!widthField.text && !widthField.placeholderText) ||
                                    (!heightField.text && !heightField.placeholderText)) {
                                return false
                            }

                            return true
                        }

                        onAccepted: {
                            // Reject if there's invalid input
                            if (!isInputValid()) {
                                reject()
                                return
                            }

                            resolutionComboBox.setFixedResolution(
                                parseInt(widthField.text || widthField.placeholderText),
                                parseInt(heightField.text || heightField.placeholderText))
                        }

                        ColumnLayout {
                            Label {
                                text: qsTr("Custom resolutions are not officially supported by GeForce Experience, so it will not set your host display resolution. You will need to set it manually while in game.") + "\n\n" +
                                      qsTr("Resolutions that are not supported by your client or host PC may cause streaming errors.") + "\n"
                                wrapMode: Label.WordWrap
                                Layout.maximumWidth: 300
                            }

                            Label {
                                text: qsTr("Enter a custom resolution:")
                                font.bold: true
                            }

                            RowLayout {
                                HardTextField {
                                    id: widthField
                                    maximumLength: 5
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    placeholderText: String(StreamingPreferences.width)
                                    validator: IntValidator{bottom:256; top:8192}
                                    focus: true

                                    onTextChanged: {
                                        // standardButton() was added in Qt 5.10, so we must check for it first
                                        if (customResolutionDialog.standardButton) {
                                            customResolutionDialog.standardButton(Dialog.Ok).enabled = customResolutionDialog.isInputValid()
                                        }
                                    }

                                    Keys.onReturnPressed: {
                                        customResolutionDialog.accept()
                                    }

                                    Keys.onEnterPressed: {
                                        customResolutionDialog.accept()
                                    }
                                }

                                Label {
                                    text: "x"
                                    font.bold: true
                                }

                                HardTextField {
                                    id: heightField
                                    maximumLength: 5
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    placeholderText: String(StreamingPreferences.height)
                                    validator: IntValidator{bottom:256; top:8192}

                                    onTextChanged: {
                                        // standardButton() was added in Qt 5.10, so we must check for it first
                                        if (customResolutionDialog.standardButton) {
                                            customResolutionDialog.standardButton(Dialog.Ok).enabled = customResolutionDialog.isInputValid()
                                        }
                                    }

                                    Keys.onReturnPressed: {
                                        customResolutionDialog.accept()
                                    }

                                    Keys.onEnterPressed: {
                                        customResolutionDialog.accept()
                                    }
                                }
                            }
                        }
                    }
                }

                AutoResizingComboBox {
                    id: fpsComboBox

                    maximumWidth: 180
                    textRole: "text"

                    NavigableDialog {
                        id: customFpsDialog
                        standardButtons: Dialog.Ok | Dialog.Cancel

                        function isInputValid() {
                            // If we have text that isn't valid, reject the input.
                            if (!fpsField.acceptableInput && fpsField.text) {
                                return false
                            }

                            // The textbox needs to have text or placeholder text
                            if (!fpsField.text && !fpsField.placeholderText) {
                                return false
                            }

                            return true
                        }

                        onOpened: {
                            // Force keyboard focus on the textbox so keyboard navigation works
                            fpsField.forceActiveFocus()

                            // standardButton() was added in Qt 5.10, so we must check for it first
                            if (customFpsDialog.standardButton) {
                                customFpsDialog.standardButton(Dialog.Ok).enabled = customFpsDialog.isInputValid()
                            }
                        }

                        onClosed: {
                            fpsField.clear()
                            Qt.callLater(fpsComboBox.rebuild)
                        }

                        onAccepted: {
                            // Reject if there's invalid input
                            if (!isInputValid()) {
                                reject()
                                return
                            }

                            fpsComboBox.setFixedFps(parseInt(fpsField.text || fpsField.placeholderText))
                        }

                        ColumnLayout {
                            Label {
                                text: qsTr("Enter a custom frame rate:")
                                font.bold: true
                            }

                            RowLayout {
                                HardTextField {
                                    id: fpsField
                                    maximumLength: 4
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    placeholderText: String(StreamingPreferences.fps)
                                    validator: IntValidator{bottom:10; top:9999}
                                    focus: true

                                    onTextChanged: {
                                        // standardButton() was added in Qt 5.10, so we must check for it first
                                        if (customFpsDialog.standardButton) {
                                            customFpsDialog.standardButton(Dialog.Ok).enabled = customFpsDialog.isInputValid()
                                        }
                                    }

                                    Keys.onReturnPressed: {
                                        customFpsDialog.accept()
                                    }

                                    Keys.onEnterPressed: {
                                        customFpsDialog.accept()
                                    }
                                }
                            }
                        }
                    }

                    function rebuild() {
                        if (popup.visible || customFpsDialog.visible)
                            return

                        const native = SystemProperties.currentScreenFps
                        const follow = StreamingPreferences.followScreenFps
                        const saved = StreamingPreferences.fps
                        fpsListModel.clear()
                        if (native > 0 || follow) {
                            const rate = native > 0 ? native : saved
                            const text = native > 0 ? qsTr("Native") + " (" + qsTr("%1 FPS").arg(rate) + ")" : qsTr("Native")
                            addFps(text, rate, true, false)
                        }

                        let selected = follow ? 0 : -1
                        for (const rate of [30, 60]) {
                            if (!follow && saved === rate)
                                selected = fpsListModel.count
                            addFps(rate === 30 ? qsTr("30 FPS") : qsTr("60 FPS"), rate, false, false)
                        }

                        const isCustom = selected < 0
                        if (isCustom)
                            selected = fpsListModel.count
                        addFps(isCustom ? qsTr("Custom (%1 FPS)").arg(saved) : qsTr("Custom"), saved, false, true)
                        currentIndex = selected
                        recalculateWidth()
                    }

                    function addFps(text, fps, follow, custom) {
                        fpsListModel.append({
                            "text": text,
                            "video_fps": fps,
                            "follow": follow,
                            "is_custom": custom
                        })
                    }

                    model: ListModel { id: fpsListModel }

                    Component.onCompleted: rebuild()

                    Connections {
                        target: fpsComboBox.popup
                        function onClosed() { Qt.callLater(fpsComboBox.rebuild) }
                    }

                    function setFixedFps(fps) {
                        StreamingPreferences.fps = fps
                        StreamingPreferences.followScreenFps = false
                    }

                    onActivated: {
                        const entry = fpsListModel.get(currentIndex)
                        if (entry.is_custom) {
                            customFpsDialog.open()
                        } else if (entry.follow) {
                            StreamingPreferences.followScreenFps = true
                        } else {
                            setFixedFps(entry.video_fps)
                        }
                    }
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
            title: StreamingPreferences.enableSunshineAbr ? qsTr("Video bitrate limit") : qsTr("Video bitrate")
            searchKeywords: "Video bitrate limit Video bitrate"
            description: (basicPage.pyrowaveSelected
                          ? qsTr("Recommended PyroWave bitrate scales with resolution and frame rate. Actual encoder bitrate may be limited by the host.") + "\n" +
                            qsTr("Estimated video bandwidth: %1 Mbps with PyroWave FEC, before packet headers and audio.").arg(Math.ceil(basicPage.displayBitrate * 17 / 16000)) +
                            (basicPage.displayBitrate < basicPage.displayRecommendedBitrate ? "\n" + qsTr("Below the recommended bitrate, fine detail may be lost.") : "")
                          : StreamingPreferences.enableSunshineAbr
                          ? qsTr("The highest video bitrate ABR may select. FEC adds extra bandwidth.")
                          : qsTr("Lower the bitrate on slower connections. Raise the bitrate to increase image quality.")) + "\n" +
                         (StreamingPreferences.autoAdjustBitrate
                          ? qsTr("Recommended bitrate follows resolution and frame rate. Entering a value keeps it fixed.")
                          : qsTr("Your selected value is kept when resolution or frame rate changes."))

            Row {
                spacing: Theme.spaceSm
                SpinBox {
                    id: bitrateInput
                    width: 150
                    from: basicPage.bitrateMinKbps
                    to: basicPage.bitrateMaxKbps
                    stepSize: 500
                    editable: true
                    value: basicPage.displayBitrate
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
                    onValueModified: {
                        StreamingPreferences.autoAdjustBitrate = false
                        StreamingPreferences.bitrateKbps = value
                    }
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
                value: bitrateToSliderValue(basicPage.displayBitrate)
                stepSize: 1
                from: 0
                to: bitrateSliderMax
                snapMode: Slider.SnapOnRelease
                Accessible.name: bitrateRow.title
                Accessible.description: bitrateRow.description
                onMoved: {
                    StreamingPreferences.autoAdjustBitrate = false
                    StreamingPreferences.bitrateKbps = sliderValueToBitrate(value)
                }
            }
            HardButton {
                anchors.right: parent.right
                anchors.rightMargin: Theme.spaceMd
                text: qsTr("Use recommended bitrate (%1 Mbps)").arg(Number(defaultBitrate / 1000).toLocaleString(Qt.locale(), "f", defaultBitrate % 1000 === 0 ? 0 : 1))
                readonly property int defaultBitrate: basicPage.displayRecommendedBitrate
                enabled: !StreamingPreferences.autoAdjustBitrate || basicPage.displayBitrate !== defaultBitrate
                onClicked: {
                    StreamingPreferences.autoAdjustBitrate = true
                    StreamingPreferences.bitrateKbps = StreamingPreferences.recommendedBitrateKbps
                }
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
