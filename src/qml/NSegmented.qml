import QtQuick

Rectangle {
    id: segmented
    property var model: []
    property int currentIndex: 0
    property bool stretch: false
    signal activated(int index)

    implicitWidth: row.implicitWidth + 8
    implicitHeight: 38
    radius: Theme.radiusSm
    color: Theme.surfaceAlt
    border.width: 1
    border.color: Theme.border

    Row {
        id: row
        anchors.fill: parent
        anchors.margins: 4
        spacing: 2

        Repeater {
            model: segmented.model
            Rectangle {
                width: segmented.stretch
                       ? (row.width - (segmented.model.length - 1) * 2) / segmented.model.length
                       : Math.max(64, label.implicitWidth + 24)
                height: row.height
                radius: 6
                readonly property bool selected: index === segmented.currentIndex
                color: selected ? Theme.surfaceHi : "transparent"
                border.width: selected ? 1 : 0
                border.color: Theme.borderStrong

                Text {
                    id: label
                    anchors.centerIn: parent
                    text: modelData
                    color: parent.selected ? Theme.text : Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                    font.weight: parent.selected ? Font.DemiBold : Font.Normal
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: segmented.activated(index)
                }
            }
        }
    }
}
