import QtQuick

NPage {
    id: page
    title: "VR"
    subtitle: "Record the desktop mirror of a VR game on WiVRn, Monado or another OpenXR runtime. The active runtime configuration and WiVRn are never modified."

    readonly property var statusMap: App.vrStatusMap
    readonly property var captureInfo: App.vrCaptureInfo
    readonly property var perf: App.vrPerformance
    readonly property var diagMap: App.vrStatusMap ? App.vrDiagnosticsInfo() : ({})
    readonly property var vrVideo: App.vrVideo
    readonly property string sourceKind: captureInfo.source ? captureInfo.source.kind : ""
    readonly property string sourceResolution: captureInfo.source ? (captureInfo.source.source_resolution || "unknown") : "unknown"
    readonly property bool upscaling: captureInfo.source ? captureInfo.source.upscaling === true : false

    property string profileNameInput: ""
    property string profileAppInput: ""

    function resolutionPickerValue() {
        if (vrVideo.width === 1920 && vrVideo.height === 1080) return "1920x1080"
        if (vrVideo.width === 2560 && vrVideo.height === 1440) return "2560x1440"
        if (vrVideo.width === 3840 && vrVideo.height === 2160) return "3840x2160"
        return "custom"
    }

    function checkColor(status) {
        if (status === "ok") return Theme.success
        if (status === "warn") return Theme.warning
        if (status === "error") return Theme.danger
        return Theme.textDim
    }

    function roleLabel(role) {
        if (role === "headset_microphone") return "Headset microphone"
        if (role === "wivrn_virtual_speaker") return "WiVRn virtual speaker"
        if (role === "vr_game_audio") return "VR game audio"
        if (role === "microphone") return "Microphone"
        if (role === "application") return "Application"
        return "Output"
    }

    function applyResolution(value) {
        if (value === "1920x1080") vrVideo.setResolution(1920, 1080)
        else if (value === "2560x1440") vrVideo.setResolution(2560, 1440)
        else if (value === "3840x2160") vrVideo.setResolution(3840, 2160)
    }

    Row {
        width: parent.width
        spacing: 16

        Column {
            width: parent.width - 380 - 16
            spacing: 16

            // -------------------------------------------------------- VR status
            NCard {
                width: parent.width
                title: "VR status"
                icon: "vr"
                subtitle: App.vrStatusText

                Flow {
                    width: parent.width
                    spacing: 8
                    NBadge {
                        text: page.statusMap.headset_connected ? "Headset connected" : "Headset not connected"
                        tint: page.statusMap.headset_connected ? Theme.success : Theme.textFaint
                        dot: true
                    }
                    NBadge {
                        text: page.statusMap.session_running ? "VR session running" : (page.statusMap.session_state || "No VR session")
                        tint: page.statusMap.session_running ? Theme.success : Theme.textDim
                    }
                    NBadge {
                        text: page.statusMap.runtime_name ? page.statusMap.runtime_name : "No OpenXR runtime"
                        tint: page.statusMap.runtime_name ? Theme.cyan : Theme.warning
                    }
                    NBadge {
                        visible: !!page.statusMap.wivrn && page.statusMap.wivrn.installed
                        text: "WiVRn " + (page.statusMap.wivrn && page.statusMap.wivrn.version ? page.statusMap.wivrn.version : "")
                        tint: page.statusMap.wivrn && page.statusMap.wivrn.server_running ? Theme.success : Theme.textFaint
                    }
                    NBadge {
                        text: App.vrMode ? "VR capture mode" : "Desktop source active"
                        tint: App.vrMode ? Theme.accentHi : Theme.textDim
                    }
                }

                NRow {
                    label: "VR application"
                    description: page.statusMap.application && page.statusMap.application.name
                                 ? (page.statusMap.application.process || "") + "  ·  PID "
                                   + (page.statusMap.application.pid || 0) + "  ·  "
                                   + (page.statusMap.application.runtime || page.statusMap.application.api || "")
                                 : "No VR game detected"
                    NBadge {
                        text: page.statusMap.application && page.statusMap.application.name
                              ? page.statusMap.application.name : "None"
                        tint: page.statusMap.application && page.statusMap.application.name
                              ? Theme.accentHi : Theme.textFaint
                    }
                }

                NRow {
                    label: "Headset"
                    description: page.statusMap.headset && page.statusMap.headset.note
                                 ? page.statusMap.headset.note : ""
                    Text {
                        text: page.statusMap.headset_name
                              ? page.statusMap.headset_name
                                + (page.statusMap.system_name ? " (" + page.statusMap.system_name + ")" : "")
                              : "Not reported"
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                    }
                }

                NRow {
                    label: "WiVRn"
                    description: "Dedicated D-Bus integration io.github.wivrn.Server. The server is never restarted and its configuration is not modified."
                    Text {
                        text: page.statusMap.wivrn_installed
                              ? (page.statusMap.wivrn_server_running
                                 ? (page.statusMap.wivrn && page.statusMap.wivrn.dbus_service ? "Server running · D-Bus ready" : "Server running · D-Bus unavailable")
                                 : "Installed · server not running")
                              : "Not installed"
                        color: page.statusMap.wivrn_server_running ? Theme.success : Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                    }
                }

                NRow {
                    label: "Capture status"
                    description: page.captureInfo.note ? page.captureInfo.note : "VR mirror capture is the primary supported path."
                    Text {
                        text: (App.previewActive ? "Capturing" : "Idle")
                              + (page.captureInfo.captured_resolution
                                 ? "  ·  " + page.captureInfo.captured_resolution : "")
                              + (App.recording ? "  ·  Recording" : "")
                              + (App.streaming ? "  ·  Live" : "")
                        color: App.previewActive ? Theme.success : Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                    }
                }

                Text {
                    width: parent.width
                    visible: text !== ""
                    text: page.statusMap.mirror_note || ""
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                Row {
                    spacing: 10
                    NButton { text: "Refresh VR"; icon: "search"; small: true; onClicked: App.refreshVrSources() }
                    NButton { text: "Open overlay"; icon: "monitor"; small: true; variant: "ghost"; onClicked: App.showOverlay() }
                }
            }

            // --------------------------------------------------- capture source
            NCard {
                width: parent.width
                title: "Capture source"
                icon: "monitor"
                subtitle: page.captureInfo.source && page.captureInfo.source.label
                          ? page.captureInfo.source.label
                          : (App.vr.mirrorLabel !== "" ? App.vr.mirrorLabel : "No capture source selected")

                Row {
                    width: parent.width
                    spacing: 10
                    NBadge {
                        text: "Source: " + page.sourceResolution
                        tint: page.captureInfo.source && page.captureInfo.source.source_known ? Theme.cyan : Theme.warning
                    }
                    NBadge {
                        text: "Output: " + vrVideo.width + "x" + vrVideo.height
                        tint: Theme.accentHi
                    }
                    NBadge {
                        visible: page.captureInfo.source && page.captureInfo.source.source_known
                        text: page.upscaling ? "Upscaled (no native detail)" : "Native detail"
                        tint: page.upscaling ? Theme.warning : Theme.success
                    }
                    NBadge {
                        text: page.sourceKind !== "" ? page.sourceKind : "none"
                        tint: Theme.textDim
                    }
                }

                Rectangle {
                    width: parent.width
                    height: warningColumn.implicitHeight + 16
                    visible: warningColumn.children.length > 0
                    radius: Theme.radiusSm
                    color: "#2A2415"
                    border.width: 1
                    border.color: "#5A4A20"
                    Column {
                        id: warningColumn
                        x: 12
                        y: 8
                        width: parent.width - 24
                        spacing: 4
                        Repeater {
                            model: page.captureInfo.warnings ? page.captureInfo.warnings : []
                            Text {
                                width: warningColumn.width
                                text: "Warning: " + modelData
                                color: Theme.warning
                                font.family: Theme.fontFamily
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 180
                    radius: Theme.radiusSm
                    color: "#05070B"
                    border.width: 1
                    border.color: Theme.border
                    clip: true

                    Image {
                        anchors.fill: parent
                        anchors.margins: 1
                        visible: App.previewActive
                        source: App.previewActive ? App.previewSource : ""
                        fillMode: Image.PreserveAspectFit
                        cache: false
                        asynchronous: true
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: !App.previewActive
                        text: "No live preview. Select a source and start VR capture to preview it here."
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                    }
                    NBadge {
                        visible: App.previewActive
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 8
                        text: Math.round(page.captureInfo.captured_fps || 0) + " capture FPS"
                        tint: Theme.cyan
                    }
                }

                Row {
                    width: parent.width
                    spacing: 10
                    NButton {
                        text: "Refresh sources"
                        icon: "search"
                        small: true
                        onClicked: App.refreshVrSources()
                    }
                    NButton {
                        text: App.previewActive ? "Stop capture" : "Start capture"
                        icon: App.previewActive ? "stop" : "record"
                        small: true
                        variant: "primary"
                        enabled: !App.recording && !App.streaming
                        onClicked: {
                            if (App.previewActive)
                                App.stopVrCapture()
                            else
                                App.startVrCapture()
                        }
                    }
                    NButton {
                        text: App.recording ? "Stop VR recording" : "Record VR"
                        icon: "record"
                        small: true
                        variant: App.recording ? "danger" : "soft"
                        onClicked: {
                            if (App.recording)
                                App.stopVrRecording()
                            else
                                App.startVrRecording()
                        }
                    }
                    NButton {
                        text: App.streaming ? "Stop VR stream" : "Stream VR"
                        icon: "stream"
                        small: true
                        variant: App.streaming ? "danger" : "soft"
                        onClicked: {
                            if (App.streaming)
                                App.stopVrStreaming()
                            else
                                App.startVrStreaming()
                        }
                    }
                }

                Column {
                    width: parent.width
                    spacing: 8
                    Repeater {
                        model: App.vrSources
                        Rectangle {
                            width: parent.width
                            height: sourceRow.implicitHeight + 20
                            radius: Theme.radiusSm
                            color: modelData.selected ? "#1B2233" : Theme.surfaceAlt
                            border.width: 1
                            border.color: modelData.selected ? Theme.accent : Theme.border
                            opacity: modelData.available ? 1 : 0.62

                            Row {
                                id: sourceRow
                                x: 12
                                y: 10
                                width: parent.width - 24
                                spacing: 12

                                Column {
                                    width: parent.width - actionColumn.width - 12
                                    spacing: 3
                                    Row {
                                        spacing: 8
                                        NBadge {
                                            text: modelData.kind === "direct" ? "Direct OpenXR"
                                                  : (modelData.kind === "stereo" ? "Stereo"
                                                     : (modelData.kind === "monitor" ? "Display"
                                                        : (modelData.kind === "test" ? "Diagnostic"
                                                           : (modelData.kind === "window" ? "Window" : "VR mirror"))))
                                            tint: modelData.available ? Theme.cyan : Theme.textFaint
                                        }
                                        NBadge {
                                            visible: modelData.selected === true
                                            text: "Selected"
                                            tint: Theme.accentHi
                                        }
                                        NBadge {
                                            visible: modelData.suggested === true
                                            text: "Suggested"
                                            tint: Theme.success
                                        }
                                        NBadge {
                                            visible: modelData.kind === "direct" || modelData.kind === "stereo"
                                            text: "Unsupported"
                                            tint: Theme.warning
                                        }
                                    }
                                    Text {
                                        text: modelData.name || ""
                                        color: Theme.text
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 13
                                        font.weight: Font.Medium
                                        elide: Text.ElideRight
                                        width: parent.width
                                    }
                                    Text {
                                        width: parent.width
                                        text: (modelData.width && modelData.height ? modelData.width + "x" + modelData.height + "  ·  " : "")
                                              + (modelData.app_name ? modelData.app_name + "  ·  " : "")
                                              + (modelData.note || "")
                                        color: Theme.textFaint
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 11
                                        wrapMode: Text.WordWrap
                                    }
                                }

                                Column {
                                    id: actionColumn
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 120
                                    NButton {
                                        width: parent.width
                                        text: modelData.selected ? "Selected" : "Select"
                                        small: true
                                        variant: modelData.selected ? "soft" : "primary"
                                        enabled: modelData.available === true
                                                 && modelData.kind !== "direct"
                                                 && modelData.kind !== "stereo"
                                                 && !App.recording && !App.streaming
                                        onClicked: App.selectVrSource(modelData.id)
                                    }
                                }
                            }
                        }
                    }
                }

                Text {
                    width: parent.width
                    text: "WiVRn does not create a separate mirror window by itself. The game exposes its own desktop window, or you capture the display. The first window or monitor capture opens the KDE screen sharing picker once; the portal token is reused afterwards."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }

            // ---------------------------------------------------- video settings
            NCard {
                width: parent.width
                title: "VR video settings"
                icon: "video"
                subtitle: App.vrVideo.summary + "  ·  " + App.vrVideo.estimateText

                NRow {
                    label: "Resolution"
                    description: "Output resolution. Custom values are also available in the width and height fields."
                    NPicker {
                        fieldWidth: 220
                        options: ["1080p (1920x1080)", "1440p (2560x1440)", "4K (3840x2160)", "Custom"]
                        values: ["1920x1080", "2560x1440", "3840x2160", "custom"]
                        value: page.resolutionPickerValue()
                        onChosen: function(index) { page.applyResolution(values[index]) }
                    }
                }

                NRow {
                    label: "Custom width and height"
                    description: "Even widths from 320 to 7680 and heights from 240 to 4320."
                    NField {
                        fieldWidth: 84
                        numeric: true
                        text: String(page.vrVideo.width)
                        onEditingFinished: if (parseInt(text) !== page.vrVideo.width) page.vrVideo.width = parseInt(text)
                    }
                    Text { text: "x"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 12 }
                    NField {
                        fieldWidth: 84
                        numeric: true
                        text: String(page.vrVideo.height)
                        onEditingFinished: if (parseInt(text) !== page.vrVideo.height) page.vrVideo.height = parseInt(text)
                    }
                }

                NRow {
                    label: "Frame rate"
                    description: "Headset refresh rate is not recording FPS. A game renders at its own FPS."
                    NPicker {
                        fieldWidth: 140
                        options: ["30 FPS", "60 FPS", "90 FPS", "120 FPS"]
                        values: ["30", "60", "90", "120"]
                        value: String(page.vrVideo.fps)
                        onChosen: function(index) { page.vrVideo.fps = parseInt(values[index]) }
                    }
                }

                NRow {
                    label: "Codec"
                    description: "HEVC gives better quality at the same bitrate. H.264 is more compatible."
                    NPicker {
                        fieldWidth: 160
                        options: ["H.264", "HEVC"]
                        value: String(page.vrVideo.codecIndex)
                        onChosen: function(index) { page.vrVideo.codecIndex = index }
                    }
                }

                NRow {
                    label: "Encoder"
                    description: "Hardware encoding is preferred for VR to keep GPU-to-CPU copies and CPU load low."
                    NPicker {
                        fieldWidth: 160
                        options: ["Auto", "Hardware", "Software"]
                        value: String(page.vrVideo.encoderIndex)
                        onChosen: function(index) { page.vrVideo.encoderIndex = index }
                    }
                }

                NRow {
                    label: "Rate control and bitrate"
                    description: "Quality mode chooses a bitrate automatically. Manual, CBR and VBR use the target bitrate."
                    NPicker {
                        fieldWidth: 140
                        options: ["Quality", "Auto", "Manual", "CBR", "VBR"]
                        value: String(page.vrVideo.modeIndex)
                        onChosen: function(index) { page.vrVideo.modeIndex = index }
                    }
                    NField {
                        fieldWidth: 100
                        numeric: true
                        text: String(page.vrVideo.bitrateKbps)
                        onEditingFinished: page.vrVideo.bitrateKbps = parseInt(text)
                    }
                    Text { text: "kbps"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 11 }
                }

                NRow {
                    label: "Quality"
                    description: "Quality-based encoding target used by the encoder planner."
                    NPicker {
                        fieldWidth: 160
                        options: ["Small files", "Balanced", "High quality", "Maximum"]
                        value: String(page.vrVideo.qualityIndex)
                        onChosen: function(index) { page.vrVideo.qualityIndex = index }
                    }
                }

                NRow {
                    label: "Scaling"
                    description: "Filter used when scaling or upscaling the source to the output resolution."
                    NPicker {
                        fieldWidth: 160
                        options: ["Nearest", "Bilinear", "Bicubic", "Lanczos"]
                        value: String(page.vrVideo.scalingIndex)
                        onChosen: function(index) { page.vrVideo.scalingIndex = index }
                    }
                }

                NRow {
                    label: "10-bit colour"
                    description: "Requires HEVC and a supported 10-bit encoder."
                    NSwitch {
                        checked: page.vrVideo.tenBit
                        enabled: page.vrVideo.tenBitAvailable
                        onToggled: function(value) { page.vrVideo.tenBit = value }
                    }
                }

                NRow {
                    label: "Full colour range"
                    description: "Use full range only when your target player expects it."
                    NSwitch {
                        checked: page.vrVideo.fullRange
                        onToggled: function(value) { page.vrVideo.fullRange = value }
                    }
                }

                NRow {
                    label: "Capture cursor"
                    description: "Include the desktop pointer in mirror capture when the portal supports it."
                    NSwitch {
                        checked: page.vrVideo.recordCursor
                        onToggled: function(value) { page.vrVideo.recordCursor = value }
                    }
                }

                NRow {
                    label: "Crop and aspect ratio"
                    description: "Crop in percent from each edge, then optionally center-crop to an aspect ratio."
                    NField {
                        fieldWidth: 54; numeric: true; text: String(page.vrVideo.cropLeft)
                        onEditingFinished: page.vrVideo.cropLeft = parseInt(text)
                    }
                    NField {
                        fieldWidth: 54; numeric: true; text: String(page.vrVideo.cropTop)
                        onEditingFinished: page.vrVideo.cropTop = parseInt(text)
                    }
                    NField {
                        fieldWidth: 54; numeric: true; text: String(page.vrVideo.cropRight)
                        onEditingFinished: page.vrVideo.cropRight = parseInt(text)
                    }
                    NField {
                        fieldWidth: 54; numeric: true; text: String(page.vrVideo.cropBottom)
                        onEditingFinished: page.vrVideo.cropBottom = parseInt(text)
                    }
                    NPicker {
                        fieldWidth: 120
                        options: ["Source", "16:9", "16:10", "4:3", "1:1", "21:9"]
                        values: ["source", "16:9", "16:10", "4:3", "1:1", "21:9"]
                        value: page.vrVideo.aspectRatio
                        onChosen: function(index) { page.vrVideo.aspectRatio = values[index] }
                    }
                }

                Text {
                    width: parent.width
                    text: "Source resolution is " + page.sourceResolution
                          + ", output resolution is " + vrVideo.width + "x" + vrVideo.height + "."
                          + (page.upscaling ? " The output is upscaled from a smaller source and adds no native 4K detail."
                                             : " Output scaling is verified against the known source size.")
                    color: page.upscaling ? Theme.warning : Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                NRow {
                    label: "Stop on session end"
                    description: "Stop VR recording and streaming when the headset disconnects, the session ends or the game exits."
                    NSwitch {
                        checked: App.vr.stopOnSessionEnd
                        onToggled: function(value) { App.vr.stopOnSessionEnd = value }
                    }
                }
                NRow {
                    label: "Automatic capture recovery"
                    description: "Reopen the mirror window automatically when it disappears and reappears."
                    NSwitch {
                        checked: App.vr.autoRecoverCapture
                        onToggled: function(value) { App.vr.autoRecoverCapture = value }
                    }
                }
            }

            // -------------------------------------------------------- VR audio
            NCard {
                width: parent.width
                title: "VR audio"
                icon: "audio"
                subtitle: "Independent recording and streaming routing through the PipeWire audio engine."

                NRow {
                    label: "VR game audio"
                    description: "Application streams of the running VR game."
                    Column {
                        spacing: 4
                        NCheck {
                            checked: App.vr.gameAudioRecording
                            onToggled: function(value) { App.setVrAudioFlag("game_audio_recording", value) }
                        }
                        Text { text: "Recording"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10 }
                    }
                    Column {
                        spacing: 4
                        NCheck {
                            checked: App.vr.gameAudioStreaming
                            onToggled: function(value) { App.setVrAudioFlag("game_audio_streaming", value) }
                        }
                        Text { text: "Streaming"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10 }
                    }
                }

                NRow {
                    label: "Headset microphone"
                    description: "WiVRn/Monado microphone node. A desktop microphone can stay selected at the same time."
                    Column {
                        spacing: 4
                        NCheck {
                            checked: App.vr.headsetMicRecording
                            onToggled: function(value) { App.setVrAudioFlag("headset_mic_recording", value) }
                        }
                        Text { text: "Recording"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10 }
                    }
                    Column {
                        spacing: 4
                        NCheck {
                            checked: App.vr.headsetMicStreaming
                            onToggled: function(value) { App.setVrAudioFlag("headset_mic_streaming", value) }
                        }
                        Text { text: "Streaming"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10 }
                    }
                }

                NRow {
                    label: "WiVRn virtual speaker"
                    description: "Use the WiVRn/Monado output sink for game audio. App streams replace the sink monitor when they are present, so audio is not captured twice."
                    Column {
                        spacing: 4
                        NCheck {
                            checked: App.vr.virtualSpeakerRecording
                            onToggled: function(value) { App.setVrAudioFlag("virtual_speaker_recording", value) }
                        }
                        Text { text: "Recording"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10 }
                    }
                    Column {
                        spacing: 4
                        NCheck {
                            checked: App.vr.virtualSpeakerStreaming
                            onToggled: function(value) { App.setVrAudioFlag("virtual_speaker_streaming", value) }
                        }
                        Text { text: "Streaming"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10 }
                    }
                }

                Column {
                    width: parent.width
                    spacing: 8
                    Repeater {
                        model: App.vrAudioDevices
                        Rectangle {
                            width: parent.width
                            height: deviceCol.implicitHeight + 16
                            radius: Theme.radiusSm
                            color: Theme.surfaceAlt
                            border.width: 1
                            border.color: modelData.vr_related ? Theme.borderStrong : Theme.border
                            Column {
                                id: deviceCol
                                x: 12
                                y: 8
                                width: parent.width - 24
                                spacing: 3
                                Row {
                                    spacing: 8
                                    NBadge {
                                        text: page.roleLabel(modelData.role)
                                        tint: modelData.vr_related ? Theme.cyan : Theme.textDim
                                    }
                                    NBadge {
                                        visible: modelData.available === false
                                        text: modelData.node ? "Disconnected" : "Not present"
                                        tint: Theme.warning
                                    }
                                }
                                Text {
                                    text: modelData.name || modelData.node || ""
                                    color: Theme.text
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    width: parent.width
                                }
                                Text {
                                    width: parent.width
                                    text: "Recording: " + (modelData.recording_routing || "Excluded")
                                          + "   ·   Streaming: " + (modelData.streaming_routing || "Excluded")
                                    color: Theme.textFaint
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 11
                                    wrapMode: Text.WordWrap
                                }
                                Text {
                                    visible: !!modelData.note
                                    width: parent.width
                                    text: modelData.note || ""
                                    color: Theme.warning
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 10
                                    wrapMode: Text.WordWrap
                                }
                            }
                        }
                    }
                }

                NButton {
                    text: "Open full audio mixer"
                    icon: "audio"
                    small: true
                    variant: "ghost"
                    onClicked: {
                        Nav.page = 2
                        Nav.audioTab = 0
                    }
                }
            }

            // ------------------------------------------------------ VR profiles
            NCard {
                width: parent.width
                title: "VR profiles"
                icon: "film"
                subtitle: "Built-in profiles and user profiles. A profile can be matched to a game by application, process or executable name."

                Column {
                    width: parent.width
                    spacing: 8
                    Repeater {
                        model: App.vrProfiles
                        Rectangle {
                            width: parent.width
                            height: profRow.implicitHeight + 20
                            radius: Theme.radiusSm
                            color: modelData.active ? "#1B2233" : Theme.surfaceAlt
                            border.width: 1
                            border.color: modelData.active ? Theme.accent : Theme.border
                            Row {
                                id: profRow
                                x: 12
                                y: 10
                                width: parent.width - 24
                                spacing: 12
                                Column {
                                    width: parent.width - profActions.width - 12
                                    spacing: 3
                                    Row {
                                        spacing: 8
                                        NBadge {
                                            visible: modelData.active === true
                                            text: "Active"
                                            tint: Theme.accentHi
                                        }
                                        NBadge {
                                            visible: modelData.builtin === true
                                            text: "Built-in"
                                            tint: Theme.textDim
                                        }
                                        NBadge {
                                            visible: !!modelData.application && modelData.application !== ""
                                            text: "Game: " + (modelData.application || "")
                                            tint: modelData.application_running ? Theme.success : Theme.cyan
                                        }
                                    }
                                    Text {
                                        text: modelData.name || ""
                                        color: Theme.text
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 13
                                        font.weight: Font.Medium
                                    }
                                    Text {
                                        width: parent.width
                                        text: modelData.summary + (modelData.note ? "  ·  " + modelData.note : "")
                                        color: Theme.textFaint
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 11
                                        wrapMode: Text.WordWrap
                                    }
                                }
                                Row {
                                    id: profActions
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 8
                                    NButton {
                                        text: "Activate"
                                        small: true
                                        enabled: modelData.active !== true && !App.recording && !App.streaming
                                        onClicked: App.activateVrProfileById(modelData.id)
                                    }
                                    NButton {
                                        visible: modelData.builtin !== true
                                        text: "Delete"
                                        small: true
                                        variant: "danger"
                                        onClicked: App.deleteVrProfileById(modelData.id)
                                    }
                                }
                            }
                        }
                    }
                }

                Rectangle { width: parent.width; height: 1; color: Theme.border }

                NRow {
                    label: "Save current VR configuration"
                    description: "Stores the current VR video settings. Add a game name to apply it automatically when that game starts."
                    NField {
                        fieldWidth: 170
                        placeholderText: "Profile name"
                        text: page.profileNameInput
                        onTextChanged: page.profileNameInput = text
                    }
                    NField {
                        fieldWidth: 170
                        placeholderText: "Game name (optional)"
                        text: page.profileAppInput
                        onTextChanged: page.profileAppInput = text
                    }
                    NButton {
                        text: "Save profile"
                        icon: "save"
                        small: true
                        variant: "primary"
                        enabled: page.profileNameInput.trim() !== ""
                        onClicked: {
                            if (App.saveCurrentVrProfile(page.profileNameInput, page.profileAppInput)) {
                                page.profileNameInput = ""
                                page.profileAppInput = ""
                            }
                        }
                    }
                }
            }
        }

        // ------------------------------------------------------- right column
        Column {
            width: 380
            spacing: 16

            NCard {
                width: parent.width
                title: "VR controls"
                icon: "record"
                subtitle: "The same actions are available in the gaming overlay."

                NRow {
                    label: "Enable VR mode"
                    description: "Use the VR source, VR video profile and VR audio routing. Turn this off to record the desktop configuration."
                    NSwitch {
                        checked: App.vr.enabled
                        onToggled: function(value) { App.vr.enabled = value }
                    }
                }
                NRow {
                    label: "Switch automatically during VR sessions"
                    description: "Use VR settings when a VR session starts and return to desktop settings when it ends."
                    NSwitch {
                        checked: App.vr.autoSwitch
                        enabled: App.vr.enabled
                        onToggled: function(value) { App.vr.autoSwitch = value }
                    }
                }
                NButton {
                    text: "Use desktop recording"
                    icon: "monitor"
                    small: true
                    variant: "ghost"
                    visible: App.vr.enabled || App.vrMode
                    onClicked: App.vr.enabled = false
                }

                Grid {
                    width: parent.width
                    columns: 2
                    spacing: 10
                    NStat { width: (parent.width - 10) / 2; label: "Capture FPS"; value: App.previewActive ? Math.round(page.captureInfo.captured_fps || 0) + "" : "--"; valueColor: Theme.cyan }
                    NStat { width: (parent.width - 10) / 2; label: "Recording FPS"; value: App.recording ? App.recordingFps : "--" }
                    NStat { width: (parent.width - 10) / 2; label: "Streaming FPS"; value: App.streaming ? String(Math.round(page.perf.streaming_fps || 0)) : "--" }
                    NStat { width: (parent.width - 10) / 2; label: "Dropped capture"; value: String(page.perf.dropped_capture_frames || 0); valueColor: (page.perf.dropped_capture_frames || 0) > 0 ? Theme.warning : Theme.text }
                }

                Row {
                    spacing: 10
                    NButton {
                        text: App.previewActive ? "Stop capture" : "Start VR capture"
                        icon: App.previewActive ? "stop" : "record"
                        small: true
                        variant: "primary"
                        enabled: !App.recording && !App.streaming
                        onClicked: {
                            if (App.previewActive) App.stopVrCapture()
                            else App.startVrCapture()
                        }
                    }
                    NButton {
                        text: App.recording ? "Stop recording" : "Record VR"
                        icon: "record"
                        small: true
                        variant: App.recording ? "danger" : "soft"
                        onClicked: {
                            if (App.recording) App.stopVrRecording()
                            else App.startVrRecording()
                        }
                    }
                }
                Row {
                    spacing: 10
                    NButton {
                        text: App.streaming ? "Stop streaming" : "Stream VR"
                        icon: "stream"
                        small: true
                        variant: App.streaming ? "danger" : "soft"
                        onClicked: {
                            if (App.streaming) App.stopVrStreaming()
                            else App.startVrStreaming()
                        }
                    }
                    NButton {
                        text: "Refresh sources"
                        icon: "search"
                        small: true
                        variant: "ghost"
                        onClicked: App.refreshVrSources()
                    }
                }
            }

            NCard {
                width: parent.width
                title: "VR performance"
                icon: "activity"
                subtitle: "VR rendering performance and recorder performance are reported separately."

                Grid {
                    width: parent.width
                    columns: 2
                    spacing: 10
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "VR game FPS"
                        value: page.perf.vr_application_fps && page.perf.vr_application_fps.available
                               ? Math.round(page.perf.vr_application_fps.value) + "" : "n/a"
                        hint: page.perf.vr_application_fps && page.perf.vr_application_fps.available
                              ? "runtime report" : "not exposed"
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "Headset refresh"
                        value: page.perf.headset_refresh_rate > 0
                               ? Math.round(page.perf.headset_refresh_rate) + " Hz" : "n/a"
                        hint: "not recording FPS"
                        valueColor: Theme.textDim
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "VR capture FPS"
                        value: App.previewActive ? (Math.round(page.perf.vr_capture_fps || 0) + "") : "--"
                        valueColor: Theme.cyan
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "Encoder lag"
                        value: (page.perf.encoder_lag_frames || 0) + " frames"
                        valueColor: (page.perf.encoder_lag_frames || 0) > 5 ? Theme.warning : Theme.text
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "GPU"
                        value: page.perf.gpu_available ? (page.perf.gpu_percent + "%") : "n/a"
                        hint: page.perf.gpu_available ? ("encoder " + page.perf.gpu_encoder_percent + "%") : ""
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "CPU"
                        value: Math.round(page.perf.cpu_percent || 0) + "%"
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "Capture latency"
                        value: page.captureInfo.capture_latency_ms > 0
                               ? Math.round(page.captureInfo.capture_latency_ms) + " ms" : "--"
                    }
                    NStat {
                        width: (parent.width - 10) / 2
                        label: "GPU memory"
                        value: page.perf.gpu_available
                               ? (Math.round(page.perf.gpu_memory_used_mb / 1024 * 10) / 10) + " / "
                                 + (Math.round(page.perf.gpu_memory_total_mb / 1024 * 10) / 10) + " GB" : "n/a"
                    }
                }

                Repeater {
                    model: page.perf.warnings ? page.perf.warnings : []
                    Text {
                        width: parent.width
                        text: "Warning: " + modelData
                        color: Theme.warning
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                }

                Text {
                    width: parent.width
                    text: page.perf.vr_application_fps ? (page.perf.vr_application_fps.note || "") : ""
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                }
            }

            NCard {
                width: parent.width
                title: "Direct headset capture"
                icon: "spark"
                NBadge {
                    text: page.statusMap.eye_buffer_status === "unsupported" ? "Unsupported" : (page.statusMap.eye_buffer_supported ? "Supported" : "Not available")
                    tint: page.statusMap.eye_buffer_supported ? Theme.success : Theme.warning
                }
                Text {
                    width: parent.width
                    text: page.statusMap.eye_buffer_note || App.eyeBufferNote
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                Rectangle { width: parent.width; height: 1; color: Theme.border }
                Text {
                    width: parent.width
                    text: "Mode B (direct OpenXR eye buffers) and Mode C (stereo / separate eyes) stay disabled. No documented external API on WiVRn/Monado exposes the game's eye textures, and Nebula does not inject a Vulkan layer into VR games. Desktop mirror capture remains fully functional."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }

            NCard {
                width: parent.width
                title: "VR diagnostics"
                icon: "settings"
                subtitle: "Runtime, WiVRn, mirror window, portal and overlay checks."

                Column {
                    width: parent.width
                    spacing: 7
                    Repeater {
                        model: page.diagMap && page.diagMap.checks ? page.diagMap.checks : []
                        Row {
                            width: parent.width
                            spacing: 8
                            Rectangle {
                                width: 7
                                height: 7
                                radius: 4
                                anchors.verticalCenter: parent.verticalCenter
                                color: page.checkColor(modelData.status)
                            }
                            Column {
                                width: parent.width - 15
                                spacing: 1
                                Text {
                                    text: modelData.label || modelData.id || ""
                                    color: Theme.text
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                }
                                Text {
                                    width: parent.width
                                    text: modelData.detail || ""
                                    color: Theme.textFaint
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 10
                                    wrapMode: Text.WordWrap
                                }
                            }
                        }
                    }
                }

                Repeater {
                    model: page.diagMap && page.diagMap.issues ? page.diagMap.issues : []
                    Text {
                        width: parent.width
                        text: "Issue: " + modelData
                        color: Theme.warning
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                }

                NButton {
                    text: "Refresh diagnostics"
                    icon: "search"
                    small: true
                    variant: "soft"
                    onClicked: App.refreshVrSources()
                }
            }

            NCard {
                width: parent.width
                title: "WiVRn details"
                icon: "info"
                subtitle: "Read-only information from the documented D-Bus service."

                Text {
                    width: parent.width
                    text: {
                        var w = page.statusMap.wivrn || {}
                        var lines = []
                        lines.push("Installed: " + (w.installed ? "yes" : "no"))
                        lines.push("Server running: " + (w.server_running ? "yes" : "no"))
                        lines.push("D-Bus service: " + (w.dbus_service ? "ready" : "not registered"))
                        lines.push("Headset: " + (w.headset_connected ? (w.headset_name || "connected") : "disconnected"))
                        lines.push("Session: " + (w.session_running ? "running" : "idle"))
                        lines.push("System: " + (w.system_name || "unknown"))
                        if (w.version) lines.push("Version: " + w.version)
                        if (w.available_refresh_rates && w.available_refresh_rates.length > 0)
                            lines.push("Available refresh: " + w.available_refresh_rates.join(", ") + " Hz")
                        if (w.supported_codecs && w.supported_codecs.length > 0)
                            lines.push("Codecs: " + w.supported_codecs.join(", "))
                        if (w.log_path) lines.push("Log: " + w.log_path)
                        lines.push("Wired and wireless connections are detected the same way. Nebula never changes WiVRn configuration or restarts the server.")
                        return lines.join("\n")
                    }
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    lineHeight: 1.15
                }

                Text {
                    width: parent.width
                    visible: page.statusMap.wivrn && page.statusMap.wivrn.log_summary
                             && page.statusMap.wivrn.log_summary.length > 0
                    text: page.statusMap.wivrn && page.statusMap.wivrn.log_summary
                          ? page.statusMap.wivrn.log_summary.join("\n") : ""
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                }
            }

            NCard {
                width: parent.width
                title: "Setup notes"
                icon: "info"
                Text {
                    width: parent.width
                    text: "1. Start WiVRn (or another OpenXR runtime) and the VR game.\n"
                        + "2. Nebula detects the runtime, headset, session, game process and desktop window automatically.\n"
                        + "3. Select the detected mirror window, a display, or the diagnostic test pattern.\n"
                        + "4. Click Record VR. The first window capture opens the KDE screen sharing picker once.\n"
                        + "5. Streaming stays independent: set its own resolution, FPS, codec and audio mix."
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    lineHeight: 1.2
                }
                Rectangle { width: parent.width; height: 1; color: Theme.border }
                Text {
                    width: parent.width
                    text: "VR video settings apply to recording. Streaming keeps using its own video settings. A headset refresh rate is never reported as recording FPS."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
