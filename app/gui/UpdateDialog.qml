pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "theme"

NavigableDialog {
    id: dialog
    required property var checker
    required property bool hasBrowser
    property var offer: ({})
    // Consume the startup prompt once, but keep the toolbar shortcut after Later.
    property var pendingOffer: null
    property var availableUpdate: null
    property var blocks: []
    readonly property string preview: blocks.map(block => block.text).join("\n")
    property bool loadingNotes: false
    readonly property string releaseVersion: offer.version || offer.current || ""
    signal notesRequested(string version)
    property string status: ""
    property int progress: -1
    property bool downloading: false
    property bool verifying: false
    property bool inspected: false
    readonly property bool busy: downloading || verifying
    readonly property bool latest: !!offer.latest
    readonly property bool compact: !busy && !latest &&
        availableWidth < skipButton.implicitWidth + laterButton.implicitWidth +
                         (primaryButton.visible ? Math.max(136, primaryButton.implicitWidth) : 0) + 3 * Theme.spaceMd
    signal skipped(string version)
    signal openLink(string url)

    width: Math.min(648, parent ? parent.width - 32 : 648)
    readonly property real room: parent ? parent.height - 36 : 580
    readonly property int inset: width < 460 || room < 420 ? Theme.spaceLg : Theme.spaceXl
    leftPadding: inset + Theme.accentBar
    rightPadding: inset
    topPadding: inset
    bottomPadding: inset
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    function previewText(markdown) {
        // Keep release text inert, including image and link destinations.
        return markdown.replace(/^#{1,6}[ \t]+/gm, "")
                       .replace(/^[-*][ \t]+/gm, "• ")
                       .replace(/!?\[([^\]\n]*)\]\([^\n)]*\)/g, "$1")
                       .replace(/\*\*|\x60/g, "").trim()
    }
    function noteBlocks(markdown) {
        // Distinguish headings without handing release content to a rich-text parser.
        const lines = markdown.replace(/\r/g, "")
                              .replace(/^#{1,2}\s+[^\n]*Moonlight[^\n]*\n+/i, "").split("\n")
        const result = []
        let paragraph = []
        function flush() {
            const text = previewText(paragraph.join("\n"))
            if (text) result.push({text: text, heading: false})
            paragraph = []
        }
        for (const line of lines) {
            // Bound the number of delegates even when every line is a heading.
            if (result.length < 64 && /^#{1,6}[ \t]+/.test(line)) {
                flush()
                result.push({text: previewText(line), heading: true})
            } else {
                paragraph.push(line)
            }
        }
        flush()
        return result
    }
    function receiveNotes(version, text) {
        if (!loadingNotes || version !== releaseVersion || !visible) return
        blocks = noteBlocks(text)
        loadingNotes = false
    }
    function queueOffer(data) {
        availableUpdate = data.latest ? null : data
        pendingOffer = data
    }
    function reopen() {
        present(availableUpdate)
    }
    function present(data) {
        if (!data || busy || visible) return
        pendingOffer = null
        offer = data
        blocks = noteBlocks(data.notes || "")
        loadingNotes = !preview && !!releaseVersion
        status = ""
        progress = -1
        inspected = !!data.latest
        notesList.contentY = 0
        open()
    }
    function later() {
        if (verifying) return
        if (downloading && !checker.cancelDownload()) return
        downloading = false
        close()
    }
    function skip() {
        if (busy || latest || !opened) return
        if (checker.skipUpdate(offer.version)) {
            availableUpdate = null
            close()
            skipped(offer.version)
        } else {
            status = qsTr("Could not save your choice. Try again.")
        }
    }
    function proceed() {
        if (!opened || busy || latest) return
        if (!offer.installable) {
            if (hasBrowser) {
                openLink(offer.url)
                close()
            }
            return
        }
        downloading = true
        status = qsTranslate("main", "Preparing update...")
        laterButton.forceActiveFocus(Qt.TabFocusReason)
        checker.installUpdate(offer.url)
    }
    function failed() {
        downloading = verifying = inspected = false
        close()
    }
    onOpened: {
        laterButton.forceActiveFocus(Qt.TabFocusReason)
        if (loadingNotes) notesRequested(releaseVersion)
    }
    onAboutToHide: loadingNotes = false
    Shortcut {
        sequence: "Escape"
        enabled: dialog.opened && dialog.downloading
        onActivated: dialog.later()
    }

    ColumnLayout {
        width: dialog.availableWidth
        spacing: Theme.spaceLg

        Item {
            id: summary
            objectName: "updateSummary"
            Layout.fillWidth: true
            implicitHeight: Math.max(details.implicitHeight, artwork.active ? artwork.height : 0)

            Column {
                id: details
                anchors.verticalCenter: parent.verticalCenter
                width: summary.width - (artwork.active ? artwork.width + Theme.spaceXl : 0)
                spacing: Theme.spaceMd

                Label {
                    width: parent.width
                    text: dialog.busy ? dialog.status : dialog.latest
                          ? qsTranslate("AboutSettingsPage", "You are using the latest version.")
                          : qsTr("New version available")
                    textFormat: Text.PlainText
                    font.family: Theme.fontSans
                    font.pointSize: dialog.busy || dialog.latest ? Theme.fontCardTitle : Theme.fontHeroTitle
                    font.weight: Font.ExtraBold
                    color: Theme.text
                    wrapMode: Text.Wrap
                }

                RowLayout {
                    width: parent.width
                    spacing: Theme.spaceSm
                    visible: !!dialog.releaseVersion

                    Label {
                        visible: !dialog.latest && !!dialog.offer.current && !!dialog.offer.version
                        Layout.maximumWidth: details.width * 0.4
                        text: "v" + (dialog.offer.current || "")
                        textFormat: Text.PlainText
                        color: Theme.textDim
                        font.family: Theme.fontMono
                        font.pointSize: Theme.fontRowTitle
                        elide: Text.ElideMiddle
                    }
                    Label {
                        visible: !dialog.latest && !!dialog.offer.current && !!dialog.offer.version
                        text: "→"
                        font.pointSize: Theme.fontCardTitle
                        color: Theme.textDim
                    }
                    Label {
                        objectName: "targetVersion"
                        Layout.fillWidth: true
                        text: "v" + dialog.releaseVersion
                        textFormat: Text.PlainText
                        font.family: Theme.fontMono
                        font.weight: Font.Bold
                        font.pointSize: Theme.fontCardTitle
                        color: Theme.accentStrong
                        elide: Text.ElideMiddle
                    }
                }

                RowLayout {
                    width: Math.max(1, Math.min(implicitWidth, details.width))
                    visible: !!dialog.offer.name || !!dialog.offer.size
                    spacing: Theme.spaceSm
                    Label {
                        Layout.fillWidth: true
                        visible: !!dialog.offer.name
                        text: dialog.offer.name || ""
                        textFormat: Text.PlainText
                        font.pointSize: Theme.fontCaption
                        color: Theme.textDim
                        elide: Text.ElideMiddle
                        ToolTip.visible: truncated && fileHover.hovered
                        ToolTip.text: text.replace(/&/g, "&amp;").replace(/</g, "&lt;")
                        HoverHandler { id: fileHover }
                    }
                    Label {
                        visible: !!text
                        text: dialog.offer.size ? (dialog.offer.name ? "·  " : "") + dialog.offer.size : ""
                        textFormat: Text.PlainText
                        color: Theme.textDim
                        font.family: Theme.fontMono
                        font.pointSize: Theme.fontCaption
                    }
                }
            }

            Loader {
                id: artwork
                objectName: "updateArtwork"
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(174, Math.floor(summary.width * 0.34), Math.floor(dialog.room * 0.28))
                height: width
                active: dialog.visible && dialog.availableWidth >= 450 && dialog.room >= 390
                visible: active
                sourceComponent: UpdateWorkshop {
                    percent: dialog.progress
                    downloading: dialog.busy
                    inspected: dialog.inspected
                }
            }
        }

        ColumnLayout {
            id: changelog
            Layout.fillWidth: true
            spacing: Theme.spaceSm
            readonly property bool hasLink: dialog.hasBrowser && !!dialog.offer.page &&
                                            (dialog.latest || dialog.offer.page !== dialog.offer.url)
            visible: !dialog.busy && (hasLink || releaseText.hasContent)
            RowLayout {
                id: sectionHeader
                Layout.fillWidth: true
                spacing: Theme.spaceMd
                Label {
                    visible: !notes.visible
                    text: qsTr("Release notes")
                    color: Theme.text
                    font.family: Theme.fontSans
                    font.bold: true
                }
                AbstractButton {
                    id: notes
                    activeFocusOnTab: true
                    hoverEnabled: true
                    objectName: "releaseNotes"
                    visible: changelog.hasLink
                    text: qsTr("Release notes")
                    padding: 0
                    implicitWidth: contentItem.implicitWidth + Theme.spaceXs
                    implicitHeight: 30
                    contentItem: Text {
                        text: notes.text + "  ↗"
                        font.family: Theme.fontSans
                        font.pointSize: Theme.fontRowTitle
                        font.weight: Font.DemiBold
                        leftPadding: Theme.spaceXs
                        font.underline: notes.hovered
                        color: notes.hovered ? Theme.accentStrong : Theme.accent
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: "transparent"
                        border.color: Theme.accent
                        border.width: notes.visualFocus ? 2 : 0
                    }
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: dialog.openLink(dialog.offer.page)
                    Keys.onReturnPressed: clicked()
                    Keys.onEnterPressed: clicked()
                    KeyNavigation.down: releaseText.visible ? notesList : laterButton
                }
                Rectangle {
                    Layout.fillWidth: true
                    visible: releaseText.visible
                    implicitHeight: 1
                    color: Theme.lineStrong
                }
            }

            Item {
                id: releaseText
                objectName: "notesPreview"
                // Leave space for the measured header, controls and error message, even
                // when a translation wraps or the actions have to stack.
                readonly property real remaining: dialog.room - dialog.topPadding - dialog.bottomPadding
                    - summary.implicitHeight - sectionHeader.implicitHeight - changelog.spacing
                    - actions.implicitHeight - Theme.spaceLg * 3 - 1
                    - (failure.visible ? failure.implicitHeight + Theme.spaceLg : 0)
                readonly property bool hasContent: (dialog.loadingNotes || !!dialog.preview) && remaining >= 56
                visible: hasContent
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(0, Math.min(remaining, 280,
                    dialog.loadingNotes ? 120 : body.implicitHeight + Theme.spaceSm))

                Rectangle {
                    anchors.fill: parent
                    visible: notesList.activeFocus
                    color: "transparent"
                    border.color: Theme.accent
                }
                BusyIndicator {
                    anchors.centerIn: parent
                    running: dialog.loadingNotes && releaseText.visible
                }
                Flickable {
                    id: notesList
                    objectName: "notesList"
                    anchors.fill: parent
                    anchors.topMargin: Theme.spaceXs
                    anchors.bottomMargin: Theme.spaceXs
                    clip: true
                    contentWidth: width
                    contentHeight: body.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    activeFocusOnTab: true
                    ScrollBar.vertical: ScrollBar {
                        id: scrollBar
                        policy: ScrollBar.AsNeeded
                        active: notesList.contentHeight > notesList.height
                        padding: 0
                        background: Item {}
                        contentItem: Rectangle {
                            implicitWidth: 4
                            radius: 2
                            color: scrollBar.pressed || scrollBar.hovered ? Theme.accent : Theme.lineStrong
                        }
                    }
                    Keys.onDownPressed: {
                        if (atYEnd) laterButton.forceActiveFocus(Qt.TabFocusReason)
                        else contentY = Math.min(contentHeight - height, contentY + height * 0.75)
                    }
                    Keys.onUpPressed: {
                        if (!atYBeginning) contentY = Math.max(0, contentY - height * 0.75)
                        else if (notes.visible) notes.forceActiveFocus(Qt.TabFocusReason)
                        else laterButton.forceActiveFocus(Qt.TabFocusReason)
                    }
                    Column {
                        id: body
                        objectName: "notesBody"
                        x: Theme.spaceXs
                        width: Math.max(1, notesList.width - Theme.spaceLg)
                        spacing: Theme.spaceSm
                        Repeater {
                            model: dialog.blocks
                            delegate: Text {
                                required property var modelData
                                width: body.width
                                text: modelData.text
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                color: modelData.heading ? Theme.text : Theme.textSettingsSubtitle
                                lineHeight: 1.35
                                font.family: Theme.fontSans
                                font.pointSize: modelData.heading ? Theme.fontRowTitle : Theme.fontBody
                                font.weight: modelData.heading ? Font.Bold : Font.Normal
                            }
                        }
                    }
                }
                Rectangle {
                    anchors.left: notesList.left
                    anchors.right: notesList.right
                    anchors.rightMargin: Theme.spaceMd
                    anchors.bottom: notesList.bottom
                    height: Theme.spaceXl
                    visible: !notesList.atYEnd
                    gradient: Gradient {
                        GradientStop { position: 0; color: "transparent" }
                        GradientStop { position: 1; color: Theme.surface }
                    }
                }
            }
        }
        Label {
            id: failure
            Layout.fillWidth: true
            visible: !dialog.busy && !!dialog.status
            text: dialog.status
            textFormat: Text.PlainText
            color: Theme.danger
            wrapMode: Text.Wrap
        }
        ProgressBar {
            id: meter
            Layout.fillWidth: true
            visible: dialog.busy
            indeterminate: visible && dialog.progress < 0
            value: Math.max(0, dialog.progress) / 100
            padding: 0
            background: Rectangle { implicitHeight: 6; color: Theme.lineStrong }
            contentItem: Item {
                implicitHeight: 6
                Rectangle {
                    id: fillBar
                    height: parent.height
                    width: parent.width * (meter.indeterminate ? 0.25 : meter.visualPosition)
                    color: Theme.accent
                    SequentialAnimation on x {
                        running: meter.indeterminate
                        loops: Animation.Infinite
                        NumberAnimation { to: meter.availableWidth * 0.75; duration: 720 }
                        NumberAnimation { to: 0; duration: 720 }
                        onStopped: fillBar.x = 0
                    }
                }
            }
        }
        Rectangle {
            Layout.fillWidth: true
            visible: actions.visible && !dialog.busy
            implicitHeight: 1
            color: Theme.line
        }
        GridLayout {
            id: actions
            Layout.fillWidth: true
            visible: !dialog.verifying
            columns: dialog.compact ? 1 : 4
            columnSpacing: Theme.spaceMd
            rowSpacing: Theme.spaceSm
            AbstractButton {
                id: skipButton
                activeFocusOnTab: true
                hoverEnabled: true
                objectName: "skipVersion"
                Layout.fillWidth: dialog.compact
                implicitHeight: 40
                horizontalPadding: Theme.spaceXs
                implicitWidth: contentItem.implicitWidth + 2 * horizontalPadding
                visible: !dialog.busy && !dialog.latest
                text: qsTr("Skip this version")
                contentItem: Text {
                    text: skipButton.text
                    font.family: Theme.fontSans
                    font.pointSize: Theme.fontBody
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    color: skipButton.hovered || skipButton.visualFocus ? Theme.text : Theme.textDim
                }
                background: Rectangle {
                    color: skipButton.hovered ? Theme.surface2 : "transparent"
                    border.width: skipButton.visualFocus ? 2 : 0
                    border.color: Theme.accent
                }
                onClicked: dialog.skip()
                Keys.onEnterPressed: clicked()
                Keys.onReturnPressed: clicked()
                KeyNavigation.up: releaseText.visible ? notesList : notes.visible ? notes : null
                KeyNavigation.right: laterButton
                KeyNavigation.down: laterButton
            }
            Item { Layout.fillWidth: true; visible: !dialog.compact }
            HardButton {
                id: laterButton
                objectName: "updateLater"
                Layout.fillWidth: dialog.compact
                Layout.preferredHeight: 40
                text: dialog.downloading ? qsTr("Cancel download") :
                      dialog.latest ? qsTranslate("main", "Close") : qsTr("Later")
                primary: dialog.latest
                onClicked: dialog.later()
                onPressAndHold: if (!dialog.busy) dialog.skip()
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.up: dialog.compact && skipButton.visible ? skipButton :
                                  releaseText.visible ? notesList : notes.visible ? notes : null
                KeyNavigation.left: skipButton.visible ? skipButton : null
                KeyNavigation.right: primaryButton.visible ? primaryButton : null
                KeyNavigation.down: primaryButton.visible ? primaryButton : null
            }
            HardButton {
                id: primaryButton
                objectName: "updateNow"
                Layout.fillWidth: dialog.compact
                Layout.preferredHeight: 40
                Layout.minimumWidth: Math.min(136, dialog.availableWidth)
                Layout.preferredWidth: Math.max(136, implicitWidth)
                horizontalPadding: Theme.spaceXl
                visible: !dialog.busy && !dialog.latest && (!!dialog.offer.installable || dialog.hasBrowser)
                primary: true
                text: dialog.offer.installable ? qsTr("Update and restart") : qsTr("Browser download")
                onClicked: dialog.proceed()
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.up: laterButton
                KeyNavigation.left: laterButton
            }
        }
    }
}
