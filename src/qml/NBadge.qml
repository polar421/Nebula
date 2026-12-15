import QtQuick

Rectangle {
    id: badge
    property string text: ""
    property color tint: Theme.textDim
    property bool dot: false
    implicitWidth: row.implicitWidth + 18
    implicitHeight: 22
    radius: 11
    color: Qt.rgba(tint.r, tint.g, tint.b, 0.14)
    border.width: 1
    border.color: Qt.rgba(tint.r, tint.g, tint.b, 0.3)

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 6
        Rectangle {
            visible: badge.dot
            width: 6
            height: 6
            radius: 3
            color: badge.tint
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            text: badge.text
            color: badge.tint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            font.weight: Font.Medium
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
