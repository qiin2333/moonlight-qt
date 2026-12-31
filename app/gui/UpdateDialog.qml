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
    property string preview: ""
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
                         primaryButton.implicitWidth + 2 * Theme.spaceSm
    signal skipped(string version)
    signal openLink(string url)

    width: Math.min(512, parent ? parent.width - 32 : 512)
    readonly property real room: parent ? parent.height - 36 : 580
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    function previewText(markdown) {
        // Keep release text inert. Strip the duplicate release heading and
        // link destinations, including images, before displaying as plain text.
        return markdown.replace(/\r/g, "")
                       .replace(/^#{1,2}\s+[^\n]*Moonlight[^\n]*\n+/i, "")
                       .replace(/^#{1,6}[ \t]+/gm, "")
                       .replace(/^[-*][ \t]+/gm, "• ")
                       .replace(/!?\[([^\]\n]*)\]\([^\n)]*\)/g, "$1")
                       .replace(/\*\*|\x60/g, "").trim()
    }
    function receiveNotes(version, text) {
        if (!loadingNotes || version !== releaseVersion || !visible) return
        preview = previewText(text)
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
        preview = previewText(data.notes || "")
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
        spacing: Theme.spaceMd
        Loader {
            Layout.fillWidth: true
            readonly property real space: dialog.room - 240 - (dialog.compact ? 90 : 0) -
                                          (releaseText.visible ? releaseText.Layout.preferredHeight : 0)
            Layout.preferredHeight: Math.min(dialog.availableWidth * 0.6, Math.max(0, space))
            active: dialog.visible && space >= 100
            visible: active
            sourceComponent: UpdateWorkshop {
                percent: dialog.progress
                downloading: dialog.busy
                inspected: dialog.inspected
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: dialog.busy ? dialog.status : dialog.latest
                      ? qsTranslate("AboutSettingsPage", "You are using the latest version.")
                      : qsTr("New version available")
                textFormat: Text.PlainText
                font.family: Theme.fontSans
                font.pointSize: Theme.fontCardTitle
                font.bold: true
                color: Theme.text
                wrapMode: Text.Wrap
            }
            HardLink {
                id: notes
                objectName: "releaseNotes"
                visible: !dialog.busy && dialog.hasBrowser && !!dialog.offer.page &&
                         (dialog.latest || dialog.offer.page !== dialog.offer.url)
                text: qsTr("Release notes")
                onClicked: dialog.openLink(dialog.offer.page)
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.down: laterButton
            }
        }
        Label {
            Layout.fillWidth: true
            text: dialog.latest ? "v" + dialog.offer.current :
                  dialog.offer.version ? "v" + dialog.offer.current + "  →  v" + dialog.offer.version : ""
            font.family: Theme.fontMono
            font.bold: true
            font.pointSize: Theme.fontRowTitle
            color: Theme.accentStrong
            elide: Text.ElideMiddle
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !!dialog.offer.name
            Label {
                Layout.fillWidth: true
                text: dialog.offer.name || ""
                textFormat: Text.PlainText
                font.pointSize: Theme.fontCaption
                color: Theme.textDim
                elide: Text.ElideMiddle
            }
            Label {
                text: dialog.offer.size || ""
                color: Theme.textDim
                font.family: Theme.fontMono
                font.pointSize: Theme.fontCaption
            }
        }
        Rectangle {
            id: releaseText
            objectName: "notesPreview"
            visible: !dialog.busy && (dialog.loadingNotes || !!dialog.preview) && dialog.room > 320
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(64, Math.min(156, dialog.room - (dialog.compact ? 350 : 260)))
            color: Theme.surface2
            border.color: notesList.activeFocus ? Theme.accent : Theme.line
            Flickable {
                id: notesList
                objectName: "notesList"
                anchors.fill: parent
                anchors.margins: Theme.spaceMd
                clip: true
                contentWidth: width
                contentHeight: body.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                activeFocusOnTab: true
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                Keys.onDownPressed: {
                    if (atYEnd) laterButton.forceActiveFocus(Qt.TabFocusReason)
                    else contentY = Math.min(contentHeight - height, contentY + height * 0.75)
                }
                Keys.onUpPressed: {
                    if (!atYBeginning) contentY = Math.max(0, contentY - height * 0.75)
                    else if (notes.visible) notes.forceActiveFocus(Qt.TabFocusReason)
                    else laterButton.forceActiveFocus(Qt.TabFocusReason)
                }
                Label {
                    id: body
                    objectName: "notesBody"
                    width: notesList.width - Theme.spaceMd
                    text: dialog.loadingNotes ? qsTr("Release notes") + "…" : dialog.preview
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.textSettingsSubtitle
                    lineHeight: 1.25
                    font.family: Theme.fontSans
                    font.pointSize: Theme.fontBody
                }
            }
        }
        Label {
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
        GridLayout {
            Layout.fillWidth: true
            visible: !dialog.verifying
            columns: dialog.compact || dialog.downloading || dialog.latest ? 1 : 3
            columnSpacing: Theme.spaceSm
            rowSpacing: Theme.spaceSm
            HardButton {
                id: skipButton
                objectName: "skipVersion"
                Layout.fillWidth: true
                visible: !dialog.busy && !dialog.latest
                text: qsTr("Skip this version")
                onClicked: dialog.skip()
                Keys.onEnterPressed: clicked()
                Keys.onReturnPressed: clicked()
                KeyNavigation.up: releaseText.visible ? notesList : notes.visible ? notes : null
                KeyNavigation.right: laterButton
                KeyNavigation.down: laterButton
            }
            HardButton {
                id: laterButton
                objectName: "updateLater"
                Layout.fillWidth: true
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
                Layout.fillWidth: true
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
