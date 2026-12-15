import QtQuick

NPage {
    id: page
    title: "Shared Sources"
    subtitle: "One shared capture feeds recording and streaming. Wayland capture uses the XDG Desktop Portal; the choice is remembered."

    property string nodeInput: ""

    NCard {
        width: parent.width
        title: "One capture for both outputs"
        icon: "sources"
        subtitle: "Recording and streaming read frames from the same capture at the highest requested size and frame rate."
        flat: true

        Text {
            width: parent.width
            text: "Choose the display, window, VR mirror or PipeWire node here. Named source scenes are stored in Nebula's scene list and can be created, activated or removed with the MCP scene tools; the Recording and Streaming pages keep their own video settings. Application audio sources are selected separately in the Audio page for each output."
            color: Theme.textDim
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            lineHeight: 1.25
        }
    }

    NCard {
        width: parent.width
        title: "Current capture"
        icon: "monitor"
        subtitle: App.captureDetail

        Row {
            width: parent.width
            spacing: 10
            NBadge {
                text: App.previewActive ? "Running" : "Idle"
                tint: App.previewActive ? Theme.success : Theme.textFaint
                dot: true
            }
            NBadge { text: App.sourceKindLabel; tint: Theme.accent }
            NBadge {
                visible: App.vr.enabled
                text: "VR profile: " + App.vrVideo.summary
                tint: Theme.cyan
            }
        }

        Row {
            width: parent.width
            spacing: 10
            NStat { width: (parent.width - 30) / 4; label: "Source"; value: App.captureLabel }
            NStat { width: (parent.width - 30) / 4; label: "Detail"; value: App.captureDetail }
            NStat { width: (parent.width - 30) / 4; label: "Channels"; value: String(App.audioChannelCount) }
            NStat {
                width: (parent.width - 30) / 4
                label: "Portal"
                value: App.caps.portal ? "Available" : "Missing"
                valueColor: App.caps.portal ? Theme.success : Theme.danger
            }
        }

        Row {
            spacing: 10
            NButton {
                text: "Stop preview"
                icon: "close"
                small: true
                variant: "ghost"
                enabled: App.previewActive && !App.recording && !App.streaming
                onClicked: App.stopPreview()
            }
            NButton {
                text: "Refresh audio sources"
                icon: "refresh"
                small: true
                variant: "ghost"
                onClicked: App.refreshAudio()
            }
        }
    }

    Grid {
        width: parent.width
        columns: 2
        spacing: 16

        Repeater {
            model: [
                { icon: "monitor", title: "Entire desktop", kind: 0,
                  text: "Capture one monitor. Best for full-screen games and the VR mirror on a fullscreen display." },
                { icon: "window", title: "Application window", kind: 1,
                  text: "Capture a single window, for example the WiVRn mirror or a game in borderless mode." },
                { icon: "vr", title: "VR mirror", kind: 3,
                  text: "Capture the desktop mirror of the headset view and use the VR recording profile." },
                { icon: "spark", title: "Test pattern", kind: 4,
                  text: "A synthetic source with no permission dialog. Useful to check encoding and file size." }
            ]

            NCard {
                width: (page.width - 16) / 2
                height: 178
                title: modelData.title
                icon: modelData.icon

                Text {
                    text: modelData.text
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }

                NButton {
                    text: "Use this source"
                    variant: modelData.kind === 4 ? "soft" : "primary"
                    small: true
                    onClicked: App.chooseCaptureSource(modelData.kind)
                }
            }
        }
    }

    NCard {
        width: parent.width
        title: "Custom capture source"
        icon: "sources"
        subtitle: "Attach directly to any PipeWire video node, for example a virtual camera"

        NRow {
            label: "PipeWire node id"
            description: "Find the id with pw-cli or pw-dump. The node must produce video."
            NField {
                id: nodeField
                fieldWidth: 140
                numeric: true
                text: page.nodeInput
                placeholderText: "e.g. 74"
                onTextEdited: page.nodeInput = text
            }
            NButton {
                text: "Connect"
                small: true
                onClicked: App.setCustomPipeWireNode(page.nodeInput)
            }
        }
    }

    NCard {
        width: parent.width
        title: "How capture works here"
        icon: "spark"
        flat: true

        Text {
            width: parent.width
            text: "Nebula asks the portal for a screen or window stream, then reads the PipeWire buffers on a "
                  + "dedicated thread. Recording and streaming take frames from the same capture; no second "
                  + "capture pipeline is created. On KDE Plasma the portal returns shared-memory buffers, so the "
                  + "compositor does one GPU read-back. DMA-BUF import straight into NVENC needs CUDA interop and "
                  + "is not part of this build."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            lineHeight: 1.25
        }
        Text {
            width: parent.width
            text: "The permission is stored as a portal restore token, so later recordings reuse your screen "
                  + "without a new dialog. Remove the token by choosing the source again."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
        }
    }
}
