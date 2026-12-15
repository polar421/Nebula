import QtQuick
import QtQuick.Window

Window {
    id: window
    width: 1480
    height: 940
    minimumWidth: 1180
    minimumHeight: 720
    visible: true
    color: Theme.bg
    title: "Nebula"
    onClosing: App.saveNow()

    Row {
        anchors.fill: parent

        Sidebar {
            id: side
            width: 226
            height: parent.height
        }

        Column {
            width: parent.width - side.width
            height: parent.height

            TopBar {
                width: parent.width
                height: 68
            }

            Item {
                id: contentHost
                width: parent.width
                height: parent.height - 68 - 34

                Loader {
                    anchors.fill: parent
                    sourceComponent: {
                        switch (Nav.page) {
                        case 0: return homePage
                        case 1: return streamingPage
                        case 2: return audioPage
                        case 3: return videoPage
                        case 4: return sourcesPage
                        case 5: return vrPage
                        case 6: return performancePage
                        case 7: return profilesPage
                        case 8: return libraryPage
                        default: return settingsPage
                        }
                    }
                }
            }

            StatusBar {
                width: parent.width
                height: 34
            }
        }
    }

    Component { id: homePage; Home {} }
    Component { id: streamingPage; Streaming {} }
    Component { id: audioPage; Audio {} }
    Component { id: videoPage; Video {} }
    Component { id: sourcesPage; Sources {} }
    Component { id: vrPage; Vr {} }
    Component { id: performancePage; Performance {} }
    Component { id: profilesPage; Profiles {} }
    Component { id: libraryPage; Library {} }
    Component { id: settingsPage; Settings {} }

    Rectangle {
        id: toast
        property bool shown: App.message !== ""
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 52
        width: Math.min(760, toastRow.implicitWidth + 64)
        height: 42
        radius: 11
        color: App.messageKind === "error" ? "#3A1720"
             : App.messageKind === "success" ? "#123B2F"
             : Theme.surfaceHi
        border.width: 1
        border.color: App.messageKind === "error" ? "#6A2A33"
                    : App.messageKind === "success" ? "#1F6A51"
                    : Theme.borderStrong
        opacity: shown ? 1 : 0
        visible: opacity > 0.01
        Behavior on opacity { NumberAnimation { duration: Theme.anim } }

        Row {
            id: toastRow
            anchors.centerIn: parent
            spacing: 12
            NIcon {
                name: App.messageKind === "error" ? "warning"
                    : App.messageKind === "success" ? "check" : "spark"
                size: 15
                opacity: 1
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: App.message
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: 12
                anchors.verticalCenter: parent.verticalCenter
                elide: Text.ElideRight
                width: Math.min(implicitWidth, 620)
            }
            NIcon {
                name: "close"
                size: 13
                opacity: 0.6
                anchors.verticalCenter: parent.verticalCenter
                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -6
                    cursorShape: Qt.PointingHandCursor
                    onClicked: App.dismissMessage()
                }
            }
        }
    }

    Rectangle {
        id: approvalOverlay
        visible: App.approvalId !== ""
        anchors.fill: parent
        z: 100
        color: "#99000000"

        MouseArea {
            anchors.fill: parent
            // Modal: clicks outside the card must not reach the settings page.
            hoverEnabled: true
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(580, parent.width - 64)
            height: approvalColumn.implicitHeight + 48
            radius: Theme.radius
            color: Theme.surface
            border.width: 1
            border.color: Theme.borderStrong

            Column {
                id: approvalColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 24
                spacing: 14

                Text {
                    text: "User approval required"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 17
                    font.weight: Font.DemiBold
                }
                Text {
                    width: parent.width
                    text: App.approvalDetail
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }
                Row {
                    anchors.right: parent.right
                    spacing: 10
                    NButton {
                        text: "Deny"
                        variant: "ghost"
                        onClicked: App.resolveApproval(App.approvalId, false)
                    }
                    NButton {
                        text: "Approve"
                        variant: "primary"
                        onClicked: App.resolveApproval(App.approvalId, true)
                    }
                }
            }
        }
    }
}
