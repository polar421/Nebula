import QtQuick
import QtQuick.Controls

Slider {
    id: slider
    implicitHeight: 22
    from: 0
    to: 100
    property color fillColor: Theme.accent

    background: Rectangle {
        x: 0
        y: (slider.height - height) / 2
        width: slider.availableWidth
        height: 4
        radius: 2
        color: Theme.surfaceHi

        Rectangle {
            width: slider.visualPosition * parent.width
            height: parent.height
            radius: 2
            color: slider.fillColor
        }
    }

    handle: Rectangle {
        x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
        y: (slider.height - height) / 2
        width: 14
        height: 14
        radius: 7
        color: "white"
        border.width: 2
        border.color: slider.fillColor
    }
}
