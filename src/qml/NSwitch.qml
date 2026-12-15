import QtQuick

Item {
    id: toggle
    property bool checked: false
    property bool interactive: true
    signal toggled(bool value)

    implicitWidth: 42
    implicitHeight: 24
    opacity: interactive ? 1 : 0.45

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: toggle.checked ? Theme.accent : Theme.surfaceHi
        border.width: 1
        border.color: toggle.checked ? Theme.accent : Theme.borderStrong
        Behavior on color { ColorAnimation { duration: Theme.animFast } }
    }

    Rectangle {
        width: 18
        height: 18
        radius: 9
        y: 3
        x: toggle.checked ? parent.width - width - 3 : 3
        color: toggle.checked ? "white" : Theme.textDim
        Behavior on x { NumberAnimation { duration: Theme.animFast; easing.type: Easing.OutCubic } }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        enabled: toggle.interactive
        onClicked: toggle.toggled(!toggle.checked)
    }
}
