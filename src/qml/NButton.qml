import QtQuick

Rectangle {
    id: button
    property string text: ""
    property string icon: ""
    property string variant: "soft" // primary, soft, ghost, danger, success
    property bool small: false
    property bool active: false
    signal clicked()

    implicitWidth: contentRow.implicitWidth + (small ? 22 : 32)
    implicitHeight: small ? 30 : 40
    radius: Theme.radiusSm
    opacity: enabled ? 1 : 0.45
    border.width: 1
    border.color: {
        if (variant === "primary") return Qt.darker(Theme.accent, 1.1)
        if (variant === "danger") return "#6A2A33"
        if (variant === "ghost") return "transparent"
        return Theme.border
    }
    color: {
        if (variant === "primary") return hover.hovered ? Theme.accentHi : Theme.accent
        if (variant === "danger") return hover.hovered ? "#5A1F28" : Theme.dangerSoft
        if (variant === "success") return hover.hovered ? "#164F3C" : "#123B2F"
        if (variant === "ghost") return hover.hovered ? Theme.surfaceHi : "transparent"
        return hover.hovered ? Theme.surfaceHi : Theme.surfaceAlt
    }

    Behavior on color { ColorAnimation { duration: Theme.animFast } }

    Row {
        id: contentRow
        anchors.centerIn: parent
        spacing: 8
        NIcon {
            visible: button.icon !== ""
            name: button.icon
            size: button.small ? 14 : 16
            anchors.verticalCenter: parent.verticalCenter
            opacity: variant === "primary" || variant === "danger" ? 1 : 0.8
        }
        Text {
            text: button.text
            color: {
                if (variant === "primary") return "white"
                if (variant === "danger") return "#FFB7BF"
                if (variant === "success") return "#9DF5D3"
                return Theme.text
            }
            font.family: Theme.fontFamily
            font.pixelSize: button.small ? 12 : 13
            font.weight: Font.Medium
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        enabled: button.enabled
        onClicked: button.clicked()
        onPressed: button.scale = 0.98
        onReleased: button.scale = 1.0
        onCanceled: button.scale = 1.0
    }
    Behavior on scale { NumberAnimation { duration: 90 } }
}
