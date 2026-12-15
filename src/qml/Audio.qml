import QtQuick
import QtQuick.Controls

NPage {
    id: page
    title: "Audio"
    subtitle: "Route PipeWire devices, applications and microphones into two independent mixes, with multitrack recording and separate audio quality."

    property int section: 0
    property var profile: page.section === 2 ? App.streamingAudio : App.recordingAudio
    readonly property real micMeter: page.section === 2 ? App.streamingMicLevel : App.micLevel
    readonly property real desktopMeter: page.section === 2 ? App.streamingDesktopLevel : App.desktopLevel
    readonly property real appsMeter: page.section === 2 ? App.streamingAppsLevel : App.appsLevel

    function deviceLabel(list, value) {
        for (var i = 0; i < list.length; ++i)
            if (String(list[i].value) === String(value))
                return String(list[i].label)
        return value && String(value).length > 0 ? String(value) : "Not selected"
    }

    function appNameOptions() {
        // Reading count registers the model dependency so the picker refreshes
        // whenever applications start or stop.
        var serial = App.audioApps.count
        if (serial < 0)
            return []
        return App.audioApplicationNames()
    }

    Component.onCompleted: {
        if (Nav.audioTab === 1)
            page.section = 2
    }

    Connections {
        target: Nav
        function onAudioTabChanged() {
            page.section = Nav.audioTab === 1 ? 2 : 1
        }
    }

    NSegmented {
        width: parent.width
        stretch: true
        model: ["Audio devices", "Recording audio", "Streaming audio", "Application audio", "Audio tracks"]
        currentIndex: page.section
        onActivated: function(index) {
            page.section = index
            if (index === 1)
                Nav.audioTab = 0
            else if (index === 2)
                Nav.audioTab = 1
        }
    }

    // ---------------------------------------------------------- device warning
    Rectangle {
        visible: App.audioWarning !== ""
        width: parent.width
        height: visible ? 54 : 0
        radius: Theme.radiusSm
        color: "#2A2413"
        border.width: 1
        border.color: "#5C4A18"

        Row {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 14
            spacing: 10
            NIcon { name: "warning"; size: 17; anchors.verticalCenter: parent.verticalCenter; opacity: 0.95 }
            Text {
                width: parent.width - 36
                anchors.verticalCenter: parent.verticalCenter
                text: App.audioWarning + ". Select another device in Audio devices or reconnect it."
                color: "#F7DFA1"
                font.family: Theme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
        }
    }

    // ------------------------------------------------------------ Audio devices
    NCard {
        visible: page.section === 0
        width: parent.width
        title: "Audio devices"
        icon: "speaker"
        subtitle: "PipeWire inputs, outputs and defaults. Nebula never changes the system default unless you ask it to."

        Row {
            width: parent.width
            spacing: 10
            NBadge {
                text: App.micDevices.length === 1 ? "1 input" : App.micDevices.length + " inputs"
                tint: Theme.cyan
            }
            NBadge {
                text: App.sinkDevices.length === 1 ? "1 output" : App.sinkDevices.length + " outputs"
                tint: Theme.textDim
            }
            NBadge {
                visible: App.audioChannelCount > 0
                text: App.audioChannelCount + " live capture channels"
                tint: Theme.success
            }
            Item { width: 1; height: 1 }
            NButton {
                text: "Refresh devices"
                icon: "refresh"
                small: true
                variant: "ghost"
                onClicked: App.refreshAudio()
            }
        }

        Rectangle { width: parent.width; height: 1; color: Theme.border }

        NRow {
            label: "System default input"
            description: page.deviceLabel(App.micDevices, App.defaultInputDevice)
            NBadge { text: "Default input"; tint: Theme.cyan }
        }
        NRow {
            label: "System default output"
            description: page.deviceLabel(App.sinkDevices, App.defaultOutputDevice)
            NBadge { text: "Default output"; tint: Theme.cyan }
        }
        NRow {
            label: "Recording microphone"
            description: page.deviceLabel(App.micDevices, App.recordingAudio.micNode)
            NPicker {
                width: 300
                options: App.micDeviceLabels
                values: App.micDeviceValues
                value: App.recordingAudio.micNode
                placeholder: "No microphone found"
                onChosen: function(index) { App.recordingAudio.micNode = App.micDeviceValues[index] }
            }
        }
        NRow {
            label: "Recording desktop output"
            description: "Monitor source for the recording mix"
            NPicker {
                width: 300
                options: App.sinkDeviceLabels
                values: App.sinkDeviceValues
                value: App.recordingAudio.desktopSink
                placeholder: "Default output"
                onChosen: function(index) { App.recordingAudio.desktopSink = App.sinkDeviceValues[index] }
            }
        }
        NRow {
            label: "Streaming microphone"
            description: page.deviceLabel(App.micDevices, App.streamingAudio.micNode)
            NPicker {
                width: 300
                options: App.micDeviceLabels
                values: App.micDeviceValues
                value: App.streamingAudio.micNode
                placeholder: "No microphone found"
                onChosen: function(index) { App.streamingAudio.micNode = App.micDeviceValues[index] }
            }
        }
        NRow {
            label: "Streaming desktop output"
            description: "Monitor source for the streaming mix"
            NPicker {
                width: 300
                options: App.sinkDeviceLabels
                values: App.sinkDeviceValues
                value: App.streamingAudio.desktopSink
                placeholder: "Default output"
                onChosen: function(index) { App.streamingAudio.desktopSink = App.sinkDeviceValues[index] }
            }
        }
    }

    NCard {
        visible: page.section === 0
        width: parent.width
        title: "Input devices"
        icon: "mic"
        subtitle: "Select a microphone for recording or streaming, or make it the system default."

        Text {
            visible: App.micDevices.length === 0
            text: "No PipeWire audio inputs are connected."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
        }

        Repeater {
            model: App.micDevices

            Rectangle {
                width: parent.width
                height: 56
                radius: 9
                color: modelData.isDefault ? Theme.surfaceAlt : "transparent"

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 8
                    spacing: 12

                    NIcon { name: "mic"; size: 17; anchors.verticalCenter: parent.verticalCenter; opacity: 0.7 }

                    Column {
                        width: Math.max(160, parent.width - 500)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2
                        Row {
                            spacing: 8
                            Text {
                                text: modelData.label
                                color: Theme.text
                                font.family: Theme.fontFamily
                                font.pixelSize: 12
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                                width: Math.min(implicitWidth, parent.parent.width - 90)
                            }
                            NBadge { visible: modelData.isDefault; text: "System default"; tint: Theme.cyan }
                            NBadge { visible: modelData.virtual; text: "Virtual"; tint: Theme.textDim }
                        }
                        Text {
                            text: modelData.sampleRate + " Hz · " + modelData.channels + " ch · "
                                  + (modelData.connected ? "connected" : "disconnected")
                            color: Theme.textFaint
                            font.family: Theme.fontFamily
                            font.pixelSize: 10
                        }
                    }

                    NButton {
                        small: true
                        text: App.recordingAudio.micNode === modelData.value ? "In recording" : "Use in recording"
                        variant: App.recordingAudio.micNode === modelData.value ? "primary" : "ghost"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: App.recordingAudio.micNode = modelData.value
                    }
                    NButton {
                        small: true
                        text: App.streamingAudio.micNode === modelData.value ? "In streaming" : "Use in streaming"
                        variant: App.streamingAudio.micNode === modelData.value ? "primary" : "ghost"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: App.streamingAudio.micNode = modelData.value
                    }
                    NButton {
                        visible: !modelData.isDefault
                        small: true
                        text: "Set default"
                        variant: "ghost"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: App.setSystemDefaultAudio("input", modelData.value)
                    }
                }
            }
        }
    }

    NCard {
        visible: page.section === 0
        width: parent.width
        title: "Output devices"
        icon: "speaker"
        subtitle: "Outputs are captured from their monitor. Playback keeps going to your normal speakers or headphones."

        Text {
            visible: App.sinkDevices.length === 0
            text: "No PipeWire audio outputs are connected."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
        }

        Repeater {
            model: App.sinkDevices

            Rectangle {
                width: parent.width
                height: 56
                radius: 9
                color: modelData.isDefault ? Theme.surfaceAlt : "transparent"

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 8
                    spacing: 12

                    NIcon { name: "speaker"; size: 17; anchors.verticalCenter: parent.verticalCenter; opacity: 0.7 }

                    Column {
                        width: Math.max(160, parent.width - 500)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2
                        Row {
                            spacing: 8
                            Text {
                                text: modelData.label
                                color: Theme.text
                                font.family: Theme.fontFamily
                                font.pixelSize: 12
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                                width: Math.min(implicitWidth, parent.parent.width - 90)
                            }
                            NBadge { visible: modelData.isDefault; text: "System default"; tint: Theme.cyan }
                            NBadge { visible: modelData.virtual; text: "Virtual"; tint: Theme.textDim }
                        }
                        Text {
                            text: modelData.sampleRate + " Hz · " + modelData.channels + " ch · "
                                  + (modelData.connected ? "connected" : "disconnected")
                            color: Theme.textFaint
                            font.family: Theme.fontFamily
                            font.pixelSize: 10
                        }
                    }

                    NButton {
                        small: true
                        text: App.recordingAudio.desktopSink === modelData.value ? "In recording" : "Use in recording"
                        variant: App.recordingAudio.desktopSink === modelData.value ? "primary" : "ghost"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: App.recordingAudio.desktopSink = modelData.value
                    }
                    NButton {
                        small: true
                        text: App.streamingAudio.desktopSink === modelData.value ? "In streaming" : "Use in streaming"
                        variant: App.streamingAudio.desktopSink === modelData.value ? "primary" : "ghost"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: App.streamingAudio.desktopSink = modelData.value
                    }
                    NButton {
                        visible: !modelData.isDefault
                        small: true
                        text: "Set default"
                        variant: "ghost"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: App.setSystemDefaultAudio("output", modelData.value)
                    }
                }
            }
        }
    }

    // ------------------------------------------------ Recording / Streaming mix
    NCard {
        visible: page.section === 1 || page.section === 2
        width: parent.width
        title: "Microphone — " + (page.section === 2 ? "streaming" : "recording")
        icon: "mic"
        subtitle: page.section === 2 ? "Streaming microphone selection, processing and monitoring"
                                      : "Recording microphone selection, processing and monitoring"

        NRow {
            label: "Input device"
            description: "PipeWire audio source"
            NPicker {
                width: 300
                options: App.micDeviceLabels
                values: App.micDeviceValues
                value: page.profile.micNode
                placeholder: "No microphone found"
                onChosen: function(index) { page.profile.micNode = App.micDeviceValues[index] }
            }
            NSwitch {
                checked: page.profile.micEnabled
                onToggled: function(value) { page.profile.micEnabled = value }
            }
            NBadge {
                visible: page.profile.micMuted || !page.profile.micEnabled
                text: page.profile.micMuted ? "Muted" : "Off"
                tint: Theme.warning
            }
            NSwitch {
                checked: page.profile.micMuted
                onToggled: function(value) { page.profile.micMuted = value }
            }
            Text {
                text: "Mute"
                color: Theme.textDim
                font.family: Theme.fontFamily
                font.pixelSize: 11
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        NMeter {
            width: parent.width
            value: page.micMeter
        }

        NRow {
            label: "Volume"
            Row {
                spacing: 10
                NSlider {
                    id: micSlider
                    width: 240
                    from: 0
                    to: 2
                    stepSize: 0.01
                    onMoved: page.profile.micVolume = value
                    Binding { target: micSlider; property: "value"; value: page.profile.micVolume }
                }
                Text {
                    text: Math.round(page.profile.micVolume * 100) + "%"
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                    width: 46
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }

        NRow {
            label: "Input gain"
            description: "Extra gain in dB before recording or streaming"
            Row {
                spacing: 10
                NSlider {
                    id: gainSlider
                    width: 240
                    from: -24
                    to: 24
                    stepSize: 1
                    fillColor: Theme.cyan
                    onMoved: page.profile.micGainDb = Math.round(value)
                    Binding { target: gainSlider; property: "value"; value: page.profile.micGainDb }
                }
                Text {
                    text: (page.profile.micGainDb > 0 ? "+" : "") + page.profile.micGainDb + " dB"
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                    width: 56
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }

        NRow {
            label: "Channel"
            description: "Which input channel is used for the mix"
            NPicker {
                width: 170
                options: ["Stereo", "Mono mix", "Left only", "Right only"]
                values: ["stereo", "mono", "left", "right"]
                value: page.profile.micChannel
                onChosen: function(index) { page.profile.micChannel = values[index] }
            }
        }

        Rectangle { width: parent.width; height: 1; color: Theme.border }

        NRow {
            label: "Input monitoring"
            description: "Hear the processed microphone on your selected output. Use headphones to avoid feedback."
            NSwitch {
                checked: page.profile.micMonitor
                onToggled: function(value) { page.profile.micMonitor = value }
            }
            Row {
                spacing: 10
                opacity: page.profile.micMonitor ? 1 : 0.5
                NSlider {
                    id: monitorSlider
                    width: 140
                    from: 0
                    to: 2
                    stepSize: 0.01
                    onMoved: page.profile.micMonitorVolume = value
                    Binding { target: monitorSlider; property: "value"; value: page.profile.micMonitorVolume }
                }
                Text {
                    text: Math.round(page.profile.micMonitorVolume * 100) + "%"
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    width: 40
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }

        NRow {
            label: "Noise suppression"
            description: "Built-in adaptive downward expander, no extra plugin needed"
            NSwitch {
                checked: page.profile.micNoiseSuppression
                onToggled: function(value) { page.profile.micNoiseSuppression = value }
            }
        }

        NRow {
            label: "Noise gate"
            description: "Threshold " + page.profile.micNoiseGateThresholdDb + " dB"
            NSwitch {
                checked: page.profile.micNoiseGateEnabled
                onToggled: function(value) { page.profile.micNoiseGateEnabled = value }
            }
            NSlider {
                id: gateSlider
                width: 170
                from: -80
                to: 0
                stepSize: 1
                opacity: page.profile.micNoiseGateEnabled ? 1 : 0.45
                onMoved: page.profile.micNoiseGateThresholdDb = Math.round(value)
                Binding { target: gateSlider; property: "value"; value: page.profile.micNoiseGateThresholdDb }
            }
        }

        NRow {
            label: "Compressor"
            description: "Threshold " + page.profile.micCompressorThresholdDb + " dB · ratio "
                         + page.profile.micCompressorRatio.toFixed(1) + ":1"
            NSwitch {
                checked: page.profile.micCompressorEnabled
                onToggled: function(value) { page.profile.micCompressorEnabled = value }
            }
            NSlider {
                id: compThresholdSlider
                width: 130
                from: -60
                to: 0
                stepSize: 1
                opacity: page.profile.micCompressorEnabled ? 1 : 0.45
                onMoved: page.profile.micCompressorThresholdDb = Math.round(value)
                Binding { target: compThresholdSlider; property: "value"; value: page.profile.micCompressorThresholdDb }
            }
            NSlider {
                id: compRatioSlider
                width: 110
                from: 1
                to: 20
                stepSize: 0.5
                opacity: page.profile.micCompressorEnabled ? 1 : 0.45
                onMoved: page.profile.micCompressorRatio = value
                Binding { target: compRatioSlider; property: "value"; value: page.profile.micCompressorRatio }
            }
        }
    }

    NCard {
        visible: page.section === 1 || page.section === 2
        width: parent.width
        title: "Desktop audio"
        icon: "speaker"
        subtitle: "Captured from the selected output without changing where applications play"

        NRow {
            label: "Capture output"
            description: "PipeWire sink monitor"
            NPicker {
                width: 300
                options: App.sinkDeviceLabels
                values: App.sinkDeviceValues
                value: page.profile.desktopSink
                placeholder: "Default output"
                onChosen: function(index) { page.profile.desktopSink = App.sinkDeviceValues[index] }
            }
            NSwitch {
                checked: page.profile.desktopEnabled
                onToggled: function(value) { page.profile.desktopEnabled = value }
            }
            NBadge {
                visible: page.profile.desktopMuted || !page.profile.desktopEnabled
                text: page.profile.desktopMuted ? "Muted" : "Off"
                tint: Theme.warning
            }
        }

        NMeter {
            width: parent.width
            value: page.desktopMeter
        }

        NRow {
            label: "Volume and mute"
            Row {
                spacing: 10
                NSlider {
                    id: desktopSlider
                    width: 240
                    from: 0
                    to: 2
                    stepSize: 0.01
                    onMoved: page.profile.desktopVolume = value
                    Binding { target: desktopSlider; property: "value"; value: page.profile.desktopVolume }
                }
                Text {
                    text: Math.round(page.profile.desktopVolume * 100) + "%"
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                    width: 46
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            NSwitch {
                checked: page.profile.desktopMuted
                onToggled: function(value) { page.profile.desktopMuted = value }
            }
            Text {
                text: "Mute"
                color: Theme.textDim
                font.family: Theme.fontFamily
                font.pixelSize: 11
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    NCard {
        visible: page.section === 1 || page.section === 2
        width: parent.width
        title: "Application bus"
        icon: "audio"
        subtitle: "How applications without an explicit selection are handled in this mix only"

        NRow {
            label: "Applications enabled"
            description: "Master switch for the application bus"
            NSwitch {
                checked: page.profile.appsEnabled
                onToggled: function(value) { page.profile.appsEnabled = value }
            }
            NSwitch {
                checked: page.profile.appsMuted
                onToggled: function(value) { page.profile.appsMuted = value }
            }
            Text {
                text: "Mute"
                color: Theme.textDim
                font.family: Theme.fontFamily
                font.pixelSize: 11
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        NMeter {
            width: parent.width
            value: page.appsMeter
        }

        NRow {
            label: "Bus volume"
            Row {
                spacing: 10
                NSlider {
                    id: appsBusSlider
                    width: 240
                    from: 0
                    to: 2
                    stepSize: 0.01
                    fillColor: page.section === 2 ? Theme.cyan : Theme.accent
                    onMoved: page.profile.appsVolume = value
                    Binding { target: appsBusSlider; property: "value"; value: page.profile.appsVolume }
                }
                Text {
                    text: Math.round(page.profile.appsVolume * 100) + "%"
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                    width: 46
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }

        NRow {
            label: "Routing mode"
            description: "Include selected, exclude selected or capture every application"
            NSegmented {
                model: ["Include selected", "Exclude selected", "Capture all"]
                currentIndex: page.profile.appModeIndex
                onActivated: function(index) { page.profile.appModeIndex = index }
            }
        }

        Text {
            text: page.profile.appModeIndex === 0
                  ? "Only applications enabled for this mix are captured."
                  : page.profile.appModeIndex === 1
                    ? "Every application is captured except the ones disabled for this mix."
                    : "Every available application stream is captured, regardless of per-application switches."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }
    }

    NCard {
        visible: page.section === 1 || page.section === 2
        width: parent.width
        title: "Audio quality — " + (page.section === 2 ? "streaming" : "recording")
        icon: "settings"
        subtitle: "Validated before it is applied. Changes apply to the next recording or stream."

        NRow {
            label: "Codec"
            NPicker {
                width: 180
                options: ["AAC", "Opus"]
                values: ["aac", "opus"]
                value: page.profile.audioCodec
                onChosen: function(index) { page.profile.audioCodec = values[index] }
            }
        }
        NRow {
            label: "Sample rate"
            description: page.profile.audioCodec === "opus" ? "Opus always encodes at 48 kHz" : "AAC supports 44.1 and 48 kHz"
            NPicker {
                width: 180
                options: page.profile.audioCodec === "opus" ? ["48 kHz"] : ["48 kHz", "44.1 kHz"]
                values: page.profile.audioCodec === "opus" ? ["48000"] : ["48000", "44100"]
                value: String(page.profile.audioSampleRate)
                onChosen: function(index) {
                    var vals = page.profile.audioCodec === "opus" ? ["48000"] : ["48000", "44100"]
                    page.profile.audioSampleRate = parseInt(vals[index])
                }
            }
        }
        NRow {
            label: "Channels"
            description: "Mono or stereo layout for every track in this mix"
            NPicker {
                width: 180
                options: ["Stereo", "Mono"]
                values: ["2", "1"]
                value: String(page.profile.audioChannels)
                onChosen: function(index) { page.profile.audioChannels = parseInt(values[index]) }
            }
        }
        NRow {
            label: "Bitrate"
            Row {
                spacing: 10
                NSlider {
                    id: bitrateSlider
                    width: 240
                    from: page.profile.audioCodec === "opus" ? 16 : 32
                    to: 320
                    stepSize: 8
                    fillColor: Theme.cyan
                    onMoved: page.profile.audioBitrateKbps = Math.round(value)
                    Binding { target: bitrateSlider; property: "value"; value: page.profile.audioBitrateKbps }
                }
                Text {
                    text: page.profile.audioBitrateKbps + " kbit/s"
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                    width: 72
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
        Text {
            text: page.section === 1
                  ? "Recording container: MKV. Opus and AAC are supported; MP4 copy is skipped for Opus."
                  : "Streaming container: FLV over RTMP. AAC is the safest default; Opus is available where the FLV pipeline accepts it."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }
        NButton {
            visible: page.section === 1
            text: "Configure multitrack recording"
            icon: "library"
            small: true
            variant: "ghost"
            onClicked: page.section = 4
        }
    }

    // --------------------------------------------------------- Application audio
    NCard {
        visible: page.section === 3
        width: parent.width
        title: "Application routing modes"
        icon: "audio"
        subtitle: "Recording and streaming keep separate mode, inclusion, mute and volume settings"

        NRow {
            label: "Recording mode"
            NSegmented {
                model: ["Include selected", "Exclude selected", "Capture all"]
                currentIndex: App.recordingAudio.appModeIndex
                onActivated: function(index) { App.recordingAudio.appModeIndex = index }
            }
        }
        NRow {
            label: "Streaming mode"
            NSegmented {
                model: ["Include selected", "Exclude selected", "Capture all"]
                currentIndex: App.streamingAudio.appModeIndex
                onActivated: function(index) { App.streamingAudio.appModeIndex = index }
            }
        }
    }

    NCard {
        visible: page.section === 3
        width: parent.width
        title: "Application audio"
        icon: "audio"
        subtitle: "Live applications appear automatically. Routing is saved by stable application id and name, so it applies when an app reopens."

        Row {
            width: parent.width
            spacing: 10
            NBadge {
                text: App.audioApps.count === 1 ? "1 application" : App.audioApps.count + " applications"
                tint: Theme.cyan
            }
            Text {
                text: "Not running applications stay listed with their saved routing."
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: 11
                anchors.verticalCenter: parent.verticalCenter
            }
            Item { width: 1; height: 1 }
            NButton {
                text: "Refresh"
                icon: "refresh"
                small: true
                variant: "ghost"
                onClicked: App.refreshAudio()
            }
        }

        Row {
            width: parent.width
            height: 20
            spacing: 10
            leftPadding: 8
            Text { width: 32; text: "" }
            Text { width: Math.max(120, parent.width - 650); text: "APPLICATION"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
            Text { width: 34; text: "REC"; horizontalAlignment: Text.AlignHCenter; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
            Text { width: 68; text: "REC MUTE"; horizontalAlignment: Text.AlignHCenter; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
            Text { width: 120; text: "REC VOLUME"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
            Text { width: 34; text: "STR"; horizontalAlignment: Text.AlignHCenter; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
            Text { width: 68; text: "STR MUTE"; horizontalAlignment: Text.AlignHCenter; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
            Text { width: 120; text: "STR VOLUME"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
            Text { width: 76; text: "LEVEL"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
        }

        Rectangle { width: parent.width; height: 1; color: Theme.border }

        Repeater {
            model: App.audioApps

            Rectangle {
                id: appRow
                width: parent.width
                height: 62
                radius: 9
                color: rowHover.hovered ? Theme.surfaceAlt : "transparent"
                opacity: live ? 1 : 0.62

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 10

                    Item {
                        width: 32
                        height: 32
                        anchors.verticalCenter: parent.verticalCenter
                        Rectangle {
                            anchors.fill: parent
                            radius: 8
                            color: Theme.accentSoft
                            visible: !appIcon.visible
                            Text {
                                anchors.centerIn: parent
                                text: (display.length > 0 ? display.charAt(0).toUpperCase() : "?")
                                color: Theme.accentHi
                                font.family: Theme.fontFamily
                                font.pixelSize: 15
                                font.weight: Font.DemiBold
                            }
                        }
                        Image {
                            id: appIcon
                            anchors.fill: parent
                            source: icon && icon.length > 0 ? "image://appicon/" + encodeURIComponent(icon) : ""
                            sourceSize.width: 24
                            sourceSize.height: 24
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            visible: status === Image.Ready
                        }
                    }

                    Column {
                        width: Math.max(140, appRow.width - 658)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2
                        Text {
                            text: display
                            color: Theme.text
                            font.family: Theme.fontFamily
                            font.pixelSize: 12
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                            width: parent.width
                        }
                        Text {
                            text: live
                                  ? (appId && appId.length > 0 ? appId : appName)
                                    + (processId > 0 ? " · PID " + processId : "")
                                    + (outputSink && outputSink.length > 0 ? " · " + page.deviceLabel(App.sinkDevices, outputSink) : "")
                                  : "Not running — saved selection"
                            color: Theme.textFaint
                            font.family: Theme.fontFamily
                            font.pixelSize: 10
                            elide: Text.ElideRight
                            width: parent.width
                        }
                    }

                    Item {
                        width: 34
                        height: appRow.height
                        NCheck {
                            anchors.centerIn: parent
                            checked: recEnabled
                            interactive: App.recordingAudio.appModeIndex !== 2
                            onToggled: function(value) { App.audioApps.setRecEnabled(index, value) }
                        }
                    }

                    Item {
                        width: 68
                        height: appRow.height
                        NButton {
                            anchors.centerIn: parent
                            width: 64
                            small: true
                            text: recMuted ? "Unmute" : "Mute"
                            variant: recMuted ? "danger" : "ghost"
                            onClicked: App.audioApps.setRecMuted(index, !recMuted)
                        }
                    }

                    Item {
                        width: 120
                        height: appRow.height
                        NSlider {
                            id: recVolumeSlider
                            width: parent.width
                            anchors.verticalCenter: parent.verticalCenter
                            from: 0
                            to: 2
                            stepSize: 0.01
                            fillColor: Theme.accent
                            onMoved: App.audioApps.setRecVolume(index, value)
                            Binding { target: recVolumeSlider; property: "value"; value: recVolume }
                        }
                    }

                    Item {
                        width: 34
                        height: appRow.height
                        NCheck {
                            anchors.centerIn: parent
                            checked: streamEnabled
                            interactive: App.streamingAudio.appModeIndex !== 2
                            onToggled: function(value) { App.audioApps.setStreamEnabled(index, value) }
                        }
                    }

                    Item {
                        width: 68
                        height: appRow.height
                        NButton {
                            anchors.centerIn: parent
                            width: 64
                            small: true
                            text: streamMuted ? "Unmute" : "Mute"
                            variant: streamMuted ? "danger" : "ghost"
                            onClicked: App.audioApps.setStreamMuted(index, !streamMuted)
                        }
                    }

                    Item {
                        width: 120
                        height: appRow.height
                        NSlider {
                            id: streamVolumeSlider
                            width: parent.width
                            anchors.verticalCenter: parent.verticalCenter
                            from: 0
                            to: 2
                            stepSize: 0.01
                            fillColor: Theme.cyan
                            onMoved: App.audioApps.setStreamVolume(index, value)
                            Binding { target: streamVolumeSlider; property: "value"; value: streamVolume }
                        }
                    }

                    Item {
                        width: 76
                        height: appRow.height
                        NMeter {
                            width: parent.width
                            anchors.verticalCenter: parent.verticalCenter
                            value: level
                            segments: 12
                        }
                    }
                }

                HoverHandler { id: rowHover }
            }
        }

        Rectangle {
            visible: App.audioApps.count === 0
            width: parent.width
            height: 46
            color: "transparent"
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "No application is producing audio right now. Start a game, browser or voice chat and it appears here."
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: 12
            }
        }

        Text {
            text: "Changing a volume or mute here affects only that column. Recording and streaming never share an application decision."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }
    }

    // --------------------------------------------------------------- Audio tracks
    NCard {
        visible: page.section === 4
        width: parent.width
        title: "Audio tracks"
        icon: "library"
        subtitle: "Named, independent audio tracks inside the recording container. Edit each source later without a combined downmix."

        NRow {
            label: "Number of tracks"
            NPicker {
                width: 130
                options: ["1 track", "2 tracks", "3 tracks", "4 tracks"]
                values: ["1", "2", "3", "4"]
                value: String(App.recordingAudio.trackCount)
                compact: true
                onChosen: function(index) { App.recordingAudio.trackCount = index + 1 }
            }
            NButton {
                visible: App.recordingAudio.trackCount > 1
                text: "Remove last"
                small: true
                variant: "ghost"
                onClicked: App.recordingAudio.trackCount = App.recordingAudio.trackCount - 1
            }
        }

        NRow {
            label: "Track channel layout"
            description: "Used by every recording track"
            NPicker {
                width: 160
                options: ["Stereo", "Mono"]
                values: ["2", "1"]
                value: String(App.recordingAudio.audioChannels)
                onChosen: function(index) { App.recordingAudio.audioChannels = parseInt(values[index]) }
            }
            NBadge {
                text: App.recordingAudio.audioCodec.toUpperCase() + " · " + App.recordingAudio.audioSampleRate + " Hz · "
                      + App.recordingAudio.audioBitrateKbps + " kbit/s"
                tint: Theme.cyan
            }
        }

        Text {
            text: App.recordingAudio.audioCodec === "opus"
                  ? "MKV supports multiple Opus tracks. MP4 copy is skipped for Opus recordings."
                  : "MKV supports multiple AAC tracks. Each enabled track is written as its own stream with its own title."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }

        Rectangle { width: parent.width; height: 1; color: Theme.border }

        Repeater {
            model: App.recordingAudio.trackCount

            Column {
                id: trackRow
                property int trackIndex: index
                property var track: App.recordingAudio.tracks.length > index ? App.recordingAudio.tracks[index] : null
                width: parent.width
                spacing: 6

                Row {
                    width: parent.width
                    spacing: 10

                    NCheck {
                        anchors.verticalCenter: parent.verticalCenter
                        checked: trackRow.track ? trackRow.track.enabled : true
                        onToggled: function(value) { App.recordingAudio.setTrack(trackRow.trackIndex, "enabled", value) }
                    }

                    Text {
                        text: "Track " + (trackRow.trackIndex + 1)
                        width: 62
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    NField {
                        width: 140
                        fieldWidth: 140
                        text: trackRow.track ? trackRow.track.name : ""
                        placeholderText: "Track " + (trackRow.trackIndex + 1)
                        anchors.verticalCenter: parent.verticalCenter
                        onEditingFinished: App.recordingAudio.setTrackName(trackRow.trackIndex, text)
                    }

                    NCheck {
                        anchors.verticalCenter: parent.verticalCenter
                        checked: trackRow.track ? trackRow.track.desktop : false
                        onToggled: function(value) { App.recordingAudio.setTrack(trackRow.trackIndex, "desktop", value) }
                    }
                    Text { text: "Desktop"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }

                    NCheck {
                        anchors.verticalCenter: parent.verticalCenter
                        checked: trackRow.track ? trackRow.track.mic : false
                        onToggled: function(value) { App.recordingAudio.setTrack(trackRow.trackIndex, "mic", value) }
                    }
                    Text { text: "Mic"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }

                    NCheck {
                        anchors.verticalCenter: parent.verticalCenter
                        checked: trackRow.track ? trackRow.track.apps : false
                        onToggled: function(value) { App.recordingAudio.setTrack(trackRow.trackIndex, "apps", value) }
                    }
                    Text { text: "Apps"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }

                    NSlider {
                        id: trackVolumeSlider
                        width: 110
                        anchors.verticalCenter: parent.verticalCenter
                        from: 0
                        to: 2
                        stepSize: 0.01
                        fillColor: Theme.accent
                        onMoved: App.recordingAudio.setTrackVolume(trackRow.trackIndex, value)
                        Binding {
                            target: trackVolumeSlider
                            property: "value"
                            value: trackRow.track ? trackRow.track.volume : 1
                        }
                    }
                    Text {
                        text: Math.round((trackRow.track ? trackRow.track.volume : 1) * 100) + "%"
                        width: 38
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    NButton {
                        width: 68
                        small: true
                        text: trackRow.track && trackRow.track.muted ? "Unmute" : "Mute"
                        variant: trackRow.track && trackRow.track.muted ? "danger" : "ghost"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: App.recordingAudio.setTrack(trackRow.trackIndex, "muted", !(trackRow.track && trackRow.track.muted))
                    }
                }

                Row {
                    width: parent.width
                    spacing: 8
                    leftPadding: 30

                    Text {
                        text: "Track sources: "
                               + (trackRow.track ? trackRow.track.label : "Silent")
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    Text {
                        text: "· Assigned apps:"
                        visible: trackRow.track && trackRow.track.appNames && trackRow.track.appNames.length > 0
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    Repeater {
                        model: trackRow.track && trackRow.track.appNames ? trackRow.track.appNames : []
                        NBadge {
                            text: modelData
                            tint: Theme.cyan
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    NPicker {
                        width: 150
                        compact: true
                        options: page.appNameOptions()
                        value: ""
                        placeholder: "Assign an app…"
                        anchors.verticalCenter: parent.verticalCenter
                        onChosen: function(choice) {
                            var names = page.appNameOptions()
                            if (choice >= 0 && choice < names.length)
                                App.recordingAudio.setTrackApp(trackRow.trackIndex, names[choice], true)
                        }
                    }

                    Text {
                        text: "App assignment is used when Apps is off."
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                Rectangle { width: parent.width; height: 1; color: Theme.border }
            }
        }

        Text {
            text: "Track volume, mute and source assignment are applied live by the mixer. Enabling or disabling a track changes the streams written to the next recording."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }
    }

    Text {
        width: parent.width
        text: "All selections, processing, track and quality settings are saved automatically and restored on the next start."
        color: Theme.textFaint
        font.family: Theme.fontFamily
        font.pixelSize: 11
    }
}
