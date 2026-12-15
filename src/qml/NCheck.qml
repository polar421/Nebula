import QtQuick

Rectangle {
    id: check
    property bool checked: false
    property bool interactive: true
    signal toggled(bool value)

    width: 20
    height: 20
    radius: 6
    color: checked ? Theme.accent : "transparent"
    border.width: checked ? 0 : 1
    border.color: Theme.borderStrong
    opacity: interactive ? 1 : 0.4

    NIcon {
        anchors.centerIn: parent
        name: "check"
        size: 13
        visible: check.checked
        opacity: 1
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        enabled: check.interactive
        onClicked: check.toggled(!check.checked)
    }
}
