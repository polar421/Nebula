import QtQuick

Rectangle {
    id: sidebar
    color: Theme.bgDeep
    border.width: 0

    Column {
        anchors.top: parent.top
        anchors.topMargin: 22
        anchors.left: parent.left
        anchors.leftMargin: 18
        anchors.right: parent.right
        anchors.rightMargin: 18
        spacing: 26

        Row {
            spacing: 10
            Image {
                source: "qrc:/icons/nebula.svg"
                width: 34
                height: 34
                smooth: true
            }
            Column {
                spacing: 0
                Text {
                    text: "NEBULA"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 17
                    font.weight: Font.Bold
                    font.letterSpacing: 2.4
                }
                Text {
                    text: "capture suite"
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    font.letterSpacing: 1.2
                }
            }
        }

        Column {
            width: parent.width
            spacing: 3

            Repeater {
                model: [
                    { icon: "home", title: "Home" },
                    { icon: "stream", title: "Streaming" },
                    { icon: "audio", title: "Audio" },
                    { icon: "video", title: "Recording" },
                    { icon: "sources", title: "Shared Sources" },
                    { icon: "vr", title: "VR" },
                    { icon: "gpu", title: "Performance" },
                    { icon: "spark", title: "Profiles" },
                    { icon: "library", title: "Recordings" },
                    { icon: "settings", title: "Settings" }
                ]

                Rectangle {
                    width: parent.width
                    height: 40
                    radius: 9
                    readonly property bool selected: Nav.page === index
                    color: selected ? Theme.surfaceHi : (navHover.hovered ? Theme.surface : "transparent")
                    Behavior on color { ColorAnimation { duration: Theme.animFast } }

                    Rectangle {
                        visible: parent.selected
                        width: 3
                        height: 18
                        radius: 2
                        color: Theme.accent
                        anchors.left: parent.left
                        anchors.leftMargin: -1
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    Row {
                        anchors.verticalCenter: parent.verticalCenter
                        x: 14
                        spacing: 12
                        NIcon {
                            name: modelData.icon
                            size: 18
                            opacity: parent.parent.selected ? 1 : 0.6
                        }
                        Text {
                            text: modelData.title
                            color: parent.parent.selected ? Theme.text : Theme.textDim
                            font.family: Theme.fontFamily
                            font.pixelSize: 13
                            font.weight: parent.parent.selected ? Font.DemiBold : Font.Normal
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    HoverHandler { id: navHover }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: Nav.page = index
                    }
                }
            }
        }
    }

    Column {
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 18
        anchors.left: parent.left
        anchors.leftMargin: 18
        anchors.right: parent.right
        anchors.rightMargin: 18
        spacing: 10

        Rectangle {
            width: parent.width
            height: 54
            radius: 10
            color: Theme.surface
            border.width: 1
            border.color: Theme.border

            Column {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 2
                Text {
                    text: "ENCODER"
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 9
                    font.letterSpacing: 1
                }
                Text {
                    text: App.engineSummary
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    elide: Text.ElideRight
                    width: parent.width
                }
            }
        }

        Text {
            text: "Nebula " + App.version + " · Linux"
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 10
        }
    }
}
