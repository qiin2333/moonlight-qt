pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "theme"

Column {
    id: card
    spacing: Theme.spaceSm
    property bool compact: false
    property alias actionButton: learnMore
    property Item nextAction
    property Item aboveAction

    Rectangle {
        visible: !card.compact
        width: parent.width
        height: 1
        color: Theme.line
    }

    Text {
        visible: !card.compact
        width: parent.width
        text: qsTr("Streaming technology partnerships")
        color: Theme.accentStrong
        font.family: Theme.fontSans
        font.pointSize: Theme.fontRowTitle
        font.weight: Font.Bold
        wrapMode: Text.Wrap
    }

    Text {
        visible: !card.compact
        width: parent.width
        text: qsTr("AlkaidLab develops streaming hosts, cross-platform clients, and virtual device drivers. We welcome product integration and joint development projects.")
        color: Theme.textSettingsSubtitle
        font.family: Theme.fontSans
        font.pointSize: Theme.fontBody
        wrapMode: Text.Wrap
    }

    HardButton {
        id: learnMore
        text: card.compact ? qsTr("Partnerships") : qsTr("Explore partnerships")
        focusPolicy: Qt.TabFocus
        KeyNavigation.right: card.nextAction
        KeyNavigation.up: card.aboveAction
        onClicked: partnership.open()
        Keys.onReturnPressed: clicked()
        Keys.onEnterPressed: clicked()
    }

    NavigableDialog {
        id: partnership
        readonly property bool narrow: availableWidth < 660
        property string failedUrl: ""

        function openLink(url) {
            failedUrl = Qt.openUrlExternally(url) ? "" : url
        }

        parent: Overlay.overlay
        title: qsTr("Partner with AlkaidLab")
        uppercaseTitle: false
        leftInset: 0
        rightInset: 0
        topInset: 0
        bottomInset: 0
        background: Panel {
            fill: Theme.surface
            accentBarWidth: Theme.accentBar
        }
        // The Add PC dialog can be constructed before its window has an overlay.
        width: parent ? Math.min(900, parent.width - 2 * Theme.spaceLg) : 900
        height: parent ? Math.min(implicitHeight, parent.height - 2 * Theme.spaceLg) : implicitHeight
        closePolicy: Popup.CloseOnEscape

        onOpened: {
            scroll.contentY = 0
            copyButton.forceActiveFocus(Qt.TabFocusReason)
        }
        onClosed: {
            copied.stop()
            failedUrl = ""
            Qt.callLater(function() {
                if (card.visible) learnMore.forceActiveFocus(Qt.TabFocusReason)
            })
        }

        contentItem: ColumnLayout {
            spacing: Theme.spaceLg

            Flickable {
                id: scroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                implicitHeight: body.implicitHeight
                contentHeight: body.implicitHeight
                contentWidth: width
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {
                    policy: scroll.contentHeight > scroll.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                }

                Column {
                    id: body
                    width: scroll.width - (scroll.contentHeight > scroll.height ? Theme.spaceLg : 0)
                    spacing: Theme.spaceMd

                    Text {
                        width: parent.width
                        text: qsTr("AlkaidLab is an open-source team based in China working on high-performance remote streaming and real-time interaction. We have helped bring cloud PCs to market and optimized streaming for a range of TVs and phones.") + "\n" +
                              qsTr("When the picture is sharp but controls feel sluggish, we trace each input through host encoding, network transport, client decoding, and rendering to find the bottleneck.")
                        color: Theme.text
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontRowTitle
                        lineHeight: 1.25
                        wrapMode: Text.Wrap
                    }

                    Repeater {
                        model: [
                            {
                                heading: qsTr("Product integration and joint development"),
                                intro: "",
                                topics: [
                                    {
                                        title: qsTr("Audio and video codecs"),
                                        detail: qsTr("Tune codecs for different GPUs and mobile chips to balance quality, latency, and power use."),
                                        tags: ["H.264", "HEVC", "AV1", "FFmpeg"]
                                    },
                                    {
                                        title: qsTr("Rendering and image enhancement"),
                                        detail: qsTr("Optimize frame pacing, upscaling, and high refresh rate presentation."),
                                        tags: ["Direct3D 11", "Vulkan", "Metal", "FSR"]
                                    },
                                    {
                                        title: qsTr("HDR and color management"),
                                        detail: qsTr("Process dynamic metadata, tone mapping, and brightness calibration for different displays."),
                                        tags: ["Dolby Vision", "HDR10+", "HDR Vivid", "HLG"]
                                    },
                                    {
                                        title: qsTr("Virtual displays and drivers"),
                                        detail: qsTr("Develop Windows virtual display drivers for GPU capture, multi-display layouts, and dynamic resolution."),
                                        tags: ["IddCx", "EDID", "DXGI", "WGC"]
                                    },
                                    {
                                        title: qsTr("Touch and input systems"),
                                        detail: qsTr("Optimize keyboard and mouse input and support precision touchpads, multitouch, and pen pressure and tilt."),
                                        tags: ["HID", "WM_POINTER", "Raw Input"]
                                    },
                                    {
                                        title: qsTr("Controllers and haptics"),
                                        detail: qsTr("Tune motion aiming and audio-driven haptics to distinguish engine rumble from short impacts."),
                                        tags: ["DualSense", "ViGEm", "Bluetooth"]
                                    },
                                    {
                                        title: qsTr("Real-time and spatial audio"),
                                        detail: qsTr("Optimize multichannel audio capture and playback, spatial audio, microphone return, and audio device switching."),
                                        tags: ["Opus", "PCM", "CoreAudio", "7.1.4"]
                                    },
                                    {
                                        title: qsTr("Peripheral virtualization and remote collaboration"),
                                        detail: qsTr("Use a local pen tablet to edit remote models and open project files through mapped folders."),
                                        tags: ["USB/IP", "WebSocket", "FUSE"]
                                    }
                                ]
                            },
                            {
                                heading: qsTr("Network acceleration and relay partnerships"),
                                intro: qsTr("Foundation Sunshine uses direct P2P connections. Public nodes help devices discover each other without relaying streams. We invite game acceleration providers and carriers to test cross-network connections with us."),
                                topics: [
                                    {
                                        title: qsTr("Real-time transport on poor networks"),
                                        detail: qsTr("Analyze jitter and packet loss and test adaptive bitrate, forward error correction, and frame recovery."),
                                        tags: ["RTP", "CCFB", "ABR", "FEC"]
                                    },
                                    {
                                        title: qsTr("Route selection and relay scheduling"),
                                        detail: qsTr("Compare routes across ISPs and evaluate low-latency relays when direct connections fail."),
                                        tags: ["NAT", "P2P", "UDP"]
                                    }
                                ]
                            }
                        ]

                        delegate: Panel {
                            id: area
                            required property var modelData
                            width: body.width
                            implicitHeight: areaContent.implicitHeight + 2 * Theme.spaceLg
                            shadowDepth: 0
                            fill: Theme.surface2

                            ColumnLayout {
                                id: areaContent
                                anchors.fill: parent
                                anchors.margins: Theme.spaceLg
                                spacing: Theme.spaceMd

                                Text {
                                    Layout.fillWidth: true
                                    text: area.modelData.heading
                                    font.family: Theme.fontSans
                                    font.pointSize: Theme.fontCardTitle
                                    font.bold: true
                                    color: Theme.accentStrong
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    Layout.fillWidth: true
                                    visible: text.length > 0
                                    text: area.modelData.intro
                                    wrapMode: Text.Wrap
                                    font.family: Theme.fontSans
                                    font.pointSize: Theme.fontBody
                                    color: Theme.textSettingsSubtitle
                                }

                                GridLayout {
                                    Layout.fillWidth: true
                                    columns: partnership.narrow ? 1 : 2
                                    columnSpacing: Theme.spaceXl
                                    rowSpacing: Theme.spaceMd

                                    Repeater {
                                        model: area.modelData.topics
                                        delegate: ColumnLayout {
                                            id: product
                                            required property var modelData
                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 1
                                            Layout.alignment: Qt.AlignTop
                                            spacing: Theme.spaceXs
                                            Text {
                                                Layout.fillWidth: true
                                                text: product.modelData.title
                                                wrapMode: Text.Wrap
                                                font.family: Theme.fontSans
                                                font.pointSize: Theme.fontRowTitle
                                                font.weight: Font.DemiBold
                                                color: Theme.text
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                text: product.modelData.detail
                                                wrapMode: Text.Wrap
                                                font.family: Theme.fontSans
                                                font.pointSize: Theme.fontBody
                                                color: Theme.textSettingsSubtitle
                                            }
                                            Flow {
                                                Layout.fillWidth: true
                                                Layout.preferredWidth: 1
                                                spacing: Theme.spaceXs

                                                Repeater {
                                                    model: product.modelData.tags
                                                    delegate: Rectangle {
                                                        required property string modelData
                                                        implicitWidth: tag.implicitWidth + Theme.spaceMd
                                                        implicitHeight: tag.implicitHeight + Theme.spaceXs
                                                        color: Theme.ink
                                                        border.color: Theme.lineStrong
                                                        Text {
                                                            id: tag
                                                            anchors.centerIn: parent
                                                            text: parent.modelData
                                                            color: Theme.accentStrong
                                                            font.family: Theme.fontMono
                                                            font.pointSize: Theme.fontCaption
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: qsTr("Planning a product or tackling a specific problem? Tell us about your target devices, use case, and what you want to improve.")
                        wrapMode: Text.Wrap
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontBody
                        color: Theme.textSettingsSubtitle
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                visible: partnership.failedUrl.length > 0
                text: qsTr("Could not open the website. Visit %1 in your browser.").arg(partnership.failedUrl)
                wrapMode: Text.Wrap
                color: Theme.danger
            }

            GridLayout {
                Layout.fillWidth: true
                columns: partnership.narrow ? 1 : 2
                rowSpacing: Theme.spaceSm
                columnSpacing: Theme.spaceMd

                RowLayout {
                    Layout.fillWidth: partnership.narrow
                    spacing: Theme.spaceSm
                    Text {
                        text: qsTr("Contact email")
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontBody
                        color: Theme.textDim
                    }
                    TextInput {
                        id: email
                        Layout.fillWidth: partnership.narrow
                        text: "alkaidlab@sky-hua.xyz"
                        readOnly: true
                        selectByMouse: true
                        activeFocusOnTab: false
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontRowTitle
                        font.weight: Font.DemiBold
                        color: Theme.text
                        selectionColor: Theme.accent
                        selectedTextColor: Theme.ink
                    }
                    HardButton {
                        id: copyButton
                        primary: true
                        text: copied.running ? qsTr("Copied") : qsTr("Copy")
                        onClicked: {
                            email.selectAll()
                            email.copy()
                            email.deselect()
                            copied.restart()
                        }
                        Timer { id: copied; interval: 1800 }
                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                        KeyNavigation.right: websiteButton
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceSm
                    Item { Layout.fillWidth: true }
                    HardButton {
                        id: websiteButton
                        text: qsTr("Visit website")
                        onClicked: partnership.openLink("https://www.alkaidlab.com")
                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                        KeyNavigation.right: githubButton
                    }
                    HardButton {
                        id: githubButton
                        text: qsTr("GitHub profile")
                        onClicked: partnership.openLink("https://github.com/AlkaidLab")
                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                        KeyNavigation.right: closeButton
                    }
                    HardButton {
                        id: closeButton
                        text: qsTr("Close")
                        onClicked: partnership.close()
                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                    }
                }
            }

            Keys.onPressed: function(event) {
                if (event.key === Qt.Key_Up || event.key === Qt.Key_Down ||
                        event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
                    const step = event.key === Qt.Key_Up || event.key === Qt.Key_Down ? 48 : scroll.height * 0.8
                    const delta = event.key === Qt.Key_Up || event.key === Qt.Key_PageUp ? -step : step
                    scroll.contentY = Math.max(0, Math.min(scroll.contentHeight - scroll.height, scroll.contentY + delta))
                    event.accepted = true
                }
            }
        }
    }
}
