import QtQuick

Item {
    id: stat
    property string label: ""
    property string value: "--"
    property string hint: ""
    property color valueColor: Theme.text
    implicitHeight: column.implicitHeight
    implicitWidth: 100

    Column {
        id: column
        spacing: 3
        width: parent.width
        Text {
            text: stat.label.toUpperCase()
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 10
            font.letterSpacing: 0.8
            elide: Text.ElideRight
            width: parent.width
        }
        Text {
            text: stat.value
            color: stat.valueColor
            font.family: Theme.fontFamily
            font.pixelSize: 15
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            width: parent.width
        }
        Text {
            text: stat.hint
            visible: text !== ""
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 10
            elide: Text.ElideRight
            width: parent.width
        }
    }
}
