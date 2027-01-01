import QtQuick
import QtQuick.Controls as C
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import org.kde.kirigami as K
import org.freebsd.aquanet 1.0

PlasmoidItem {
    id: tray
    NetworkClient {
        id: net
    }
    readonly property var devices: net.state.devices || []
    readonly property var device: devices.find(d => d.link && d.gateway) || devices.find(d => d.wifi) || devices[0] || ({})
    readonly property string connectionStatus: !device.name ? "No interface" : !device.up && !device.link ? "Disabled" : device.link ? (device.gateway ? "Connected" : "Limited") : /ASSOCIATING|HANDSHAKE|SCANNING/.test(device.wpa_state) ? "Connecting" : (net.state.history || [""])[0]?.endsWith("Authentication failed") ? "Authentication failed" : "Disconnected"
    Plasmoid.icon: !device.name ? "network-offline" : !device.wifi ? "network-wired" : connectionStatus === "Limited" ? "network-wireless-limited" : connectionStatus === "Connecting" ? "network-wireless-acquiring" : connectionStatus === "Authentication failed" ? "dialog-error" : !device.link ? "network-wireless-off" : "network-wireless-signal-" + (device.RSSI > -55 ? "excellent" : device.RSSI > -68 ? "good" : device.RSSI > -78 ? "ok" : "weak")
    toolTipMainText: device.ssid || device.name || "AquaNet"
    toolTipSubText: connectionStatus
    compactRepresentation: C.ToolButton {
        Accessible.name: tray.toolTipMainText + " " + tray.connectionStatus
        icon.name: Plasmoid.icon
        onClicked: tray.expanded = !tray.expanded
    }
    fullRepresentation: Panel {
        Layout.preferredWidth: 370
        Layout.preferredHeight: 540
        Keys.onEscapePressed: tray.expanded = false
    }
}
