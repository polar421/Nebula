import QtQuick
import Nebula

Item {
    id: root

    readonly property int cardWidth: Math.max(240, Math.min(360, (content.width - 40) / 3))
    readonly property bool recording: App.recording
    readonly property bool streaming: App.streaming
    readonly property bool streamReconnecting: App.streamReconnecting
    readonly property var vr: App.vrStatusMap ? App.vrStatusMap : ({})
    readonly property var vrCapture: App.vrCaptureInfo ? App.vrCaptureInfo : ({})
    readonly property bool vrAvailable: App.vrMode || App.vrActive
    readonly property string vrHeadset: vr.headset_connected
                                        ? (vr.headset_name || "Headset connected")
                                        : "No headset"
    readonly property string vrRuntimeText: vr.runtime_name ? vr.runtime_name : "No runtime"
    readonly property string vrGame: vr.application && vr.application.name
                                      ? vr.application.name : "No VR game"
    readonly property string vrSource: vr.selected_source && vr.selected_source.label
                                       ? vr.selected_source.label : "No VR source"

    function toggleStream() {
        if (root.streaming || root.streamReconnecting)
            App.stopStreaming()
        else
            App.toggleStreaming()
    }

    opacity: OverlayApi.open ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }

    Shortcut {
        sequence: "Escape"
        context: Qt.ApplicationShortcut
        onActivated: App.hideOverlay()
    }

    Rectangle {
        anchors.fill: parent
        color: "#000000"
        opacity: App.overlayDimOpacity / 100.0
    }

    // A soft vertical gradient keeps the top and bottom readable without a
    // second full-screen effect.
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#66000000" }
            GradientStop { position: 0.45; color: "#00000000" }
            GradientStop { position: 1.0; color: "#55000000" }
        }
    }

    // Block every click outside the controls from reaching the application below.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        onWheel: function(wheel) { wheel.accepted = true }
    }

    // Keep the existing layout, but shrink it as one piece on small logical
    // screens. Fractional scaling can make a 1600x900 output only 800x450 in
    // Qt coordinates, and the fixed card sizes would otherwise be clipped.
    Item {
        id: ui
        anchors.fill: parent
        readonly property real fit: Math.min(1, width / 1280, height / 720)
        scale: fit * (App.overlayScale / 100.0)
        transformOrigin: Item.Center

    Item {
        id: top
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.topMargin: 32
        anchors.leftMargin: 40
        anchors.rightMargin: 40
        height: 52

        Row {
            spacing: 12
            anchors.verticalCenter: parent.verticalCenter

            Image {
                source: "qrc:/icons/nebula.svg"
                width: 32
                height: 32
                smooth: true
            }
            Column {
                spacing: 1
                anchors.verticalCenter: parent.verticalCenter
                Text {
                    text: "NEBULA"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 17
                    font.weight: Font.Bold
                    font.letterSpacing: 2.4
                }
                Text {
                    text: "GAMING OVERLAY"
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 9
                    font.letterSpacing: 1.6
                }
            }
        }

        Row {
            visible: App.overlayShowProfileSelector
            anchors.right: parent.right
            anchors.rightMargin: 58
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8
            Text {
                text: "Profile"
                color: Theme.textDim
                font.family: Theme.fontFamily
                font.pixelSize: 11
                anchors.verticalCenter: parent.verticalCenter
            }
            NPicker {
                width: 190
                compact: true
                placeholder: "Custom setup"
                options: App.unifiedProfiles.map(function(p) { return p.name })
                values: App.unifiedProfiles.map(function(p) { return p.id })
                value: App.activeProfileId
                onChosen: function(index) {
                    var list = App.unifiedProfiles
                    if (index >= 0 && index < list.length)
                        App.applyUnifiedProfile(list[index].id)
                }
            }
        }

        Rectangle {
            width: 42
            height: 42
            radius: 21
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            color: closeHover.hovered ? "#2A303C" : "#CC171B24"
            border.width: 1
            border.color: Theme.borderStrong

            NIcon {
                name: "close"
                size: 17
                anchors.centerIn: parent
                opacity: 1
            }
            HoverHandler { id: closeHover }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: App.hideOverlay()
            }
        }
    }

    Item {
        id: content
        enabled: !OverlayApi.testMode
        anchors.centerIn: parent
        width: Math.min(parent.width - 190, 1180)
        height: 500
        anchors.verticalCenterOffset: 14

        Row {
            id: cards
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            spacing: 20

            // ---------------------------------------------------- instant replay
            Rectangle {
                visible: App.overlayShowReplay
                width: root.cardWidth
                height: 356
                radius: 20
                color: hoverReplay.hovered ? "#1A1F2A" : "#E6141821"
                border.width: 1
                border.color: Theme.border
                Behavior on color { ColorAnimation { duration: 120 } }

                Column {
                    anchors.centerIn: parent
                    width: parent.width - 36
                    spacing: 12

                    Item {
                        width: 96
                        height: 96
                        anchors.horizontalCenter: parent.horizontalCenter

                        Rectangle {
                            anchors.fill: parent
                            radius: 48
                            color: "transparent"
                            border.width: 3
                            border.color: "#394052"
                        }
                        Rectangle {
                            width: 58
                            height: 58
                            radius: 29
                            anchors.centerIn: parent
                            color: "#232A37"
                            border.width: 1
                            border.color: Theme.borderStrong
                        }
                        NIcon {
                            name: "clock"
                            size: 30
                            anchors.centerIn: parent
                            opacity: 0.55
                        }
                    }

                    Text {
                        text: "Instant Replay"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: 22
                        font.weight: Font.DemiBold
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        text: App.replayAvailable ? App.replayStatusText : "Unavailable"
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        text: "The replay buffer is not implemented yet."
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        width: parent.width
                    }
                    Item { width: 1; height: 4 }
                    NButton {
                        text: "Replay unavailable"
                        width: parent.width
                        enabled: false
                        variant: "ghost"
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                }
                HoverHandler { id: hoverReplay }
            }

            // ----------------------------------------------------------- record
            Rectangle {
                visible: App.overlayShowRecording
                width: root.cardWidth
                height: 356
                radius: 20
                color: root.recording ? "#241A1E" : (hoverRecord.hovered ? "#1A1F2A" : "#E6141821")
                border.width: 1
                border.color: root.recording ? "#6A2A33" : Theme.border
                Behavior on color { ColorAnimation { duration: 120 } }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: App.toggleRecording()
                }

                Column {
                    anchors.centerIn: parent
                    width: parent.width - 36
                    spacing: 10

                    Item {
                        width: 96
                        height: 96
                        anchors.horizontalCenter: parent.horizontalCenter

                        Rectangle {
                            anchors.fill: parent
                            radius: 48
                            color: "transparent"
                            border.width: 3
                            border.color: root.recording ? Theme.danger : Theme.text
                        }
                        Rectangle {
                            width: 58
                            height: 58
                            radius: 29
                            anchors.centerIn: parent
                            color: root.recording ? Theme.danger : Theme.text
                        }
                        Rectangle {
                            visible: root.recording
                            width: 10
                            height: 10
                            radius: 5
                            color: "white"
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.margins: 2
                        }
                    }

                    Text {
                        text: "Record"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: 22
                        font.weight: Font.DemiBold
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        text: root.recording ? "Recording in progress" : "Not recording"
                        color: root.recording ? Theme.danger : Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        font.weight: root.recording ? Font.DemiBold : Font.Normal
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        visible: root.recording
                        text: App.recordingTime + "  ·  " + App.recordingBitrate
                        color: Theme.textDim
                        font.family: Theme.monoFamily
                        font.pixelSize: 12
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        visible: !root.recording && App.recordingError.length > 0
                        text: App.recordingError
                        color: Theme.warning
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignHCenter
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        width: parent.width
                    }
                    Item { width: 1; height: 4 }
                    NButton {
                        width: parent.width
                        text: root.recording ? "Stop recording" : "Start recording"
                        variant: root.recording ? "danger" : "primary"
                        anchors.horizontalCenter: parent.horizontalCenter
                        onClicked: App.toggleRecording()
                    }
                }
                HoverHandler { id: hoverRecord }
            }

            // -------------------------------------------------------- livestream
            Rectangle {
                visible: App.overlayShowStreaming
                width: root.cardWidth
                height: 356
                radius: 20
                color: root.streaming ? "#16261F" : (root.streamReconnecting ? "#221D12" : (hoverStream.hovered ? "#1A1F2A" : "#E6141821"))
                border.width: 1
                border.color: root.streaming ? "#1F6A51" : (root.streamReconnecting ? "#5A4A1A" : Theme.border)
                Behavior on color { ColorAnimation { duration: 120 } }

                Rectangle {
                    visible: root.streaming || root.streamReconnecting
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.margins: 14
                    width: liveBadge.implicitWidth + 18
                    height: 22
                    radius: 11
                    color: root.streaming ? "#1F6A51" : "#5A4A1A"
                    Row {
                        id: liveBadge
                        anchors.centerIn: parent
                        spacing: 6
                        Rectangle {
                            width: 6
                            height: 6
                            radius: 3
                            color: root.streaming ? Theme.success : Theme.warning
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            text: root.streaming ? "LIVE" : "RECONNECTING"
                            color: root.streaming ? Theme.success : Theme.warning
                            font.family: Theme.fontFamily
                            font.pixelSize: 9
                            font.weight: Font.DemiBold
                            font.letterSpacing: 1.2
                        }
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.toggleStream()
                }

                Column {
                    anchors.centerIn: parent
                    width: parent.width - 36
                    spacing: 8

                    Item {
                        width: 90
                        height: 90
                        anchors.horizontalCenter: parent.horizontalCenter

                        Rectangle {
                            anchors.fill: parent
                            radius: 45
                            color: "transparent"
                            border.width: 3
                            border.color: root.streaming ? Theme.success : (root.streamReconnecting ? Theme.warning : Theme.text)
                        }
                        NIcon {
                            name: "stream"
                            size: 44
                            opacity: 0.95
                            anchors.centerIn: parent
                        }
                    }

                    Text {
                        text: "Livestream"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: 22
                        font.weight: Font.DemiBold
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        text: root.streaming ? App.streamState
                              : (root.streamReconnecting ? "Reconnecting " + App.streamReconnectAttempt + "/" + App.streamReconnectMax
                              : (App.streamError.length > 0 ? "Connection error" : "Not streaming"))
                        color: root.streaming ? Theme.success : (root.streamReconnecting || App.streamError.length > 0 ? Theme.warning : Theme.textFaint)
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        font.weight: root.streaming || root.streamReconnecting ? Font.DemiBold : Font.Normal
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        visible: root.streaming || root.streamReconnecting || App.streamError.length > 0
                        text: App.streamDestinationName
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                    }
                    Text {
                        visible: root.streaming
                        text: App.streamTime + "  ·  " + App.streamBitrate
                        color: Theme.textDim
                        font.family: Theme.monoFamily
                        font.pixelSize: 12
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        visible: root.streaming && App.streamEncoder.length > 0
                        text: App.streamEncoder + "  ·  " + Math.round(App.streamStability) + "% stable"
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        visible: App.streamError.length > 0 && !root.streaming
                        text: App.streamError
                        color: Theme.warning
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignHCenter
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        width: parent.width
                    }
                    Item { width: 1; height: 2 }
                    NButton {
                        width: parent.width
                        text: root.streaming ? "Stop streaming" : (root.streamReconnecting ? "Cancel reconnect" : "Start streaming")
                        variant: root.streaming || root.streamReconnecting ? "danger" : "soft"
                        anchors.horizontalCenter: parent.horizontalCenter
                        onClicked: root.toggleStream()
                    }
                }
                HoverHandler { id: hoverStream }
            }
        }

        Rectangle {
            id: vrStrip
            visible: App.overlayShowVr
            anchors.top: cards.bottom
            anchors.topMargin: 10
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width, 960)
            height: 44
            radius: 12
            color: "#CC141922"
            border.width: 1
            border.color: vrAvailable ? Theme.borderStrong : Theme.border

            Row {
                anchors.centerIn: parent
                spacing: 10
                Rectangle {
                    width: 7
                    height: 7
                    radius: 4
                    color: vr.headset_connected ? Theme.success
                           : (vrAvailable ? Theme.cyan : Theme.textFaint)
                }
                Text {
                    text: "VR"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                }
                Text {
                    text: root.vrHeadset + "  ·  " + root.vrRuntimeText + "  ·  " + root.vrGame
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    elide: Text.ElideRight
                    width: Math.min(implicitWidth, 320)
                }
                Text {
                    text: "Source: " + root.vrSource
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    elide: Text.ElideRight
                    width: Math.min(implicitWidth, 160)
                }
                NBadge {
                    text: App.recording ? "Recording" : (App.previewActive ? "Capture on" : "Idle")
                    tint: App.recording ? Theme.danger : (App.previewActive ? Theme.cyan : Theme.textFaint)
                    dot: App.recording || App.previewActive
                }
                NBadge {
                    text: root.streaming ? "Live" : "Stream off"
                    tint: root.streaming ? Theme.success : Theme.textFaint
                    dot: root.streaming
                }
                NBadge {
                    visible: !App.overlayHideFromCapture
                    text: "Overlay visible to capture"
                    tint: Theme.warning
                }
                NButton {
                    text: App.recording ? "Stop VR recording" : "Start VR recording"
                    icon: "record"
                    small: true
                    variant: App.recording ? "danger" : "primary"
                    enabled: root.vrAvailable || App.recording
                    onClicked: {
                        if (App.recording)
                            App.stopVrRecording()
                        else
                            App.startVrRecording()
                    }
                }
                NButton {
                    text: root.streaming || root.streamReconnecting ? "Stop VR stream" : "Start VR stream"
                    icon: "stream"
                    small: true
                    variant: root.streaming || root.streamReconnecting ? "danger" : "soft"
                    enabled: root.vrAvailable || root.streaming || root.streamReconnecting
                    onClicked: {
                        if (root.streaming || root.streamReconnecting)
                            App.stopVrStreaming()
                        else
                            App.startVrStreaming()
                    }
                }
                NButton {
                    text: "VR settings"
                    icon: "settings"
                    small: true
                    variant: "ghost"
                    onClicked: {
                        Nav.page = 5
                        App.hideOverlay()
                        App.raiseMainWindow()
                    }
                }
            }
        }

        Row {
            id: bothActions
            anchors.top: vrStrip.bottom
            anchors.topMargin: 10
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 10
            NButton {
                text: "Start both"
                icon: "stream"
                small: true
                variant: "primary"
                onClicked: App.startRecordingAndStreaming()
            }
            NButton {
                text: "Stop recording only"
                icon: "record"
                small: true
                variant: "danger"
                enabled: root.recording
                opacity: enabled ? 1 : 0.45
                onClicked: App.stopRecording()
            }
            NButton {
                text: "Stop streaming only"
                icon: "stop"
                small: true
                variant: "danger"
                enabled: root.streaming || root.streamReconnecting
                opacity: enabled ? 1 : 0.45
                onClicked: App.stopStreaming()
            }
        }

        Text {
            anchors.top: bothActions.bottom
            anchors.topMargin: 10
            anchors.horizontalCenter: parent.horizontalCenter
            text: OverlayApi.testMode
                  ? "Test overlay. Recording and streaming are disabled. Escape or X closes it."
                  : "Recording and streaming are independent. Escape closes the overlay."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
        }
    }

    Column {
        id: toolbar
        enabled: !OverlayApi.testMode
        anchors.right: parent.right
        anchors.rightMargin: 38
        anchors.verticalCenter: parent.verticalCenter
        spacing: 18

        Repeater {
            model: [
                { icon: "library", label: "Recordings" },
                { icon: "camera", label: "Screenshot" },
                { icon: "settings", label: "Settings" }
            ]

            Item {
                visible: index === 1 ? App.overlayShowScreenshot : App.overlayShowQuickActions
                width: 72
                height: 74

                Rectangle {
                    width: 52
                    height: 52
                    radius: 26
                    anchors.horizontalCenter: parent.horizontalCenter
                    color: toolHover.hovered ? "#2A303C" : "#CC171B24"
                    border.width: 1
                    border.color: toolHover.hovered ? Theme.borderStrong : Theme.border

                    NIcon {
                        name: modelData.icon
                        size: 23
                        opacity: 0.9
                        anchors.centerIn: parent
                    }
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    text: modelData.label
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 9
                }
                HoverHandler { id: toolHover }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (index === 0) {
                            Nav.page = 8
                            App.hideOverlay()
                            App.raiseMainWindow()
                        } else if (index === 1) {
                            App.takeScreenshot()
                        } else {
                            Nav.page = 9
                            App.hideOverlay()
                            App.raiseMainWindow()
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        visible: App.overlayShowPerformance
        anchors.right: parent.right
        anchors.rightMargin: 38
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 30
        width: perfRow.implicitWidth + 24
        height: 30
        radius: 9
        color: "#CC141922"
        border.width: 1
        border.color: Theme.border
        Row {
            id: perfRow
            anchors.centerIn: parent
            spacing: 10
            Text {
                text: "CPU " + Math.round(App.monitor.cpuPercent) + "%"
                color: Theme.textDim
                font.family: Theme.monoFamily
                font.pixelSize: 10
            }
            Text {
                text: "RAM " + Math.round(App.monitor.memoryPercent) + "%"
                color: Theme.textDim
                font.family: Theme.monoFamily
                font.pixelSize: 10
            }
            Text {
                text: App.monitor.gpuAvailable ? "GPU " + App.monitor.gpuPercent + "%" : "GPU --"
                color: Theme.textDim
                font.family: Theme.monoFamily
                font.pixelSize: 10
            }
            Text {
                text: root.recording ? "REC " + App.recordingFps + " fps" : (App.previewActive ? "CAP " + Math.round(App.captureFps) + " fps" : "IDLE")
                color: root.recording ? "#FFB7BF" : Theme.textFaint
                font.family: Theme.monoFamily
                font.pixelSize: 10
            }
        }
    }

    Rectangle {
        visible: App.message !== ""
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 28
        width: Math.min(parent.width - 160, toastText.implicitWidth + 42)
        height: 38
        radius: 10
        color: App.messageKind === "error" ? "#3A1720" : "#1B2130"
        border.width: 1
        border.color: App.messageKind === "error" ? "#6A2A33" : Theme.borderStrong

        Text {
            id: toastText
            anchors.centerIn: parent
            text: App.message
            color: App.messageKind === "error" ? "#FFC9CF" : Theme.text
            font.family: Theme.fontFamily
            font.pixelSize: 12
            elide: Text.ElideRight
            width: Math.min(implicitWidth, parent.width - 30)
        }
    }
    }

    // The banner stays outside the scaled foreground so it cannot overlap the
    // cards when the layout shrinks for fractional scaling or small outputs.
    Rectangle {
        id: testBanner
        visible: OverlayApi.testMode && OverlayApi.open
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: 18
        height: 44
        width: testRow.implicitWidth + 30
        radius: 22
        color: "#F01B2130"
        border.width: 1
        border.color: Theme.accent

        Row {
            id: testRow
            anchors.centerIn: parent
            spacing: 12

            Rectangle {
                width: 9
                height: 9
                radius: 5
                color: Theme.accent
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: "TEST OVERLAY · no recording or streaming"
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: 12
                font.weight: Font.DemiBold
                anchors.verticalCenter: parent.verticalCenter
            }
            NButton {
                text: "Close"
                small: true
                variant: "soft"
                anchors.verticalCenter: parent.verticalCenter
                onClicked: App.hideOverlay()
            }
        }
    }
}
