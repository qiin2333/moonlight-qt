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
    width: Math.min(620, Overlay.overlay.width - 88)
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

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
        routes.forceActiveFocus()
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

    onOpened: routes.forceActiveFocus()
    onClosed: addresses = []

    contentItem: ColumnLayout {
        spacing: Theme.spaceMd

        Text {
            Layout.fillWidth: true
            text: control.editing ? qsTr("IP address or hostname") : control.promptText
            textFormat: Text.PlainText
            color: Theme.text
            font.family: Theme.fontSans
            font.pointSize: Theme.fontRowTitle
            font.bold: true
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
            readonly property real listSpace: Overlay.overlay.height - 300
                                              - (control.showSeparateConnection ? 32 : 0)
            Layout.preferredHeight: 60 * Math.max(2, Math.min(count, 5, Math.floor(listSpace / 60)))
            model: control.addresses
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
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
                    currentItem.editButton.forceActiveFocus()
            }

            delegate: Rectangle {
                id: row
                property alias editButton: editButton
                readonly property bool selected: control.preferred === modelData.endpoint
                width: routes.width - 10
                height: 60
                color: selected ? Theme.accentSoft : (choose.hovered ? Theme.surface2 : Theme.surface)
                border.color: ListView.isCurrentItem && routes.activeFocus ? Theme.accent : Theme.line

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spaceMd
                    anchors.rightMargin: Theme.spaceSm
                    spacing: Theme.spaceSm
                    AbstractButton {
                        id: choose
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        activeFocusOnTab: false
                        Accessible.name: modelData.display
                        Accessible.role: Accessible.RadioButton
                        Accessible.checked: row.selected
                        onClicked: {
                            routes.currentIndex = index
                            control.preferred = modelData.endpoint
                            routes.forceActiveFocus()
                        }
                        contentItem: RowLayout {
                            spacing: Theme.spaceMd
                            Rectangle {
                                implicitWidth: 16
                                implicitHeight: 16
                                radius: 8
                                color: "transparent"
                                border.color: row.selected ? Theme.accent : Theme.textFaint
                                border.width: row.selected ? 5 : 1
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.display
                                    textFormat: Text.PlainText
                                    elide: Text.ElideMiddle
                                    font.family: Theme.fontMono
                                    font.pointSize: Theme.fontBody
                                    color: row.selected ? Theme.accentStrong : Theme.text
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: control.addressDescription(modelData)
                                    color: Theme.textDim
                                    elide: Text.ElideRight
                                    font.family: Theme.fontSans
                                    font.pointSize: Theme.fontCaption
                                }
                            }
                        }
                    }
                    HardButton {
                        id: editButton
                        visible: !!modelData.isManual
                        text: qsTr("Edit")
                        Layout.preferredWidth: Math.max(62, contentItem.implicitWidth + leftPadding + rightPadding)
                        onClicked: control.edit(index)
                        KeyNavigation.left: routes
                        KeyNavigation.right: removeButton
                        Keys.onReturnPressed: clicked()
                    }
                    HardButton {
                        id: removeButton
                        visible: !!modelData.isManual
                        enabled: control.addresses.length > 2 || !!modelData.isDiscovered
                        text: qsTr("Remove")
                        palette.buttonText: Theme.danger
                        Layout.preferredWidth: Math.max(72, contentItem.implicitWidth + leftPadding + rightPadding)
                        onClicked: control.remove(index)
                        KeyNavigation.left: editButton
                        Keys.onReturnPressed: clicked()
                    }
                }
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

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm
            HardButton {
                id: addButton
                visible: !control.editing
                text: qsTr("Add address")
                onClicked: control.edit(-1)
                KeyNavigation.up: routes
                KeyNavigation.right: cancelButton
                Keys.onReturnPressed: clicked()
            }
            Item { Layout.fillWidth: true }
            HardButton {
                id: cancelButton
                text: qsTr("Cancel")
                onClicked: control.editing ? control.backToList(routes.currentIndex) : control.reject()
                KeyNavigation.up: control.editing ? labelField : routes
                KeyNavigation.right: saveButton
                Keys.onReturnPressed: clicked()
            }
            HardButton {
                id: saveButton
                primary: true
                text: control.editing ? qsTr("Done") : qsTr("Save")
                enabled: control.editing ? endpoint.text.trim().length > 0 : control.addresses.length > 1
                onClicked: control.editing ? control.applyEdit() : control.save()
                KeyNavigation.up: control.editing ? labelField : routes
                KeyNavigation.left: cancelButton
                Keys.onReturnPressed: clicked()
            }
        }
    }
}
