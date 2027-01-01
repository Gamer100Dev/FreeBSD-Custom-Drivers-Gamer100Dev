import QtQuick
import org.freebsd.essentials 1.0 as UI
import QtQuick.Controls as C
import QtQuick.Layouts
import org.kde.kirigami as K
import org.freebsd.aquanet 1.0

FocusScope {
    id: root
    implicitWidth: 370
    implicitHeight: 540
    NetworkClient {
        id: net
    }
    readonly property var devices: net.state.devices || []
    readonly property var adapters: devices.filter(d => d.wifi)
    property int adapter: 0
    readonly property var wifi: adapters[adapter] || adapters[0] || ({})
    readonly property var rows: wifi.networks || []
    Timer {
        id: cooldown
        interval: 20000
    }
    Timer {
        interval: 250
        running: root.visible && !!root.wifi.managed
        onTriggered: {
            if (!cooldown.running && !net.busy && root.visible) {
                cooldown.start()
                root.send("scan")
            }
        }
    }
    property string detailId: ""
    property bool overview: false
    property Item origin
    readonly property var current: devices.find(d => d.name === detailId) || ({})
    function showInfo(dev, item) {
        origin = item
        detailId = dev.name
    }
    function closeInfo() {
        detailId = ""
        if (origin && origin.visible) origin.forceActiveFocus(Qt.OtherFocusReason)
    }
    function fields(d) {
        if (!d.name) return []
        const ip = d.addresses || []
        const ap = (d.networks || []).find(r => r.bssid === d.bssid)
        const result = []
        if (d.wifi && d.link) result.push({title:"Wi-Fi link",rows:[
            ["Signal", d.RSSI ? d.RSSI + " dBm" : ""],
            ["Frequency", d.freq ? d.freq + " MHz" : ""],
            ["Channel", ap?.channel || ""],
            ["Security", d.key_mgmt],
            ["Access point", d.bssid]
        ]})
        result.push({title:"IP configuration",rows:[
            ["IPv4 method", d.dhcp ? "DHCP" : ""],
            ...ip.filter(a => !a.includes(":")).map(a=>["IPv4 address",a]),
            ["Gateway", d.gateway],
            ...ip.filter(a => a.includes(":")).map(a=>["IPv6 address",a])
        ]})
        result.push({title:"System DNS",rows:(net.state.dns || []).map((a,i)=>["Server " + (i+1),a])})
        result.push({title:"Hardware",rows:[
            ["Interface",d.name],
            ["MAC address",d.mac],
            ["Link speed",d.link && d.mbps ? d.mbps + " Mbps" : ""]
        ]})
        return result
    }
    property var selected: ({})
    function send(op, data = {}, key = "") {
        net.request(wifi.name, op, data, key);
    }
    function edit(row) {
        selected = row;
        hiddenName.text = row.ssid || "";
        password.clear();
        remember.checked = false;
        security.currentIndex = Math.max(0, security.model.indexOf(row.security || "PSK"));
        editor.open();
    }
    function signalIcon(db) {
        return db > -55 ? "wifi4" : db > -67 ? "wifi3" : db > -78 ? "wifi2" : "wifi1";
    }
    component Glyph: K.Icon {
        property string symbol
        source: Qt.resolvedUrl("assets/" + symbol + ".svg")
        isMask: true
        implicitWidth: 21
        implicitHeight: 21
    }
    component Card: Rectangle {
        Layout.fillWidth: true
        radius: 16
        color: Qt.tint(K.Theme.backgroundColor, Qt.alpha(K.Theme.textColor, 0.045))
        border.color: Qt.alpha(K.Theme.textColor, 0.07)
        implicitHeight: content.implicitHeight + 10
        default property alias items: content.data
        ColumnLayout {
            id: content
            anchors.fill: parent
            anchors.margins: 5
            spacing: 0
        }
    }
    component Entry: C.ItemDelegate {
        id: entry
        property string symbol
        property string note: ""
        property string endIcon: ""
        Layout.fillWidth: true
        implicitHeight: note ? 54 : 41
        hoverEnabled: true
        Accessible.name: text + " " + note
        background: Rectangle {
            radius: 12
            color: Qt.alpha(K.Theme.highlightColor, entry.down ? 0.3 : entry.hovered || entry.activeFocus || entry.highlighted ? 0.16 : 0)
            Behavior on color {
                ColorAnimation {
                    duration: K.Units.shortDuration
                }
            }
        }
        contentItem: RowLayout {
            spacing: 12
            Glyph {
                symbol: entry.symbol
                color: entry.highlighted ? K.Theme.highlightColor : K.Theme.textColor
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                C.Label {
                    text: entry.text
                    textFormat: Text.PlainText
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
                C.Label {
                    visible: !!entry.note
                    text: entry.note
                    textFormat: Text.PlainText
                    opacity: 0.72
                    font: K.Theme.smallFont
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
            }
            Glyph {
                visible: !!entry.endIcon
                symbol: entry.endIcon || "info"
                opacity: 0.75
            }
        }
    }
    component Group: ColumnLayout {
        id: group
        property string title
        property var list
        visible: list.length > 0
        Layout.fillWidth: true
        C.Label {
            text: group.title
            font.bold: true
            opacity: 0.75
            Layout.leftMargin: 7
        }
        Card {
            Repeater {
                model: group.list
                Entry {
                    required property var modelData
                    text: modelData.ssid
                    symbol: modelData.signal === -120 ? "hidden" : root.signalIcon(modelData.signal)
                    endIcon: modelData.security === "Open" ? "" : "lock"
                    onClicked: root.edit(modelData)
                }
            }
        }
    }
    C.ScrollView {
        id: scroll
        visible: !root.detailId && !root.overview
        clip: true
        anchors.fill: parent
        anchors.margins: 15
        contentWidth: availableWidth
        ColumnLayout {
            width: scroll.availableWidth
            spacing: 13
            RowLayout {
                K.Heading {
                    text: "Wi-Fi"
                    level: 2
                    Layout.fillWidth: true
                }
                C.ToolButton {
                    enabled: wifi.managed === true && !net.busy
                    Accessible.name: "Scan for networks"
                    contentItem: Glyph {
                        symbol: "refresh"
                    }
                    onClicked: send("scan")
                }
                C.Switch {
                    Accessible.name: "Wi-Fi association"
                    checked: wifi.wpa_state !== "DISCONNECTED" && !!wifi.managed
                    enabled: wifi.managed === true && !net.busy
                    onClicked: send(checked ? "reconnect" : "disconnect")
                    C.ToolTip.visible: hovered
                    C.ToolTip.text: "Connect or disconnect without disabling the radio"
                }
            }
            C.ComboBox {
                visible: adapters.length > 1
                model: adapters.map(d => d.name)
                onActivated: root.adapter = currentIndex
            }
            C.Label {
                visible: !!text
                text: net.message || (!wifi.name ? "No wireless adapter" : !wifi.managed ? "Supplicant unavailable" : "")
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Card {
                visible: !!wifi.name
                Entry {
                    objectName: "wifi-info"
                    text: wifi.ssid || wifi.name || ""
                    symbol: wifi.link ? signalIcon(Number(wifi.RSSI || -90)) : "off"
                    highlighted: !!wifi.link
                    note: wifi.link ? (wifi.gateway ? "Connected" : "Limited connectivity") : (wifi.wpa_state || "Disconnected")
                    endIcon: "info"
                    onClicked: root.showInfo(wifi, this)
                }
            }
            Group {
                title: "Known networks"
                list: rows.filter(r => r.id !== undefined && r.ssid !== wifi.ssid)
            }
            Group {
                title: "Other networks (" + list.length + ")"
                list: rows.filter(r => r.id === undefined && r.ssid !== wifi.ssid)
            }
            Repeater {
                model: devices.filter(d => !d.wifi)
                Entry {
                    required property var modelData
                    symbol: modelData.vpn ? "vpn" : "ethernet"
                    text: (modelData.vpn ? "Tunnel  " : "Ethernet  ") + modelData.name
                    note: modelData.link ? "Connected" : "Disconnected"
                    endIcon: "info"
                    onClicked: root.showInfo(modelData, this)
                }
            }
            Card {
                Entry {
                    symbol: "hidden"
                    text: "Join other network…"
                    enabled: !!wifi.managed
                    onClicked: root.edit({})
                }
                Entry {
                    symbol: "settings"
                    text: "Network settings"
                    id: settingsButton
                    endIcon: "info"
                    onClicked: root.overview = true
                }
            }
        }
    }
    ColumnLayout {
        id: overviewPage
        anchors.fill: parent
        anchors.margins: 14
        visible: root.overview && !root.detailId
        spacing: 12
        function close() {
            root.overview = false
            settingsButton.forceActiveFocus()
        }
        Keys.onEscapePressed: close()
        onVisibleChanged: if (visible) overviewBack.forceActiveFocus()
        RowLayout {
            C.ToolButton {
                id: overviewBack
                contentItem: K.Icon { source: Qt.resolvedUrl("../essentials/back.svg"); isMask: true; implicitWidth: 20; implicitHeight: 20 }
                Accessible.name: "Back"
                onClicked: overviewPage.close()
            }
            K.Heading { text: "Network settings"; level: 2; Layout.fillWidth: true }
        }
        C.ScrollView {
            id: settingsScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: settingsScroll.availableWidth
                spacing: 10
                C.Label { text: "Interfaces"; font.bold: true }
                Card {
                    Repeater {
                        model: root.devices
                        Entry {
                            required property var modelData
                            text: modelData.ssid || modelData.name
                            note: modelData.name + (modelData.link ? " · Connected" : " · Disconnected")
                            symbol: modelData.wifi ? "wifi4" : modelData.vpn ? "vpn" : "ethernet"
                            endIcon: "info"
                            onClicked: root.showInfo(modelData,this)
                        }
                    }
                }
                C.Label { text: "Recent activity"; font.bold: true; Layout.topMargin: 8 }
                C.Label { text: "No events this session"; opacity: 0.7; visible: !net.state.history?.length }
                Repeater {
                    model: net.state.history || []
                    RowLayout {
                        required property string modelData
                        Layout.fillWidth: true
                        C.Label { text: modelData.slice(0,8); opacity: 0.7; font: K.Theme.smallFont }
                        C.Label { text: modelData.slice(9); textFormat: Text.PlainText; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    }
                }
            }
        }
    }
    UI.DetailPage {
        anchors.fill: parent
        visible: !!root.detailId
        title: "Connection details"
        name: current.ssid || current.name || root.detailId
        iconName: current.wifi ? "wireless" : current.vpn ? "vpn" : "wired"
        subtitle: !current.name ? "Interface removed" : !current.link ? "Disconnected" : current.gateway ? "Connected" : "Limited connectivity"
        sections: root.fields(current)
        onBack: root.closeInfo()
    }
    C.Dialog {
        id: editor
        anchors.centerIn: parent
        width: Math.min(root.width - 18, 345)
        modal: true
        title: selected.id !== undefined ? "Known network" : "Join network"
        onClosed: password.clear()
        property bool known: selected.id !== undefined
        property bool supported: !selected.security || security.model.includes(selected.security)
        contentItem: ColumnLayout {
            C.TextField {
                id: hiddenName
                placeholderText: "Network name"
                readOnly: !!selected.ssid
                Layout.fillWidth: true
            }
            C.Label {
                text: selected.frequency ? selected.frequency + " MHz · Channel " + selected.channel + " · " + selected.signal + " dBm" : ""
                visible: !!text
            }
            C.ComboBox {
                id: security
                model: ["PSK", "SAE", "Open"]
                visible: !editor.known && editor.supported
                enabled: !selected.security
            }
            C.TextField {
                id: password
                visible: security.currentText !== "Open" && !editor.known && editor.supported
                echoMode: TextInput.Password
                placeholderText: "Passphrase"
                Layout.fillWidth: true
            }
            C.CheckBox {
                id: remember
                visible: password.visible
                text: "Save password in KWallet"
            }
            RowLayout {
                visible: password.visible || (editor.known && !!selected.security && selected.security !== "Open")
                C.Button {
                    visible: !editor.known
                    text: "Use KWallet"
                    onClicked: {
                        net.walletRequest(wifi.name, {
                            ssid: hiddenName.text,
                            security: security.currentText
                        }, "", "use");
                        editor.close();
                    }
                }
                C.Button {
                    text: "Erase password"
                    onClicked: {
                        net.walletRequest(wifi.name, {
                            ssid: hiddenName.text,
                            security: security.currentText
                        }, "", "erase");
                        editor.close();
                    }
                }
            }
            C.Label {
                text: editor.supported || editor.known ? "Changes last for this supplicant session." : "Unsupported authentication"
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            RowLayout {
                visible: editor.known
                C.SpinBox {
                    id: priority
                    to: 999
                }
                C.Button {
                    text: "Set priority"
                    onClicked: {
                        send("priority", {
                            id: selected.id,
                            priority: priority.value
                        });
                        editor.close();
                    }
                }
            }
            RowLayout {
                C.Button {
                    visible: editor.known
                    text: "Forget"
                    onClicked: {
                        send("forget", selected);
                        editor.close();
                    }
                }
                Item {
                    Layout.fillWidth: true
                }
                C.Button {
                    text: "Cancel"
                    onClicked: editor.close()
                }
                C.Button {
                    text: "Join"
                    enabled: !net.busy && (editor.known || (editor.supported && hiddenName.length > 0))
                    onClicked: {
                        if (editor.known)
                            send("select", selected);
                        else if (remember.checked && password.visible)
                            net.walletRequest(wifi.name, {
                                ssid: hiddenName.text,
                                security: security.currentText
                            }, password.text, "remember");
                        else
                            send("join", {
                                ssid: hiddenName.text,
                                security: security.currentText
                            }, password.text);
                        editor.close();
                    }
                }
            }
        }
    }
}
