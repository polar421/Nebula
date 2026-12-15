import QtQuick

Item {
    id: meter
    property real value: 0
    property int segments: 22
    property real barHeight: 6
    implicitHeight: barHeight

    Row {
        anchors.fill: parent
        spacing: 2
        Repeater {
            model: meter.segments
            Rectangle {
                width: (meter.width - (meter.segments - 1) * 2) / meter.segments
                height: meter.height
                radius: 2
                readonly property real threshold: (index + 1) / meter.segments
                color: meter.value >= threshold
                       ? (threshold > 0.86 ? Theme.danger : threshold > 0.68 ? Theme.warning : Theme.success)
                       : Theme.surfaceHi
                Behavior on color { ColorAnimation { duration: 90 } }
            }
        }
    }
}
