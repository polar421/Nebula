import QtQuick

Item {
    id: row
    property string label: ""
    property string description: ""
    default property alias content: holder.data

    width: parent ? parent.width : 0
    implicitHeight: Math.max(labels.height, holder.height)

    Row {
        width: parent.width
        spacing: 16

        Column {
            id: labels
            width: Math.max(120, parent.width - holder.width - 16)
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2
            Text {
                text: row.label
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: 13
                font.weight: Font.Medium
                width: parent.width
                elide: Text.ElideRight
            }
            Text {
                text: row.description
                visible: text !== ""
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                width: parent.width
            }
        }

        Row {
            id: holder
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8
        }
    }
}
