import QtQuick
import QtQuick.Controls as C
import QtQuick.Layouts
import org.kde.kirigami as K

FocusScope {
    id: root
    required property var radio
    property var selected: null
    readonly property var rows: radio.state.devices || []
    readonly property bool ready: !!radio.state.ready
    function back() {
        selected = null
        if (list.currentItem) list.currentItem.forceActiveFocus(Qt.OtherFocusReason)
        else scan.forceActiveFocus()
    }
    onRowsChanged: if (selected) selected = rows.find(row=>row.address === selected.address) || null
    onReadyChanged: if (!ready) selected = null
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12
        visible: !root.selected
        RowLayout {
            K.Heading { text: "Bluetooth"; level: 2; Layout.fillWidth: true }
            C.Button {
                id: scan
                text: root.radio.busy ? "Checking…" : root.ready ? "Scan" : "Retry"
                icon.name: "view-refresh"
                enabled: !root.radio.busy
                onClicked: root.radio.refresh(true)
            }
        }
        C.Label {
            visible: root.rows.length > 0
            text: "Nearby devices (" + root.rows.length + ")"
            font.bold: true
            opacity: 0.76
        }
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            ColumnLayout {
                visible: !root.rows.length
                anchors.centerIn: parent
                width: parent.width - 20
                spacing: 12
                K.Icon {
                    source: Qt.resolvedUrl("bluetooth.svg")
                    isMask: true
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 44
                    implicitHeight: 44
                }
                C.Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: root.radio.busy ? "Looking for devices…" : root.radio.state.message || "Checking the adapter…"
                }
            }
            ListView {
                id: list
                objectName: "deviceList"
                anchors.fill: parent
                clip: true
                model: root.rows
                spacing: 4
                C.ScrollBar.vertical: C.ScrollBar {}
                delegate: C.ItemDelegate {
                    id: device
                    required property var modelData
                    required property int index
                    width: list.width - 10
                    height: Math.max(58, contentItem.implicitHeight + 16)
                    hoverEnabled: true
                    activeFocusOnTab: true
                    highlighted: ListView.isCurrentItem && list.activeFocus
                    Accessible.name: (modelData.name || "Unnamed device") + " " + modelData.address
                    Accessible.description: "View Bluetooth device details"
                    onClicked: {
                        list.currentIndex = index
                        root.selected = modelData
                    }
                    Keys.onReturnPressed: click()
                    Keys.onEnterPressed: click()
                    background: Rectangle {
                        radius: 13
                        color: device.hovered || device.highlighted || device.down ? Qt.alpha(K.Theme.highlightColor, device.down ? 0.24 : 0.15) : Qt.alpha(K.Theme.textColor,0.05)
                        Behavior on color { ColorAnimation { duration: K.Units.shortDuration } }
                    }
                    contentItem: RowLayout {
                        spacing: 10
                        K.Icon { source: Qt.resolvedUrl((device.modelData.icon || "bluetooth") + ".svg"); isMask: true; implicitWidth: 22; implicitHeight: 22 }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            C.Label {
                                Layout.fillWidth: true
                                text: device.modelData.name || device.modelData.kind || "Unnamed device"
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                            }
                            C.Label {
                                text: device.modelData.address
                                font: K.Theme.smallFont
                                opacity: 0.7
                            }
                        }
                        K.Icon { source: Qt.resolvedUrl("next.svg"); isMask: true; implicitWidth: 16; implicitHeight: 16; opacity: 0.7 }
                    }
                }
            }
        }
        C.Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            opacity: 0.74
            font: K.Theme.smallFont
            text: root.rows.length ? "Select a device for details." : "Make your device discoverable, then scan."
            visible: root.ready && !root.radio.busy
        }
    }
    DetailPage {
        anchors.fill: parent
        visible: !!root.selected
        title: "Device details"
        name: root.selected?.name || "Unnamed device"
        subtitle: "Found in the last scan"
        iconName: root.selected?.icon || "bluetooth"
        sections: [{title: "Bluetooth",rows: [
            ["Device type",root.selected?.kind || "Unspecified"],
            ["Address",root.selected?.address],
            ["Discovery","Classic Bluetooth"],["Adapter",root.selected?.adapter],["Last seen",root.selected?.seen]
        ]}]
        onBack: root.back()
    }
}
