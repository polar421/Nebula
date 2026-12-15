import QtQuick

NPage {
    title: "Home"
    subtitle: "Record your desktop, a game window or the VR mirror with NVENC — small files, low overhead."

    // Recovery banner
    Rectangle {
        visible: App.recoveryCount > 0
        width: parent.width
        height: 58
        radius: Theme.radiusSm
        color: "#2A2413"
        border.width: 1
        border.color: "#5C4A18"

        Row {
            anchors.fill: parent
            anchors.leftMargin: 16
            anchors.rightMargin: 12
            spacing: 12
            NIcon { name: "warning"; size: 17; opacity: 0.95; anchors.verticalCenter: parent.verticalCenter }
            Column {
                width: parent.width - 200
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                Text {
                    text: App.recoveryCount + " interrupted recording" + (App.recoveryCount === 1 ? "" : "s") + " found"
                    color: "#F7DFA1"
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                }
                Text {
                    text: "The app or the computer stopped unexpectedly. Nebula can repair the MKV files."
                    color: "#C7B27A"
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                }
            }
            NButton {
                text: "Repair now"
                variant: "soft"
                small: true
                anchors.verticalCenter: parent.verticalCenter
                onClicked: App.recoverAll()
            }
        }
    }

    Row {
        width: parent.width
        spacing: 16

        Column {
            width: parent.width - 356 - 16
            spacing: 16

            // -------------------------------------------------------- preview
            Rectangle {
                width: parent.width
                height: width * 9 / 16
                radius: Theme.radius
                color: Theme.bgDeep
                border.width: 1
                border.color: Theme.border
                clip: true

                Image {
                    id: preview
                    anchors.fill: parent
                    anchors.margins: 1
                    source: App.previewSource
                    cache: false
                    asynchronous: false
                    fillMode: Image.PreserveAspectFit
                    visible: App.previewActive && status === Image.Ready
                }

                Column {
                    visible: !preview.visible
                    anchors.centerIn: parent
                    spacing: 12
                    NIcon {
                        name: "monitor"
                        size: 42
                        opacity: 0.35
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        text: App.busy ? "Waiting for the screen sharing dialog…"
                                       : "No capture source yet"
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Text {
                        text: "Pick a screen or window. KDE Plasma asks for permission once."
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    Row {
                        spacing: 10
                        anchors.horizontalCenter: parent.horizontalCenter
                        NButton {
                            text: "Choose screen"
                            icon: "monitor"
                            variant: "primary"
                            onClicked: App.chooseCaptureSource(0)
                        }
                        NButton {
                            text: "Test pattern"
                            icon: "spark"
                            onClicked: App.useTestPattern()
                        }
                    }
                }

                // top overlay
                Row {
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.margins: 14
                    spacing: 8
                    NBadge {
                        visible: App.previewActive
                        text: App.captureLabel
                        tint: Theme.cyan
                        dot: true
                    }
                    NBadge {
                        visible: App.previewActive && App.captureDetail !== ""
                        text: App.captureDetail
                        tint: Theme.textDim
                    }
                }

                // bottom overlay
                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 64
                    gradient: Gradient {
                        GradientStop { position: 0.0; color: "transparent" }
                        GradientStop { position: 1.0; color: "#CC06080C" }
                    }
                }

                Item {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.margins: 14
                    height: 40

                    Rectangle {
                        visible: App.recording
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        width: recRow.implicitWidth + 22
                        height: 34
                        radius: 17
                        color: "#3A1720"
                        border.width: 1
                        border.color: "#6A2A33"
                        Row {
                            id: recRow
                            anchors.centerIn: parent
                            spacing: 8
                            Rectangle {
                                width: 8; height: 8; radius: 4
                                color: Theme.danger
                                anchors.verticalCenter: parent.verticalCenter
                                SequentialAnimation on opacity {
                                    running: App.recording
                                    loops: Animation.Infinite
                                    NumberAnimation { to: 0.3; duration: 650 }
                                    NumberAnimation { to: 1; duration: 650 }
                                }
                            }
                            Text {
                                text: App.recordingTime
                                color: "#FFC9CF"
                                font.family: Theme.fontFamily
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                    }

                    Row {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 10
                        NButton {
                            visible: !App.recording && App.previewActive
                            text: "Stop preview"
                            icon: "close"
                            variant: "ghost"
                            small: true
                            onClicked: App.stopPreview()
                        }
                        NButton {
                            text: App.recording ? "Stop recording" : "Start recording"
                            icon: App.recording ? "stop" : "record"
                            variant: App.recording ? "danger" : "primary"
                            onClicked: App.toggleRecording()
                        }
                    }
                }
            }

            // ---------------------------------------------------------- stats
            NCard {
                width: parent.width
                title: "Live session"
                Row {
                    width: parent.width
                    spacing: 10
                    NStat { width: (parent.width - 50) / 6; label: "Duration"; value: App.recording ? App.recordingTime : App.streamTime }
                    NStat { width: (parent.width - 50) / 6; label: "File size"; value: App.recordingSize }
                    NStat { width: (parent.width - 50) / 6; label: "Bitrate"; value: App.recordingBitrate; valueColor: Theme.cyan }
                    NStat { width: (parent.width - 50) / 6; label: "Encoder fps"; value: App.recordingFps }
                    NStat {
                        width: parent.width / 6
                        label: "Dropped"
                        value: App.recording ? App.recordingDropped : App.streamDropped
                        valueColor: (App.recording ? App.recordingDropped : App.streamDropped) > 0 ? Theme.warning : Theme.text
                    }
                    NStat { width: (parent.width - 50) / 6; label: "Encoder"; value: App.recording ? App.recordingEncoder : App.streaming ? App.streamEncoder : "--" }
                }
            }

            // --------------------------------------------------------- recent
            NCard {
                width: parent.width
                title: "Recent recordings"
                subtitle: App.recordingsDir

                Repeater {
                    model: Math.min(3, App.recordings.fileCount)
                    delegate: Row {
                        width: parent.width
                        height: 44
                        spacing: 12
                        property var item: App.recordings.get(index)

                        Rectangle {
                            width: 64
                            height: 36
                            radius: 6
                            color: Theme.surfaceHi
                            clip: true
                            Image {
                                anchors.fill: parent
                                source: parent.parent.item ? parent.parent.item.thumbnail : ""
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true
                                opacity: 0.9
                            }
                        }
                        Column {
                            width: parent.width - 240
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 1
                            Text {
                                text: parent.parent.item ? parent.parent.item.name : ""
                                color: Theme.text
                                font.family: Theme.fontFamily
                                font.pixelSize: 12
                                elide: Text.ElideMiddle
                                width: parent.width
                            }
                            Text {
                                text: parent.parent.item
                                      ? parent.parent.item.durationText + " · " + parent.parent.item.sizeText + " · " + parent.parent.item.resolution
                                      : ""
                                color: Theme.textFaint
                                font.family: Theme.fontFamily
                                font.pixelSize: 10
                                width: parent.width
                                elide: Text.ElideRight
                            }
                        }
                        Item { width: 1; height: 1 }
                        NButton {
                            text: "Open"
                            small: true
                            variant: "ghost"
                            anchors.verticalCenter: parent.verticalCenter
                            onClicked: App.openRecording(index)
                        }
                    }
                }

                Row {
                    visible: App.recordings.fileCount === 0
                    spacing: 10
                    NIcon { name: "library"; size: 20; opacity: 0.4; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        text: "Nothing recorded yet."
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                Row {
                    spacing: 10
                    NButton {
                        text: "Open library"
                        icon: "library"
                        small: true
                        onClicked: Nav.page = 8
                    }
                    NButton {
                        text: "Open folder"
                        icon: "folder"
                        small: true
                        variant: "ghost"
                        onClicked: App.openRecordingsFolder()
                    }
                }
            }
        }

        // ------------------------------------------------------ right column
        Column {
            width: 356
            spacing: 16

            NCard {
                width: parent.width
                title: "Recording"
                icon: "record"
                subtitle: App.recordingProfileLabel

                Row {
                    width: parent.width
                    spacing: 10
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "Resolution"
                        value: (App.vrActive && App.vr.enabled) ? App.vrVideo.resolutionLabel : App.recordingVideo.resolutionLabel
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "Frame rate"
                        value: ((App.vrActive && App.vr.enabled) ? App.vrVideo.fps : App.recordingVideo.fps) + " FPS"
                    }
                }
                Row {
                    width: parent.width
                    spacing: 10
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "Mode"
                        value: App.recordingVideo.modeLabel
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "≈ per hour"
                        value: App.recordingVideo.estimateText
                        valueColor: Theme.cyan
                    }
                }
                Rectangle { width: parent.width; height: 1; color: Theme.border }
                Text {
                    text: App.recordingVideo.estimateNote
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
                Row {
                    width: parent.width
                    spacing: 10
                    NButton {
                        width: (parent.width - 10) * 0.62
                        text: App.recording ? "Stop" : "Start recording"
                        icon: App.recording ? "stop" : "record"
                        variant: App.recording ? "danger" : "primary"
                        onClicked: App.toggleRecording()
                    }
                    NButton {
                        width: (parent.width - 10) * 0.38
                        text: "Video"
                        icon: "video"
                        onClicked: Nav.page = 3
                    }
                }
            }

            NCard {
                width: parent.width
                title: "Streaming"
                icon: "stream"
                subtitle: App.stream.providerIndex === 0 ? "YouTube" : App.stream.providerIndex === 1 ? "Twitch" : "Custom RTMP"

                Row {
                    width: parent.width
                    spacing: 8
                    NBadge {
                        text: App.streaming ? App.streamState : "Offline"
                        tint: App.streaming ? Theme.success : Theme.textFaint
                        dot: true
                    }
                    NBadge {
                        visible: App.streaming
                        text: App.streamBitrate
                        tint: Theme.cyan
                    }
                }

                Row {
                    width: parent.width
                    spacing: 10
                    NStat { width: (parent.width - 10) / 2; label: "Uptime"; value: App.streaming ? App.streamTime : "--" }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "Dropped"
                        value: App.streaming ? App.streamDropped : "--"
                        valueColor: App.streamDropped > 0 ? Theme.warning : Theme.text
                    }
                }

                NButton {
                    width: parent.width
                    text: App.streaming ? "Stop stream" : "Go live"
                    icon: App.streaming ? "stop" : "stream"
                    variant: App.streaming ? "success" : "soft"
                    onClicked: App.toggleStreaming()
                }
                Text {
                    text: "Recording and streaming run at the same time with independent settings."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }

            NCard {
                width: parent.width
                title: "System"
                icon: "gpu"

                Row {
                    width: parent.width
                    spacing: 10
                    NStat { width: (parent.width - 10) / 2; label: "GPU"; value: App.monitor.gpuAvailable ? App.monitor.gpuPercent + "%" : "--"; hint: App.monitor.gpuAvailable && App.monitor.gpuTempC > 0 ? App.monitor.gpuTempC + " °C" : "" }
                    NStat { width: (parent.width - 10) / 2; label: "CPU"; value: Math.round(App.monitor.cpuPercent) + "%" }
                }
                Row {
                    width: parent.width
                    spacing: 10
                    NStat { width: (parent.width - 10) / 2; label: "VRAM"; value: App.monitor.gpuAvailable ? App.monitor.gpuMemoryUsedMb + " / " + App.monitor.gpuMemoryTotalMb : "--" }
                    NStat { width: (parent.width - 10) / 2; label: "VR"; value: App.vrActive ? "Running" : "Idle"; valueColor: App.vrActive ? Theme.cyan : Theme.text }
                }
                NButton {
                    width: parent.width
                    text: "VR capture"
                    icon: "vr"
                    small: true
                    variant: "ghost"
                    onClicked: Nav.page = 5
                }
            }
        }
    }
}
