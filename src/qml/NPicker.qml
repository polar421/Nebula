import QtQuick
import QtQuick.Controls

// A compact list button. It never owns the selection: the caller supplies the
// current value and handles `chosen`, so property bindings stay intact.
Item {
    id: picker
    property var options: []
    property var values: []      // optional; defaults to options
    property string value: ""
    property string placeholder: "Select"
    property bool compact: false
    property int fieldWidth: 200
    signal chosen(int index)

    implicitHeight: compact ? 34 : 40
    implicitWidth: fieldWidth

    function labelFor(v) {
        var vals = values.length > 0 ? values : options
        for (var i = 0; i < vals.length; ++i)
            if (String(vals[i]) === String(v)) return String(options[i])
        return ""
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.radiusSm
        color: Theme.surfaceAlt
        border.width: 1
        border.color: pickerMouse.containsMouse ? Theme.borderStrong : Theme.border

        Text {
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.right: arrow.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            text: picker.labelFor(picker.value) !== "" ? picker.labelFor(picker.value) : picker.placeholder
            color: picker.labelFor(picker.value) !== "" ? Theme.text : Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 13
            elide: Text.ElideRight
        }

        NIcon {
            id: arrow
            name: "chevron-down"
            size: 15
            opacity: 0.55
            anchors.right: parent.right
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
        }

        MouseArea {
            id: pickerMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: popup.open()
        }
    }

    Popup {
        id: popup
        y: picker.height + 4
        width: picker.width
        padding: 5
        implicitHeight: Math.min(list.contentHeight + 10, 320)
        background: Rectangle {
            color: Theme.surfaceAlt
            radius: Theme.radiusSm
            border.width: 1
            border.color: Theme.borderStrong
        }
        contentItem: ListView {
            id: list
            clip: true
            model: picker.options
            implicitHeight: contentHeight
            delegate: ItemDelegate {
                width: popup.width - 10
                height: 34
                padding: 0
                leftPadding: 10
                contentItem: Text {
                    text: modelData
                    color: highlighted ? Theme.text : Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 13
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
                background: Rectangle {
                    color: highlighted ? Theme.surfaceHi : "transparent"
                    radius: 6
                }
                onClicked: {
                    popup.close()
                    picker.chosen(index)
                }
            }
        }
    }
}
