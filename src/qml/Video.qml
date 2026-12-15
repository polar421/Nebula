import QtQuick

NPage {
    id: page
    title: "Recording"
    subtitle: "Recording-only video settings. Streaming has its own page and is never changed here."

    property int tab: Nav.videoTab
    property var profile: tab === 0 ? App.recordingVideo : App.vrVideo
    property string warningText: ""
    property int estimateMinutes: 60
    property string estimateLine: ""

    function isStandardResolution(w, h) {
        return (w === 1280 && h === 720) || (w === 1920 && h === 1080)
            || (w === 2560 && h === 1440) || (w === 3840 && h === 2160)
    }

    function resolutionIndex() {
        if (profile.width === 1280 && profile.height === 720) return 0
        if (profile.width === 1920 && profile.height === 1080) return 1
        if (profile.width === 2560 && profile.height === 1440) return 2
        if (profile.width === 3840 && profile.height === 2160) return 3
        return 4
    }

    function checkConfig(w, h, fps) {
        if (w < 320 || h < 240 || w > 7680 || h > 4320)
            return "Output must be between 320x240 and 7680x4320."
        if (profile.codecIndex === 0 && w > 4096)
            return "H.264 stops at 4096 px wide. Use HEVC or a smaller width."
        if (fps >= 120 && w >= 3840 && !App.caps.hevc_4k120)
            return "4K 120 FPS needs NVENC HEVC. This machine cannot encode it."
        if (fps < 1 || fps > 240)
            return "Frame rate must be between 1 and 240 FPS."
        if (App.captureFps > 1 && fps > App.captureFps + 1)
            return "The capture runs at " + Math.round(App.captureFps)
                   + " FPS. The requested " + fps + " FPS repeats frames."
        return ""
    }

    function applyResolution(w, h) {
        var problem = checkConfig(w, h, profile.fps)
        if (problem !== "") {
            warningText = problem
            return
        }
        warningText = ""
        profile.setResolution(w, h)
    }

    function applyFps(fps) {
        var problem = checkConfig(profile.width, profile.height, fps)
        if (problem !== "") {
            warningText = problem
            return
        }
        warningText = ""
        profile.fps = fps
    }

    function updateEstimate() {
        estimateLine = profile.estimateForMinutes(estimateMinutes)
    }

    onProfileChanged: updateEstimate()
    onEstimateMinutesChanged: updateEstimate()
    Component.onCompleted: updateEstimate()

    Connections {
        target: page.profile
        function onChanged() { page.updateEstimate() }
    }

    NSegmented {
        model: ["Recording", "VR"]
        currentIndex: page.tab
        onActivated: function(index) {
            page.tab = index
            Nav.videoTab = index
            page.warningText = ""
        }
    }

    Rectangle {
        visible: App.recording
        width: parent.width
        height: 46
        radius: Theme.radiusSm
        color: Theme.accentSoft
        border.width: 1
        border.color: Theme.accent

        Text {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 14
            verticalAlignment: Text.AlignVCenter
            text: "Changes apply to the next recording. The active recording keeps its settings."
            color: Theme.text
            font.family: Theme.fontFamily
            font.pixelSize: 12
            wrapMode: Text.WordWrap
        }
    }

    Rectangle {
        visible: page.warningText !== ""
        width: parent.width
        height: warningLabel.implicitHeight + 22
        radius: Theme.radiusSm
        color: "#2A2110"
        border.width: 1
        border.color: "#5A4A1A"

        Text {
            id: warningLabel
            anchors.fill: parent
            anchors.margins: 11
            text: page.warningText
            color: Theme.warning
            font.family: Theme.fontFamily
            font.pixelSize: 12
            wrapMode: Text.WordWrap
        }
    }

    Row {
        width: parent.width
        spacing: 16

        Column {
            width: parent.width - 340 - 16
            spacing: 16

            NCard {
                width: parent.width
                title: "Resolution and frame rate"
                icon: "monitor"

                NRow {
                    label: "Output resolution"
                    description: "The encoder scales the capture to this size"
                    NSegmented {
                        model: ["720p", "1080p", "1440p", "4K", "Custom"]
                        currentIndex: page.resolutionIndex()
                        onActivated: function(index) {
                            if (index === 0) page.applyResolution(1280, 720)
                            else if (index === 1) page.applyResolution(1920, 1080)
                            else if (index === 2) page.applyResolution(2560, 1440)
                            else if (index === 3) page.applyResolution(3840, 2160)
                        }
                    }
                }

                NRow {
                    visible: page.resolutionIndex() === 4
                    label: "Custom size"
                    description: "Width and height in pixels, even numbers"
                    NField {
                        id: widthField
                        numeric: true
                        fieldWidth: 90
                        text: page.profile.width
                        onEditingFinished: page.applyResolution(parseInt(text), page.profile.height)
                        Binding { target: widthField; property: "text"; value: page.profile.width }
                    }
                    Text { text: "×"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 13; anchors.verticalCenter: parent.verticalCenter }
                    NField {
                        id: heightField
                        numeric: true
                        fieldWidth: 90
                        text: page.profile.height
                        onEditingFinished: page.applyResolution(page.profile.width, parseInt(text))
                        Binding { target: heightField; property: "text"; value: page.profile.height }
                    }
                    Text {
                        text: "H.264 stops at 4096 px wide"
                        visible: page.profile.codecIndex === 0 && page.profile.width > 4096
                        color: Theme.warning
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                NRow {
                    label: "Frame rate"
                    description: "Capture and encode at this rate"
                    NSegmented {
                        model: ["30", "60", "90", "120"]
                        currentIndex: page.profile.fps === 30 ? 0 : page.profile.fps === 60 ? 1 : page.profile.fps === 90 ? 2 : page.profile.fps === 120 ? 3 : -1
                        onActivated: function(index) { page.applyFps([30, 60, 90, 120][index]) }
                    }
                    NBadge { text: page.profile.fps + " FPS"; tint: Theme.textDim }
                    NBadge {
                        visible: App.captureFps > 1
                        text: "capture " + Math.round(App.captureFps) + " FPS"
                        tint: Theme.textFaint
                    }
                }

                NRow {
                    label: "Custom frame rate"
                    description: "Any value from 1 to 240 FPS"
                    NField {
                        id: fpsField
                        numeric: true
                        fieldWidth: 90
                        text: page.profile.fps
                        onEditingFinished: page.applyFps(parseInt(text))
                        Binding { target: fpsField; property: "text"; value: page.profile.fps }
                    }
                    Text {
                        text: "4K 120 FPS needs NVENC HEVC"
                        visible: page.profile.fps >= 120 && page.profile.width >= 3840 && !App.caps.hevc_4k120
                        color: Theme.warning
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }

            NCard {
                width: parent.width
                title: "Encoding"
                icon: "video"

                NRow {
                    label: "Codec"
                    description: "HEVC gives smaller files at the same quality"
                    NSegmented {
                        model: ["H.264", "HEVC"]
                        currentIndex: page.profile.codecIndex
                        onActivated: function(index) {
                            if (index === 0 && page.profile.width > 4096) {
                                page.warningText = "H.264 stops at 4096 px wide. Use HEVC or a smaller width."
                                return
                            }
                            page.warningText = ""
                            page.profile.codecIndex = index
                        }
                    }
                }

                NRow {
                    label: "Encoder"
                    description: "Hardware is faster and leaves the CPU for the game"
                    NSegmented {
                        model: ["Auto", "Hardware", "CPU"]
                        currentIndex: page.profile.encoderIndex
                        onActivated: function(index) { page.profile.encoderIndex = index }
                    }
                    NBadge {
                        text: page.profile.encoderLabel
                        tint: page.profile.hardwareAvailable ? Theme.success : Theme.warning
                    }
                }

                NRow {
                    label: "10-bit colour"
                    description: page.profile.tenBitAvailable
                                 ? "Reduces banding in gradients. HEVC only."
                                 : "Not available: this encoder has no 10-bit mode"
                    NBadge { text: page.profile.colorFormatLabel; tint: Theme.textDim }
                    NSwitch {
                        checked: page.profile.tenBit
                        interactive: page.profile.tenBitAvailable
                        onToggled: function(value) { page.profile.tenBit = value }
                    }
                }

                NRow {
                    label: "Colour format"
                    description: "4:2:0 in 8-bit or 10-bit. 10-bit needs HEVC."
                    NPicker {
                        width: 170
                        enabled: page.profile.tenBitAvailable || page.profile.colorFormatIndex !== 2
                        options: ["Auto", "8-bit 4:2:0", "10-bit 4:2:0"]
                        values: [0, 1, 2]
                        value: String(page.profile.colorFormatIndex)
                        onChosen: function(index) { page.profile.colorFormatIndex = index }
                    }
                }

                NRow {
                    label: "Colour range"
                    description: "Limited (16–235) matches broadcast. Full (0–255) matches the desktop."
                    NSegmented {
                        model: ["Limited", "Full"]
                        currentIndex: page.profile.fullRange ? 1 : 0
                        onActivated: function(index) { page.profile.fullRange = index === 1 }
                    }
                }

                NRow {
                    label: "Scaling"
                    description: "Filter used when the capture size differs from the output"
                    NPicker {
                        width: 190
                        options: ["Nearest", "Bilinear", "Bicubic", "Lanczos"]
                        values: [0, 1, 2, 3]
                        value: String(page.profile.scalingIndex)
                        onChosen: function(index) { page.profile.scalingIndex = index }
                    }
                    NBadge { text: page.profile.scalingLabel; tint: Theme.textDim }
                }

                NRow {
                    label: "Encoder preset"
                    description: "Speed against compression. Auto follows the quality level."
                    NPicker {
                        width: 150
                        options: page.profile.encoderPresetOptions
                        value: page.profile.encoderPreset === "" ? "auto" : page.profile.encoderPreset
                        onChosen: function(index) {
                            page.profile.encoderPreset = page.profile.encoderPresetOptions[index]
                        }
                    }
                }

                NRow {
                    label: "Custom encoder options"
                    description: "Optional safe picture options, for example tune=hq; aq-strength=6"
                    NField {
                        id: optionsField
                        fieldWidth: 260
                        text: page.profile.customOptions
                        placeholderText: "key=value; key=value"
                        onEditingFinished: page.profile.customOptions = text
                        Binding { target: optionsField; property: "text"; value: page.profile.customOptions }
                    }
                }
            }

            NCard {
                width: parent.width
                title: "Rate control"
                icon: "spark"
                subtitle: "Automatic quality keeps the file small. Constant and variable bitrate give a fixed budget."

                NSegmented {
                    width: parent.width
                    stretch: true
                    model: ["Automatic quality", "Constant bitrate", "Variable bitrate"]
                    currentIndex: page.profile.modeIndex === 3 ? 1 : page.profile.modeIndex === 4 || page.profile.modeIndex === 2 ? 2 : 0
                    onActivated: function(index) {
                        page.profile.modeIndex = index === 0 ? 0 : index === 1 ? 3 : 4
                    }
                }

                Row {
                    width: parent.width
                    spacing: 10
                    visible: page.profile.modeIndex !== 3

                    Repeater {
                        model: [
                            { title: "Small files", hint: "CQ 28 · smallest output" },
                            { title: "Balanced", hint: "CQ 23 · recommended" },
                            { title: "High quality", hint: "CQ 19 · best picture" },
                            { title: "Maximum", hint: "CQ 15 · largest files" }
                        ]

                        Rectangle {
                            width: (parent.width - 30) / 4
                            height: 84
                            radius: Theme.radiusSm
                            color: page.profile.qualityIndex === index ? Theme.accentSoft : Theme.surfaceAlt
                            border.width: 1
                            border.color: page.profile.qualityIndex === index ? Theme.accent : Theme.border

                            Column {
                                anchors.centerIn: parent
                                spacing: 4
                                Text {
                                    text: modelData.title
                                    color: Theme.text
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                    anchors.horizontalCenter: parent.horizontalCenter
                                }
                                Text {
                                    text: modelData.hint
                                    color: Theme.textFaint
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 10
                                    anchors.horizontalCenter: parent.horizontalCenter
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    page.profile.applyQualityPreset(index)
                                }
                            }
                        }
                    }
                }

                Column {
                    width: parent.width
                    spacing: 12
                    visible: page.profile.modeIndex === 3

                    NRow {
                        label: "Bitrate"
                        description: "kbit/s. The encoder keeps this rate."
                        NField {
                            id: cbrField
                            numeric: true
                            fieldWidth: 120
                            text: page.profile.bitrateKbps
                            onEditingFinished: page.profile.bitrateKbps = parseInt(text)
                            Binding { target: cbrField; property: "text"; value: page.profile.bitrateKbps }
                        }
                        Text {
                            text: App.formatBytes(page.profile.bitrateKbps * 1000 / 8) + " per second"
                            color: Theme.textFaint
                            font.family: Theme.fontFamily
                            font.pixelSize: 11
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    Row {
                        spacing: 8
                        Text { text: "Presets"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
                        Repeater {
                            model: [6, 12, 25, 50]
                            NButton {
                                text: modelData + " Mbit"
                                small: true
                                variant: "ghost"
                                onClicked: page.profile.bitrateKbps = modelData * 1000
                            }
                        }
                    }

                    NSlider {
                        id: cbrSlider
                        width: parent.width
                        from: 1000
                        to: 100000
                        stepSize: 250
                        onMoved: page.profile.bitrateKbps = value
                        Binding { target: cbrSlider; property: "value"; value: page.profile.bitrateKbps }
                    }
                }

                Column {
                    width: parent.width
                    spacing: 12
                    visible: page.profile.modeIndex === 4 || page.profile.modeIndex === 2

                    NRow {
                        label: "Target bitrate"
                        description: "kbit/s. The average the encoder aims for."
                        NField {
                            id: vbrTargetField
                            numeric: true
                            fieldWidth: 120
                            text: page.profile.bitrateKbps
                            onEditingFinished: page.profile.bitrateKbps = parseInt(text)
                            Binding { target: vbrTargetField; property: "text"; value: page.profile.bitrateKbps }
                        }
                    }

                    NRow {
                        label: "Maximum bitrate"
                        description: "kbit/s. 0 derives a ceiling from the target."
                        NField {
                            id: vbrMaxField
                            numeric: true
                            fieldWidth: 120
                            text: page.profile.maxBitrateKbps
                            onEditingFinished: page.profile.maxBitrateKbps = parseInt(text)
                            Binding { target: vbrMaxField; property: "text"; value: page.profile.maxBitrateKbps }
                        }
                    }

                    NRow {
                        label: "Minimum bitrate"
                        description: "kbit/s. 0 derives a floor from the target."
                        NField {
                            id: vbrMinField
                            numeric: true
                            fieldWidth: 120
                            text: page.profile.minBitrateKbps
                            onEditingFinished: page.profile.minBitrateKbps = parseInt(text)
                            Binding { target: vbrMinField; property: "text"; value: page.profile.minBitrateKbps }
                        }
                    }

                    NSlider {
                        id: vbrSlider
                        width: parent.width
                        from: 1000
                        to: 120000
                        stepSize: 250
                        onMoved: page.profile.bitrateKbps = value
                        Binding { target: vbrSlider; property: "value"; value: page.profile.bitrateKbps }
                    }
                }
            }

            NCard {
                width: parent.width
                visible: page.tab === 0
                title: "Recording presets"
                icon: "library"
                subtitle: "Built-in presets are fixed. Save a copy to change one."

                Column {
                    width: parent.width
                    spacing: 10

                    Repeater {
                        model: App.videoPresets

                        Rectangle {
                            width: parent.width
                            height: 58
                            radius: Theme.radiusSm
                            color: Theme.surfaceAlt
                            border.width: 1
                            border.color: Theme.border

                            Row {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 10
                                spacing: 10

                                Column {
                                    width: parent.width - 170
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 2
                                    Text {
                                        text: modelData.name
                                        color: Theme.text
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                        width: parent.width
                                    }
                                    Text {
                                        text: modelData.width + "x" + modelData.height + " · "
                                              + modelData.fps + " FPS · " + modelData.codec + " · " + modelData.mode
                                        color: Theme.textFaint
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 10
                                        elide: Text.ElideRight
                                        width: parent.width
                                    }
                                }

                                NBadge {
                                    text: modelData.builtin ? "built-in" : "custom"
                                    tint: modelData.builtin ? Theme.textDim : Theme.cyan
                                    anchors.verticalCenter: parent.verticalCenter
                                }

                                NButton {
                                    text: "Apply"
                                    small: true
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: App.applyVideoPreset(modelData.id)
                                }

                                NButton {
                                    visible: !modelData.builtin
                                    text: "Delete"
                                    small: true
                                    variant: "ghost"
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: App.deleteVideoPreset(modelData.id)
                                }
                            }
                        }
                    }
                }

                Row {
                    width: parent.width
                    spacing: 8
                    NField {
                        id: presetNameField
                        width: parent.width - 190
                        fieldWidth: parent.width - 190
                        placeholderText: "New preset name"
                    }
                    NButton {
                        text: "Save current as preset"
                        small: true
                        variant: "soft"
                        onClicked: {
                            App.saveVideoPreset(presetNameField.text)
                            presetNameField.text = ""
                        }
                    }
                }
            }

            NCard {
                width: parent.width
                title: "Colour and timing"
                icon: "settings"

                NRow {
                    label: "Record the cursor"
                    description: "Include the pointer in the capture"
                    NSwitch {
                        checked: page.profile.recordCursor
                        onToggled: function(value) { page.profile.recordCursor = value }
                    }
                }

                NRow {
                    label: "Keyframe interval"
                    description: page.profile.keyframeSeconds + " second(s)"
                    NSlider {
                        id: keySlider
                        width: 240
                        from: 1
                        to: 10
                        stepSize: 1
                        onMoved: page.profile.keyframeSeconds = value
                        Binding { target: keySlider; property: "value"; value: page.profile.keyframeSeconds }
                    }
                }

                NRow {
                    visible: page.tab === 0
                    label: "Split files at"
                    description: "Megabytes. 0 disables the limit."
                    NField {
                        id: capField
                        numeric: true
                        fieldWidth: 110
                        text: page.profile.maxFileSizeMb
                        onEditingFinished: page.profile.maxFileSizeMb = parseInt(text)
                        Binding { target: capField; property: "text"; value: page.profile.maxFileSizeMb }
                    }
                }
            }
        }

        Column {
            width: 340
            spacing: 16

            NCard {
                width: parent.width
                title: "Size estimator"
                icon: "clock"

                Text {
                    text: page.estimateLine
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 26
                    font.weight: Font.DemiBold
                    wrapMode: Text.WordWrap
                    width: parent.width
                }

                NRow {
                    label: "Duration"
                    description: "Minutes"
                    NField {
                        id: minutesField
                        numeric: true
                        fieldWidth: 80
                        text: page.estimateMinutes
                        onEditingFinished: page.estimateMinutes = Math.max(1, parseInt(text))
                        Binding { target: minutesField; property: "text"; value: page.estimateMinutes }
                    }
                }

                Rectangle { width: parent.width; height: 1; color: Theme.border }
                NRow {
                    label: "Target"
                    Text {
                        text: page.profile.targetBitrateText
                        color: Theme.cyan
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                    }
                }
                NRow {
                    label: "Mode"
                    Text {
                        text: page.profile.modeLabel
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                    }
                }
                NRow {
                    label: "Encoder"
                    Text {
                        text: page.profile.encoderLabel
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                    }
                }
                Text {
                    text: page.profile.estimateNote
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
                Text {
                    text: "Quality and variable bitrate modes are estimates, not guaranteed file sizes."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }

            NCard {
                width: parent.width
                title: "Summary"
                icon: "check"

                Text {
                    text: page.profile.summary
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 13
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
                Text {
                    text: page.tab === 0 ? "Used when you record the desktop or a window. Streaming settings are separate."
                        : "Used when the VR profile is active and the mirror is captured."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
                Rectangle { width: parent.width; height: 1; color: Theme.border }
                NStat { width: parent.width; label: "Colour"; value: page.profile.colorFormatLabel; hint: page.profile.fullRange ? "full range" : "limited range" }
                NStat { width: parent.width; label: "Scaling"; value: page.profile.scalingLabel }
                NStat { width: parent.width; label: "Preset"; value: page.profile.encoderPreset === "" ? "Auto" : page.profile.encoderPreset }
                NStat { width: parent.width; label: "Cursor"; value: page.profile.recordCursor ? "Recorded" : "Hidden" }
            }

            NCard {
                width: parent.width
                title: "Hardware limits"
                icon: "gpu"
                Text {
                    text: App.caps.gpu ? App.caps.gpu : "Detecting GPU…"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                }
                Text {
                    text: App.caps.note ? App.caps.note : ""
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
                Text {
                    text: "Not every system can record 4K at 120 FPS. Nebula reports what the encoder can open."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }
        }
    }
}
