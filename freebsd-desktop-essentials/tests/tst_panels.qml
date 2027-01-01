import QtQuick
import QtTest
import org.freebsd.essentials 1.0 as UI
import org.freebsd.aquanet 1.0

Item {
    width: 350; height: 480
    TextEdit { id: clipboardProbe; visible: false }
    Panel { id: wifi; anchors.fill: parent }
    UI.BluetoothPanel {
        id: bt
        anchors.fill: parent
        visible: false
        radio: QtObject {
            property bool busy: false
            property var state: ({ready:true,devices:[
              {address:"02:11:22:33:44:55",name:"Studio",kind:"Audio / video",icon:"audio"},
              {address:"02:11:22:33:44:66",name:"Studio"}]})
        }
    }
    TestCase {
        name: "Panels"
        when: windowShown
        function test_wifi() {
            wifi.visible=true
            bt.visible=false
            tryVerify(()=>wifi.wifi.name==="wlan0")
            let button=findChild(wifi,"wifi-info")
            mouseClick(button)
            tryCompare(wifi,"detailId","wlan0")
            let info=findChild(wifi,"field-Interface")
            verify(info.visible)
            mouseClick(info)
            clipboardProbe.paste()
            tryCompare(clipboardProbe,"text","wlan0")
            keyClick(Qt.Key_Escape)
            tryCompare(wifi,"detailId","")
            mouseClick(button)
            mouseClick(findChild(wifi,"backButton"))
            tryCompare(wifi,"detailId","")
        }
        function test_bluetooth() {
            wifi.visible=false
            bt.visible=true
            let list=findChild(bt,"deviceList")
            tryVerify(()=>list.itemAtIndex(1)!==null)
            mouseClick(list.itemAtIndex(1))
            tryVerify(()=>bt.selected?.address==="02:11:22:33:44:66")
            keyClick(Qt.Key_Escape)
            tryCompare(bt,"selected",null)
            list.itemAtIndex(0).forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryVerify(()=>bt.selected?.kind==="Audio / video")
            mouseClick(findChild(bt,"backButton"))
            tryCompare(bt,"selected",null)
        }
    }
}
