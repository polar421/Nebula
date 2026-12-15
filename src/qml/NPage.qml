import QtQuick
import QtQuick.Controls

Flickable {
    id: page
    property string title: ""
    property string subtitle: ""
    default property alias content: column.data

    clip: true
    boundsBehavior: Flickable.StopAtBounds
    contentWidth: width
    contentHeight: column.height + 56
    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

    Column {
        id: column
        x: Math.max(24, (page.width - width) / 2)
        y: 24
        width: Math.min(page.width - 48, 1260)
        spacing: 16

        Column {
            width: parent.width
            spacing: 4
            Text {
                text: page.title
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: 24
                font.weight: Font.DemiBold
            }
            Text {
                text: page.subtitle
                color: Theme.textDim
                font.family: Theme.fontFamily
                font.pixelSize: 12
                width: parent.width
                wrapMode: Text.WordWrap
            }
            Item { width: 1; height: 4 }
        }
    }
}
