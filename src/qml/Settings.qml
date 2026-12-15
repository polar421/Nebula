import QtQuick
import QtQuick.Dialogs

NPage {
    id: page
    title: "Settings"
    subtitle: "Output, storage, performance and diagnostics. Everything is saved automatically."

    FolderDialog {
        id: folderDialog
        title: "Choose the recordings folder"
        onAccepted: App.general.recordingsDir = selectedFolder.toString().replace("file://", "")
    }

    FolderDialog {
        id: screenshotDialog
        title: "Choose the screenshot folder"
        onAccepted: App.general.screenshotsDir = selectedFolder.toString().replace("file://", "")
    }

    property string overlayError: ""

    NCard {
        width: parent.width
        title: "Overlay & Hotkeys"
        subtitle: "Press the overlay key while another application or game has focus."
        icon: "monitor"

        Row {
            width: parent.width
            spacing: 24

            Column {
                width: (parent.width - 24) / 2
                spacing: 12

                NRow {
                    label: "Toggle overlay"
                    description: "Open and close the gaming overlay"
                    HotkeyField {
                        actionId: "toggle_overlay"
                        sequence: App.overlayToggleShortcut
                        onCaptured: function(seq) {
                            var error = App.setOverlayShortcut("toggle_overlay", seq)
                            page.overlayError = error
                        }
                    }
                    NButton {
                        text: "Reset"
                        small: true
                        variant: "ghost"
                        onClicked: {
                            page.overlayError = App.resetOverlayShortcut("toggle_overlay")
                        }
                    }
                }

                NRow {
                    label: "Start / stop recording"
                    description: "Works while recording and in games"
                    HotkeyField {
                        actionId: "toggle_recording"
                        sequence: App.overlayRecordShortcut
                        onCaptured: function(seq) {
                            page.overlayError = App.setOverlayShortcut("toggle_recording", seq)
                        }
                    }
                    NButton {
                        text: "Reset"
                        small: true
                        variant: "ghost"
                        onClicked: {
                            page.overlayError = App.resetOverlayShortcut("toggle_recording")
                        }
                    }
                }

                NRow {
                    label: "Start / stop streaming"
                    description: "Independent from the recording hotkey"
                    HotkeyField {
                        actionId: "toggle_streaming"
                        sequence: App.overlayStreamShortcut
                        onCaptured: function(seq) {
                            page.overlayError = App.setOverlayShortcut("toggle_streaming", seq)
                        }
                    }
                    NButton {
                        text: "Reset"
                        small: true
                        variant: "ghost"
                        onClicked: {
                            page.overlayError = App.resetOverlayShortcut("toggle_streaming")
                        }
                    }
                }

                NRow {
                    label: "Screenshot"
                    description: "Save the selected capture source as a PNG"
                    HotkeyField {
                        actionId: "screenshot"
                        sequence: App.overlayScreenshotShortcut
                        onCaptured: function(seq) {
                            page.overlayError = App.setOverlayShortcut("screenshot", seq)
                        }
                    }
                    NButton {
                        text: "Reset"
                        small: true
                        variant: "ghost"
                        onClicked: {
                            page.overlayError = App.resetOverlayShortcut("screenshot")
                        }
                    }
                }

                NRow {
                    label: "Instant replay"
                    description: "Available when the replay buffer is implemented"
                    NBadge { text: "Unavailable"; tint: Theme.warning }
                }

                Text {
                    visible: page.overlayError !== ""
                    text: page.overlayError
                    color: Theme.warning
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }

            Column {
                width: (parent.width - 24) / 2
                spacing: 12

                NRow {
                    label: "Enable the overlay"
                    description: "Keep the window ready in the background"
                    NSwitch {
                        checked: App.overlayEnabled
                        onToggled: function(value) { App.setOverlayEnabled(value) }
                    }
                }

                NRow {
                    label: "Overlay display"
                    description: "The overlay opens only on this monitor"
                    NPicker {
                        width: 340
                        options: App.overlayDisplayLabels
                        values: App.overlayDisplayIds
                        value: App.overlayDisplayId
                        onChosen: function(index) {
                            App.setOverlayDisplay(App.overlayDisplayIds[index])
                        }
                    }
                }

                Text {
                    text: App.overlayDisplayStatusText
                    color: App.overlayDisplayAvailable ? Theme.textFaint : Theme.warning
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }

                Item {
                    id: displayPreview
                    width: parent.width
                    height: 126

                    readonly property var displays: App.overlayDisplays
                    readonly property real minX: minValue("x")
                    readonly property real minY: minValue("y")
                    readonly property real spanW: Math.max(1, maxEnd("x", "width") - minX)
                    readonly property real spanH: Math.max(1, maxEnd("y", "height") - minY)

                    function minValue(key) {
                        var v = displays
                        if (!v || v.length === 0) return 0
                        var m = v[0][key]
                        for (var i = 1; i < v.length; ++i)
                            if (v[i][key] < m) m = v[i][key]
                        return m
                    }
                    function maxEnd(posKey, sizeKey) {
                        var v = displays
                        if (!v || v.length === 0) return 1
                        var m = v[0][posKey] + v[0][sizeKey]
                        for (var i = 1; i < v.length; ++i)
                            m = Math.max(m, v[i][posKey] + v[i][sizeKey])
                        return m
                    }

                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.radiusSm
                        color: Theme.surfaceAlt
                        border.width: 1
                        border.color: Theme.border
                    }

                    Item {
                        id: previewMap
                        anchors.fill: parent
                        anchors.margins: 12
                        property real fit: Math.max(0.0001,
                                                    Math.min(width / displayPreview.spanW,
                                                             height / displayPreview.spanH))

                        Repeater {
                            model: displayPreview.displays

                            Rectangle {
                                id: previewTile
                                property var d: modelData
                                x: (d.x - displayPreview.minX) * previewMap.fit
                                   + (previewMap.width - displayPreview.spanW * previewMap.fit) / 2
                                y: (d.y - displayPreview.minY) * previewMap.fit
                                   + (previewMap.height - displayPreview.spanH * previewMap.fit) / 2
                                width: Math.max(46, d.width * previewMap.fit)
                                height: Math.max(30, d.height * previewMap.fit)
                                radius: 6
                                color: d.selected ? Theme.accentSoft : "#171D28"
                                border.width: d.selected ? 2 : 1
                                border.color: d.selected ? Theme.accent : Theme.border

                                Text {
                                    visible: previewTile.d.primary
                                    text: "PRIMARY"
                                    color: Theme.accent
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 7
                                    font.letterSpacing: 0.8
                                    anchors.top: parent.top
                                    anchors.left: parent.left
                                    anchors.margins: 4
                                }

                                Column {
                                    anchors.centerIn: parent
                                    spacing: 2
                                    Text {
                                        text: previewTile.d.short_label
                                        color: previewTile.d.selected ? Theme.text : Theme.textDim
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 10
                                        font.weight: Font.DemiBold
                                        anchors.horizontalCenter: parent.horizontalCenter
                                    }
                                    Text {
                                        text: previewTile.d.resolution + " @ " + previewTile.d.refresh_text
                                        color: Theme.textFaint
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 9
                                        anchors.horizontalCenter: parent.horizontalCenter
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: App.setOverlayDisplay(previewTile.d.id)
                                }
                            }
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: displayPreview.displays.length === 0
                        text: "No displays detected"
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                    }
                }

                NRow {
                    label: "Test the position"
                    description: "Open a test overlay on the selected display"
                    NButton {
                        text: "Test overlay"
                        small: true
                        variant: "soft"
                        enabled: App.overlayDisplayAvailable
                        onClicked: App.testOverlayDisplay()
                    }
                }

                NRow {
                    label: "Dim the background"
                    description: App.overlayDimOpacity + "% black"
                    NSlider {
                        width: 220
                        from: 20
                        to: 100
                        stepSize: 1
                        value: App.overlayDimOpacity
                        onValueChanged: {
                            var v = Math.round(value)
                            if (v !== App.overlayDimOpacity)
                                App.setOverlayDimOpacity(v)
                        }
                    }
                }

                NRow {
                    label: "Overlay scale"
                    description: App.overlayScale + "% of the base layout"
                    NSlider {
                        width: 220
                        from: 80
                        to: 125
                        stepSize: 1
                        value: App.overlayScale
                        onValueChanged: {
                            var v = Math.round(value)
                            if (v !== App.overlayScale)
                                App.setOverlayScale(v)
                        }
                    }
                }

                Column {
                    width: parent.width
                    spacing: 8
                    Text {
                        text: "Overlay elements"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        font.weight: Font.Medium
                    }
                    Flow {
                        width: parent.width
                        spacing: 14
                        Repeater {
                            model: [
                                { key: "replay", label: "Replay", value: App.overlayShowReplay },
                                { key: "recording", label: "Recording", value: App.overlayShowRecording },
                                { key: "streaming", label: "Streaming", value: App.overlayShowStreaming },
                                { key: "vr", label: "VR", value: App.overlayShowVr },
                                { key: "performance", label: "Performance", value: App.overlayShowPerformance },
                                { key: "quick_actions", label: "Quick actions", value: App.overlayShowQuickActions },
                                { key: "profile_selector", label: "Profile selector", value: App.overlayShowProfileSelector },
                                { key: "screenshot", label: "Screenshot", value: App.overlayShowScreenshot }
                            ]
                            Row {
                                spacing: 6
                                NCheck {
                                    checked: modelData.value
                                    onToggled: function(value) {
                                        App.setOverlayElementVisible(modelData.key, value)
                                    }
                                }
                                Text {
                                    text: modelData.label
                                    color: Theme.textDim
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 12
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }
                        }
                    }
                }

                Row {
                    spacing: 10
                    NButton {
                        text: "Reset overlay settings"
                        small: true
                        variant: "soft"
                        onClicked: App.resetSettings("overlay")
                    }
                }

                NRow {
                    label: "Hide from recordings"
                    description: App.overlayHideFromCaptureSupported
                                 ? "Hides the overlay from KWin screen capture"
                                 : "Needs KDE Plasma Wayland"
                    NSwitch {
                        checked: App.overlayHideFromCapture
                        enabled: App.overlayHideFromCaptureSupported
                        onToggled: function(value) { App.setOverlayHideFromCapture(value) }
                    }
                }

                Text {
                    text: App.overlayStatusText
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
                Text {
                    text: "Global shortcuts: " + App.shortcutBackend
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }
        }
    }

    Row {
        width: parent.width
        spacing: 16

        Column {
            width: (parent.width - 16) / 2
            spacing: 16

            NCard {
                width: parent.width
                title: "Output"
                icon: "folder"

                NRow {
                    label: "Screenshot folder"
                    description: "PNG files from the overlay camera button and hotkey"
                    NField {
                        id: shotsField
                        width: 250
                        fieldWidth: 250
                        text: App.general.screenshotsDir
                        onEditingFinished: App.general.screenshotsDir = text
                        Binding { target: shotsField; property: "text"; value: App.general.screenshotsDir }
                    }
                    NButton {
                        text: "Browse"
                        small: true
                        variant: "soft"
                        onClicked: screenshotDialog.open()
                    }
                }

                NRow {
                    label: "Recordings folder"
                    description: "Finished recordings and crash recovery files"
                    NField {
                        id: dirField
                        width: 250
                        fieldWidth: 250
                        text: App.general.recordingsDir
                        onEditingFinished: App.general.recordingsDir = text
                        Binding { target: dirField; property: "text"; value: App.general.recordingsDir }
                    }
                    NButton {
                        text: "Browse"
                        small: true
                        variant: "soft"
                        onClicked: folderDialog.open()
                    }
                    NButton {
                        text: "Open"
                        small: true
                        variant: "ghost"
                        onClicked: App.openRecordingsFolder()
                    }
                }

                NRow {
                    label: "File name"
                    description: "Tokens: {date}, {time}, {codec}, {resolution}, {fps}"
                    NField {
                        id: nameField
                        width: 250
                        fieldWidth: 250
                        text: App.general.filenameTemplate
                        onEditingFinished: App.general.filenameTemplate = text
                        Binding { target: nameField; property: "text"; value: App.general.filenameTemplate }
                    }
                }

                NRow {
                    label: "Date and time format"
                    description: "Qt patterns used by {date} and {time}"
                    NField {
                        id: dateField
                        width: 130
                        fieldWidth: 130
                        text: App.general.dateFormat
                        onEditingFinished: App.general.dateFormat = text
                        Binding { target: dateField; property: "text"; value: App.general.dateFormat }
                    }
                    NField {
                        id: timeField
                        width: 110
                        fieldWidth: 110
                        text: App.general.timeFormat
                        onEditingFinished: App.general.timeFormat = text
                        Binding { target: timeField; property: "text"; value: App.general.timeFormat }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: previewRow.implicitHeight + 16
                    radius: Theme.radiusSm
                    color: Theme.bgDeep
                    border.width: 1
                    border.color: Theme.border

                    Row {
                        id: previewRow
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 8
                        Text {
                            text: "Next file"
                            color: Theme.textFaint
                            font.family: Theme.fontFamily
                            font.pixelSize: 11
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            text: App.general.filenamePreview
                            color: Theme.cyan
                            font.family: Theme.monoFamily
                            font.pixelSize: 11
                            elide: Text.ElideMiddle
                            width: parent.width - 70
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }

                NRow {
                    label: "Low storage warning"
                    description: "Warn when free space falls below this value"
                    NField {
                        id: lowField
                        numeric: true
                        width: 90
                        fieldWidth: 90
                        text: App.general.lowSpaceWarningGb
                        onEditingFinished: App.general.lowSpaceWarningGb = parseInt(text)
                        Binding { target: lowField; property: "text"; value: App.general.lowSpaceWarningGb }
                    }
                    Text {
                        text: "GB"
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                NRow {
                    label: "Automatic cleanup preference"
                    description: "Remember that old files may be cleaned up. This never deletes anything."
                    NSwitch {
                        checked: App.general.autoCleanup
                        onToggled: function(value) { App.general.autoCleanup = value }
                    }
                }

                NRow {
                    visible: App.general.autoCleanup
                    label: "Keep recordings for"
                    description: "Days. Used only when you ask for a cleanup."
                    NField {
                        id: keepField
                        numeric: true
                        width: 90
                        fieldWidth: 90
                        text: App.general.cleanupKeepDays
                        onEditingFinished: App.general.cleanupKeepDays = parseInt(text)
                        Binding { target: keepField; property: "text"; value: App.general.cleanupKeepDays }
                    }
                    Text {
                        text: "days"
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                Text {
                    width: parent.width
                    text: "Nebula never deletes a recording automatically. Cleanup is only a preference; every deletion needs confirmation."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                Row {
                    width: parent.width
                    spacing: 16
                    NStat {
                        width: (parent.width - 16) / 2
                        label: "Free space"
                        value: App.diskFreeText
                        hint: "of " + App.diskTotalText
                        valueColor: App.storageLow ? Theme.warning : Theme.success
                    }
                    NStat {
                        width: (parent.width - 16) / 2
                        label: "Estimated use"
                        value: App.recordingSizeEstimate
                        hint: "quality modes are estimates"
                    }
                }

                Rectangle {
                    visible: App.storageLow
                    width: parent.width
                    height: warningRow.implicitHeight + 20
                    radius: Theme.radiusSm
                    color: "#3A2E12"
                    border.width: 1
                    border.color: "#6A5420"

                    Row {
                        id: warningRow
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 10
                        NIcon { name: "warning"; size: 16; anchors.verticalCenter: parent.verticalCenter }
                        Text {
                            width: parent.width - 26
                            text: App.storageWarning
                            color: Theme.warning
                            font.family: Theme.fontFamily
                            font.pixelSize: 12
                            wrapMode: Text.WordWrap
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }

                NRow {
                    label: "Also write an MP4 copy"
                    description: "MP4 is easier to share but breaks on a crash. The MKV stays the master file."
                    NSwitch {
                        checked: App.general.mp4Copy
                        onToggled: function(value) { App.general.mp4Copy = value }
                    }
                }

                NRow {
                    label: "Limit preview frame rate"
                    description: "Saves a little CPU and GPU while the window is open"
                    NSwitch {
                        checked: App.general.limitPreviewFps
                        onToggled: function(value) { App.general.limitPreviewFps = value }
                    }
                }

                NRow {
                    label: "Crash recovery"
                    description: "A journal is written next to every recording and removed after a clean stop."
                    NBadge {
                        text: App.recoveryCount > 0 ? App.recoveryCount + " to repair" : "Idle"
                        tint: App.recoveryCount > 0 ? Theme.warning : Theme.success
                    }
                }
            }

            NCard {
                width: parent.width
                title: "Hardware"
                icon: "gpu"

                Text {
                    text: App.capsReady ? App.caps.gpu : "Probing the encoder…"
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    width: parent.width
                    wrapMode: Text.WordWrap
                }
                Text {
                    text: App.caps.summary ? App.caps.summary : ""
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }

                Grid {
                    width: parent.width
                    columns: 2
                    rowSpacing: 12
                    columnSpacing: 12
                    NStat { width: (parent.width - 12) / 2; label: "NVENC H.264"; value: App.caps.h264 ? "Yes" : "No"; valueColor: App.caps.h264 ? Theme.success : Theme.textDim }
                    NStat { width: (parent.width - 12) / 2; label: "NVENC HEVC"; value: App.caps.hevc ? "Yes" : "No"; valueColor: App.caps.hevc ? Theme.success : Theme.textDim }
                    NStat { width: (parent.width - 12) / 2; label: "HEVC 10-bit"; value: App.caps.tenbit ? "Yes" : "No"; valueColor: App.caps.tenbit ? Theme.success : Theme.textDim }
                    NStat { width: (parent.width - 12) / 2; label: "x264 fallback"; value: App.caps.x264 ? "Yes" : "No" }
                    NStat { width: (parent.width - 12) / 2; label: "x265 fallback"; value: App.caps.x265 ? "Yes" : "No" }
                    NStat { width: (parent.width - 12) / 2; label: "Desktop portal"; value: App.caps.portal ? "Ready" : "Missing"; valueColor: App.caps.portal ? Theme.success : Theme.danger }
                    NStat { width: (parent.width - 12) / 2; label: "Audio channels"; value: App.caps.audio !== undefined ? String(App.caps.audio) : "—" }
                }

                Text {
                    visible: App.caps.note !== undefined && App.caps.note !== ""
                    text: App.caps.note ? App.caps.note : ""
                    color: Theme.warning
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }

                Row {
                    spacing: 10
                    NButton {
                        text: "Run diagnostics again"
                        icon: "refresh"
                        small: true
                        onClicked: App.runDiagnostics()
                    }
                    NBadge {
                        text: App.caps.updated ? "Updated " + App.caps.updated : (App.capsReady ? "Probed at startup" : "Probing…")
                        tint: Theme.textFaint
                    }
                }
            }
        }

        Column {
            width: (parent.width - 16) / 2
            spacing: 16

            NCard {
                width: parent.width
                title: "Performance"
                icon: "spark"

                NStat {
                    width: parent.width
                    label: "GPU utilisation"
                    value: App.monitor.gpuAvailable ? App.monitor.gpuPercent + "%" : "Not available"
                    hint: App.monitor.gpuAvailable
                          ? App.monitor.gpuName + " · " + App.monitor.gpuMemoryUsedMb + " / " + App.monitor.gpuMemoryTotalMb + " MB VRAM"
                          : "Install the NVIDIA driver tools or NVML to read GPU load"
                }
                NSlider {
                    width: parent.width
                    from: 0
                    to: 100
                    enabled: false
                    value: App.monitor.gpuAvailable ? App.monitor.gpuPercent : 0
                }
                NStat {
                    width: parent.width
                    label: "CPU utilisation"
                    value: Math.round(App.monitor.cpuPercent) + "%"
                }
                NSlider {
                    width: parent.width
                    from: 0
                    to: 100
                    enabled: false
                    fillColor: Theme.cyan
                    value: App.monitor.cpuPercent
                }
                NStat {
                    width: parent.width
                    label: "Memory"
                    value: App.monitor.memoryUsedMb + " / " + App.monitor.memoryTotalMb + " MB"
                }

                Text {
                    text: "Nebula prefers NVENC and keeps one capture pipeline for all outputs. "
                          + "Hardware limits above come from real encoder probes, not a static list."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }

            NCard {
                width: parent.width
                title: "About"
                icon: "nebula"

                NRow { label: "Version"; NBadge { text: "Nebula " + App.version; tint: Theme.accent } }
                NRow {
                    label: "Settings file"
                    description: App.general.configPath
                    NButton {
                        text: "Open folder"
                        small: true
                        variant: "ghost"
                        onClicked: App.openRecordingsFolder()
                    }
                }
                NRow {
                    label: "Log file"
                    description: App.general.logPath
                }
                Text {
                    text: "Native PipeWire + FFmpeg engine with a Qt 6 interface. "
                          + "No libobs and no modified OBS code."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }
        }
    }

    NCard {
        width: parent.width
        title: "Log"
        icon: "sources"
        subtitle: App.caps.log ? App.caps.log : ""

        Rectangle {
            width: parent.width
            height: 240
            radius: Theme.radiusSm
            color: Theme.bgDeep
            border.width: 1
            border.color: Theme.border
            clip: true

            ListView {
                id: logList
                anchors.fill: parent
                anchors.margins: 10
                clip: true
                model: App.logs
                spacing: 1
                delegate: Text {
                    width: logList.width
                    text: line
                    color: line.indexOf("ERROR") >= 0 || line.indexOf("WARN") >= 0 ? Theme.warning : Theme.textDim
                    font.family: "monospace"
                    font.pixelSize: 10
                    wrapMode: Text.NoWrap
                    elide: Text.ElideRight
                }
            }

            Text {
                visible: App.logs.count === 0
                anchors.centerIn: parent
                text: "The log is empty."
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: 11
            }
        }

        Row {
            spacing: 10
            NButton {
                text: "Reload"
                icon: "refresh"
                small: true
                variant: "ghost"
                onClicked: App.logs.refresh()
            }
        }
    }
}
