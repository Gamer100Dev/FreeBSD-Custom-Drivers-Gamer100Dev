import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as C
import org.kde.kirigami as K
import org.kde.plasma.plasmoid
import org.freebsd.essentials 1.0 as UI
import org.freebsd.aquablue 1.0

PlasmoidItem {
    id: tray
    BluetoothRadio { id: adapter }
    Plasmoid.icon: adapter.state.ready ? "bluetooth-active" : "bluetooth-disabled"
    toolTipMainText: "Bluetooth"
    toolTipSubText: adapter.busy ? "Checking Bluetooth…" : adapter.state.message || ""
    onExpandedChanged: if (expanded && !adapter.state.devices?.length) adapter.refresh(false)
    compactRepresentation: C.ToolButton {
        Accessible.name: "Bluetooth"
        contentItem: K.Icon {
            source: Qt.resolvedUrl("bluetooth.svg")
            isMask: true
            opacity: adapter.state.ready ? 1 : 0.72
        }
        onClicked: tray.expanded = !tray.expanded
    }
    fullRepresentation: UI.BluetoothPanel {
        radio: adapter
        Layout.preferredWidth: 370
        Layout.preferredHeight: 440
        Keys.onEscapePressed: if (selected) back(); else tray.expanded = false
    }
}
