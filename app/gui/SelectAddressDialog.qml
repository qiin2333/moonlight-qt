import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ComputerManager 1.0
import "theme"

NavigableDialog {
    id: control

    property string promptText: ""
    property var addresses: []
    property string preferred: ""
    property int editIndex: -1
    property bool editing: false
    property string errorMessage: ""
    property var connectionInfo: ({})
    readonly property string connectedEndpoint: connectionInfo.current || ""
    readonly property bool showSeparateConnection: connectedEndpoint !== "" &&
        (connectionInfo.direct || !addresses.some(function(item) {
            return item.endpoint === control.connectedEndpoint
        }))

    // Update only live status. Replacing the model would discard pending edits.
    Connections {
        target: control.visible ? ComputerManager : null
        function onHostAddressStatusChanged(uuid) {
            if (control.addresses.length && control.addresses[0].uuid === uuid)
                control.connectionInfo = ComputerManager.hostAddressStatus(uuid)
        }
    }

    title: editing ? (editIndex < 0 ? qsTr("Add address") : qsTr("Edit address"))
                   : qsTr("Select Connection IP")
    // The custom panel draws its own shadow inside the window margins.
    leftInset: 0
    rightInset: 0
    topInset: 0
    bottomInset: 0
    width: Overlay.overlay ? Math.min(620, Overlay.overlay.width - 32) : 620
    height: Overlay.overlay ? Math.min(implicitHeight, Overlay.overlay.height - 24) : implicitHeight
    readonly property bool compact: Overlay.overlay && Overlay.overlay.height < 480
    topPadding: compact ? Theme.spaceMd : Theme.spaceXl
    bottomPadding: compact ? Theme.spaceMd : Theme.spaceXl
    closePolicy: editing ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    // Keep edits local until Save. Resolve the PC by UUID even if the grid reorders.
    function showAddresses(items) {
        if (!items.length)
            return
        addresses = items
        connectionInfo = ComputerManager.hostAddressStatus(items[0].uuid)
        preferred = ""
        editing = false
        errorMessage = ""
        routes.currentIndex = 0
        for (var i = 0; i < items.length; ++i) {
            if (items[i].isActive) {
                preferred = items[i].endpoint
                routes.currentIndex = i
            }
        }
        open()
    }

    function edit(index) {
        editIndex = index
        endpoint.text = index < 0 ? "" : addresses[index].endpoint
        labelField.text = index < 0 ? "" : addresses[index].label
        errorMessage = ""
        editing = true
        endpoint.forceActiveFocus()
        endpoint.selectAll()
    }

    function addressDescription(item) {
        if (item.isAuto)
            return qsTr("Try available addresses automatically")
        var type = item.isManual && !item.isDiscovered ? qsTr("Manual") : item.type
        if (!showSeparateConnection && item.endpoint === connectedEndpoint)
            return type + "  ·  " + qsTr("Connected")
        if (!connectionInfo.tested || connectionInfo.tested.indexOf(item.endpoint) < 0)
            return type + "  ·  " + qsTr("Not verified")
        return type
    }

    function backToList(index) {
        errorMessage = ""
        editing = false
        routes.currentIndex = Math.max(0, Math.min(index, addresses.length - 1))
        routes.forceActiveFocus(Qt.TabFocusReason)
    }

    function removeManual(items, index) {
        var previous = items[index]
        if (previous.isDiscovered) {
            // Removing a manual entry must not hide a matching LAN/WAN address.
            items[index] = Object.assign({}, previous, {isManual: false, label: "", display: previous.endpoint})
        } else {
            items.splice(index, 1)
        }
    }

    function remove(index) {
        var items = addresses.slice()
        if (preferred === items[index].endpoint)
            preferred = ""
        removeManual(items, index)
        addresses = items
        backToList(index)
    }

    function applyEdit() {
        var value = ComputerManager.normalizeHostAddress(endpoint.text)
        if (!value) {
            errorMessage = qsTr("Enter a valid host and a port from 1 to 65535.")
            return
        }
        var items = addresses.slice()
        for (var i = 1; i < items.length; ++i) {
            if (i !== editIndex && items[i].endpoint === value) {
                errorMessage = qsTr("This address is already listed.")
                return
            }
        }
        var previous = editIndex < 0 ? null : items[editIndex]
        var unchanged = previous && previous.endpoint === value
        var item = unchanged ? Object.assign({}, previous) :
                   { isManual: true, endpoint: value, type: qsTr("Manual") }
        item.label = labelField.text.trim()
        item.display = item.label ? item.label + "  ·  " + value : value
        var index = editIndex
        if (previous) {
            if (preferred === previous.endpoint)
                preferred = value
            if (!unchanged && previous.isDiscovered) {
                removeManual(items, index)
                index = -1
            }
        }
        if (index < 0)
            index = items.length
        items[index] = item
        addresses = items
        backToList(index)
    }

    function save() {
        var manual = addresses.filter(function(item) { return item.isManual })
        if (!ComputerManager.saveHostAddresses(addresses[0].uuid, addresses[0].revision, manual, preferred)) {
            errorMessage = qsTr("Could not save addresses. Reopen this dialog and try again.")
            return
        }
        accept()
    }

    onOpened: {
        routes.positionViewAtIndex(routes.currentIndex, ListView.Contain)
        routes.forceActiveFocus()
    }
    onClosed: addresses = []

    contentItem: ColumnLayout {
        spacing: control.compact ? Theme.spaceSm : Theme.spaceMd
        Keys.onEscapePressed: function(event) {
            if (control.editing)
                control.backToList(routes.currentIndex)
            else
                event.accepted = false
        }

        Text {
            Layout.fillWidth: true
            text: control.editing ? qsTr("IP address or hostname") : control.promptText
            textFormat: Text.PlainText
            color: Theme.text
            font.family: Theme.fontSans
            font.pointSize: Theme.fontRowTitle
            font.bold: true
            maximumLineCount: 2
            elide: Text.ElideRight
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: !control.editing && control.showSeparateConnection
            text: qsTr("Connected") + (control.connectionInfo.direct ? "  ·  EasyTier" : "")
                  + "  ·  " + control.connectedEndpoint
            textFormat: Text.PlainText
            elide: Text.ElideMiddle
            color: Theme.accentStrong
            font.family: Theme.fontMono
            font.pointSize: Theme.fontBody
        }

        ListView {
            id: routes
            visible: !control.editing
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spaceXs
            Layout.preferredHeight: (60 + spacing) * Math.max(1, Math.min(count, 5)) - spacing
            // Narrow rows move their actions below the address after the layout pass.
            function revealCurrent() {
                if (visible && currentIndex >= 0) {
                    forceLayout()
                    positionViewAtIndex(currentIndex, ListView.Contain)
                }
            }
            onHeightChanged: Qt.callLater(revealCurrent)
            onWidthChanged: Qt.callLater(revealCurrent)
            model: control.addresses
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { id: scroll }
            Keys.onDownPressed: {
                if (currentIndex < count - 1)
                    incrementCurrentIndex()
                else
                    addButton.forceActiveFocus()
            }
            Keys.onUpPressed: decrementCurrentIndex()
            Keys.onReturnPressed: control.preferred = control.addresses[currentIndex].endpoint
            Keys.onEnterPressed: control.preferred = control.addresses[currentIndex].endpoint
            Keys.onSpacePressed: control.preferred = control.addresses[currentIndex].endpoint
            Keys.onRightPressed: {
                if (currentItem && currentItem.editButton.visible)
                    currentItem.editButton.forceActiveFocus(Qt.TabFocusReason)
            }

            delegate: ChoiceRow {
                id: row
                required property var modelData
                required property int index
                width: routes.width - (routes.contentHeight > routes.height ? scroll.width + Theme.spaceXs : 0)
                height: stackActions ? 88 : 60
                title: modelData.display
                subtitle: control.addressDescription(modelData)
                selected: control.preferred === modelData.endpoint
                onChosen: {
                    routes.currentIndex = index
                    control.preferred = modelData.endpoint
                    routes.forceActiveFocus()
                }
                editButton.text: modelData.isManual ? qsTr("Edit") : ""
                editButton.onClicked: control.edit(row.index)
                editButton.onActiveFocusChanged: if (editButton.activeFocus) routes.currentIndex = row.index
                removeButton.text: modelData.isManual ? qsTr("Remove") : ""
                removeButton.enabled: control.addresses.length > 2 || !!modelData.isDiscovered
                removeButton.onClicked: control.remove(row.index)
                removeButton.onActiveFocusChanged: if (removeButton.activeFocus) routes.currentIndex = row.index
            }
        }

        HardTextField {
            id: endpoint
            visible: control.editing
            Layout.fillWidth: true
            placeholderText: "192.168.1.10  /  home.example.com:47989"
            maximumLength: 260
            onAccepted: labelField.forceActiveFocus()
            KeyNavigation.down: labelField
        }

        Text {
            Layout.fillWidth: true
            text: control.editing ? qsTr("Default port: 47989. For IPv6 with a port, use [2001:db8::1]:47989.")
                                  : qsTr("Choose a preferred address. If it is unavailable, Moonlight will try the others.")
            color: Theme.textDim
            font.family: Theme.fontSans
            font.pointSize: Theme.fontBody
            wrapMode: Text.Wrap
        }

        HardTextField {
            id: labelField
            visible: control.editing
            Layout.fillWidth: true
            placeholderText: qsTr("Label (optional)")
            maximumLength: 48
            onAccepted: control.applyEdit()
            KeyNavigation.up: endpoint
            KeyNavigation.down: saveButton
        }

        Text {
            Layout.fillWidth: true
            visible: text.length > 0
            text: control.errorMessage
            color: Theme.danger
            font.pointSize: Theme.fontBody
            wrapMode: Text.Wrap
        }

        GridLayout {
            id: actions
            readonly property bool stacked: !control.editing && control.availableWidth <
                addButton.implicitWidth + cancelButton.implicitWidth + saveButton.implicitWidth + 3 * columnSpacing
            columns: stacked ? 2 : 4
            Layout.fillWidth: true
            Layout.topMargin: control.compact ? 0 : Theme.spaceSm
            columnSpacing: Theme.spaceSm
            rowSpacing: Theme.spaceSm
            HardButton {
                id: addButton
                Layout.columnSpan: actions.stacked ? 2 : 1
                Layout.fillWidth: actions.stacked
                visible: !control.editing
                text: qsTr("Add address")
                onClicked: control.edit(-1)
                KeyNavigation.up: routes
                KeyNavigation.down: actions.stacked ? cancelButton : null
                KeyNavigation.right: cancelButton
                Keys.onReturnPressed: clicked()
            }
            Item { Layout.fillWidth: true; visible: !actions.stacked }
            HardButton {
                id: cancelButton
                Layout.fillWidth: actions.stacked
                text: qsTr("Cancel")
                onClicked: control.editing ? control.backToList(routes.currentIndex) : control.reject()
                KeyNavigation.up: control.editing ? labelField : actions.stacked ? addButton : routes
                KeyNavigation.right: saveButton
                Keys.onReturnPressed: clicked()
            }
            HardButton {
                id: saveButton
                Layout.fillWidth: actions.stacked
                primary: true
                text: control.editing ? qsTr("Done") : qsTr("Save")
                enabled: control.editing ? endpoint.text.trim().length > 0 : control.addresses.length > 1
                onClicked: control.editing ? control.applyEdit() : control.save()
                KeyNavigation.up: control.editing ? labelField : actions.stacked ? addButton : routes
                KeyNavigation.left: cancelButton
                Keys.onReturnPressed: clicked()
            }
        }
    }
}
