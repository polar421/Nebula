import QtQuick

Rectangle {
    id: card
    property string title: ""
    property string subtitle: ""
    property string icon: ""
    property bool flat: false

    default property alias content: body.data

    color: flat ? "transparent" : Theme.surface
    radius: Theme.radius
    border.width: flat ? 0 : 1
    border.color: Theme.border
    implicitHeight: layout.implicitHeight

    Column {
        id: layout
        width: parent.width
        spacing: 14
        topPadding: card.flat ? 0 : Theme.pad
        bottomPadding: card.flat ? 0 : Theme.pad
        leftPadding: card.flat ? 0 : Theme.pad
        rightPadding: card.flat ? 0 : Theme.pad

        Row {
            visible: card.title !== "" || card.subtitle !== ""
            spacing: 10
            width: parent.width - layout.leftPadding - layout.rightPadding
            height: Math.max(headerColumn.implicitHeight, 20)

            NIcon {
                visible: card.icon !== ""
                name: card.icon
                size: 18
                anchors.verticalCenter: parent.verticalCenter
                opacity: 0.9
            }

            Column {
                id: headerColumn
                width: parent.width - 30
                spacing: 2
                Text {
                    text: card.title
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.titleSize
                    font.weight: Font.DemiBold
                    visible: text !== ""
                }
                Text {
                    text: card.subtitle
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.smallFontSize
                    visible: text !== ""
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }
        }

        Column {
            id: body
            width: parent.width - layout.leftPadding - layout.rightPadding
            spacing: 14
        }
    }
}
