import QtQuick
import QtQuick.Controls as C
import QtQuick.Layouts
import org.kde.kirigami as K

FocusScope {
    id: page
    property string title
    property string name
    property string subtitle
    property string iconName
    property var sections: []
    signal back()
    property string copied: ""
    function retreat() {
        copied = ""
        back()
    }
    onVisibleChanged: if (visible) {
        scroll.contentItem.contentY = 0
        backButton.forceActiveFocus(Qt.OtherFocusReason)
    }
    Keys.onEscapePressed: retreat()
    Keys.onBackPressed: retreat()
    Timer {
        id: feedback
        interval: 1300
        onTriggered: page.copied = ""
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12
        RowLayout {
            spacing: 8
            C.ToolButton {
                id: backButton
                objectName: "backButton"
                contentItem: K.Icon { source: Qt.resolvedUrl("back.svg"); isMask: true; implicitWidth: 20; implicitHeight: 20 }
                Accessible.name: "Back"
                C.ToolTip.visible: hovered
                C.ToolTip.text: "Back"
                onClicked: page.retreat()
            }
            K.Heading {
                text: page.title
                level: 2
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
        C.ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: scroll.availableWidth
                spacing: 16
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    Rectangle {
                        implicitWidth: 42
                        implicitHeight: 42
                        radius: 14
                        color: Qt.alpha(K.Theme.highlightColor, 0.16)
                        K.Icon {
                            anchors.centerIn: parent
                            width: 24
                            height: 24
                            source: Qt.resolvedUrl((page.iconName || "wired") + ".svg")
                            isMask: true
                            color: K.Theme.highlightColor
                        }
                    }
                    ColumnLayout {
                        spacing: 3
                        Layout.fillWidth: true
                        C.Label {
                            text: page.name
                            textFormat: Text.PlainText
                            font.bold: true
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        C.Label {
                            text: page.subtitle
                            textFormat: Text.PlainText
                            opacity: 0.76
                            visible: !!text
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                    }
                }
                Repeater {
                    model: page.sections
                    ColumnLayout {
                        id: group
                        required property var modelData
                        readonly property var fields: modelData.rows.filter(r => r[1] !== undefined && r[1] !== null && String(r[1]).length)
                        visible: fields.length > 0
                        Layout.fillWidth: true
                        spacing: 6
                        C.Label {
                            text: group.modelData.title
                            font.bold: true
                            opacity: 0.8
                            Layout.leftMargin: 6
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            radius: 14
                            color: Qt.alpha(K.Theme.textColor, 0.055)
                            border.color: Qt.alpha(K.Theme.textColor, 0.075)
                            implicitHeight: fieldsColumn.implicitHeight + 8
                            ColumnLayout {
                                id: fieldsColumn
                                anchors.fill: parent
                                anchors.margins: 4
                                spacing: 0
                                Repeater {
                                    model: group.fields
                                    C.ItemDelegate {
                                        id: field
                                        objectName: "field-" + modelData[0]
                                        required property var modelData
                                        required property int index
                                        Layout.fillWidth: true
                                        hoverEnabled: true
                                        padding: 10
                                        Accessible.name: modelData[0] + " " + modelData[1]
                                        Accessible.description: "Copy value"
                                        C.ToolTip.visible: hovered && !feedback.running
                                        C.ToolTip.text: "Copy " + modelData[0]
                                        C.ToolTip.delay: 600
                                        onClicked: {
                                            value.selectAll()
                                            value.copy()
                                            value.deselect()
                                            page.copied = modelData[0] + " copied"
                                            feedback.restart()
                                        }
                                        background: Rectangle {
                                            radius: 10
                                            color: Qt.alpha(K.Theme.highlightColor,field.down ? 0.24 : field.hovered || field.activeFocus ? 0.12 : 0)
                                            Rectangle {
                                                visible: field.index > 0
                                                x: 10
                                                width: parent.width - 20
                                                height: 1
                                                color: Qt.alpha(K.Theme.textColor,0.09)
                                            }
                                        }
                                        contentItem: GridLayout {
                                            columns: value.implicitWidth > field.availableWidth * 0.56 || field.availableWidth < 245 ? 1 : 2
                                            columnSpacing: 10
                                            rowSpacing: 3
                                            C.Label {
                                                Layout.maximumWidth: parent.columns === 2 ? field.availableWidth * 0.4 : field.availableWidth
                                                text: field.modelData[0]
                                                textFormat: Text.PlainText
                                                wrapMode: Text.Wrap
                                                opacity: 0.75
                                            }
                                            TextEdit {
                                                id: value
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: String(field.modelData[1])
                                                textFormat: TextEdit.PlainText
                                                readOnly: true
                                                enabled: false
                                                activeFocusOnPress: false
                                                activeFocusOnTab: false
                                                color: K.Theme.textColor
                                                font: K.Theme.defaultFont
                                                wrapMode: TextEdit.Wrap
                                                horizontalAlignment: parent.columns === 2 ? Text.AlignRight : Text.AlignLeft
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
        C.Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            font: K.Theme.smallFont
            opacity: 0.74
            text: page.copied || "Select a value to copy it"
            visible: page.sections.length > 0
        }
    }
}
