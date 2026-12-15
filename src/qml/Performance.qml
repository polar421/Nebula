import QtQuick

NPage {
    id: page
    title: "Performance"
    subtitle: "Separate status for recording and streaming, resource usage, encoder limits and feasibility warnings."

    property var assessment: App.outputAssessment
    property var warnings: assessment.warnings || []
    property var recommendations: assessment.recommendations || []
    property var limitations: assessment.limitations || []

    Row {
        width: parent.width
        spacing: 16

        Column {
            width: (parent.width - 16) / 2
            spacing: 16

            NCard {
                width: parent.width
                title: "Recording output"
                icon: "record"
                subtitle: "Recording-only counters. Streaming has separate counters."

                Row {
                    width: parent.width
                    spacing: 18
                    NStat { width: (parent.width - 18) / 2; label: "State"; value: App.recording ? (App.recordingPaused ? "Paused" : "Recording") : (App.recordingError.length > 0 ? "Error" : "Idle"); valueColor: App.recording ? Theme.danger : (App.recordingError.length > 0 ? Theme.warning : Theme.text) }
                    NStat { width: (parent.width - 18) / 2; label: "Duration"; value: App.recordingTime }
                    NStat { width: (parent.width - 18) / 2; label: "Resolution"; value: App.recordingResolution }
                    NStat { width: (parent.width - 18) / 2; label: "Frame rate"; value: App.recordingFps }
                    NStat { width: (parent.width - 18) / 2; label: "Bitrate"; value: App.recordingBitrate }
                    NStat { width: (parent.width - 18) / 2; label: "Encoder"; value: App.recordingEncoder !== "" ? App.recordingEncoder : "Not active" }
                    NStat { width: (parent.width - 18) / 2; label: "Dropped frames"; value: String(App.recordingDropped) }
                    NStat { width: (parent.width - 18) / 2; label: "Disk write"; value: App.recordingDiskWriteKbps + " kbit/s" }
                    NStat { width: (parent.width - 18) / 2; label: "File size"; value: App.recordingSize }
                    NStat { width: (parent.width - 18) / 2; label: "Disk free"; value: App.diskFreeText; hint: App.storageLow ? "Low disk space" : ""; valueColor: App.storageLow ? Theme.warning : Theme.text }
                }
                Text {
                    visible: App.recordingError.length > 0
                    width: parent.width
                    text: "Recording error (" + App.recordingErrorKind + "): " + App.recordingError
                    color: Theme.warning
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                Text {
                    visible: App.recording && App.recordingRemainingSeconds > 0
                    text: "Estimated recording time left on disk: " + Math.round(App.recordingRemainingSeconds / 60) + " min (estimate only)"
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                }
            }

            NCard {
                width: parent.width
                title: "Shared capture and controls"
                icon: "sources"
                subtitle: "One capture feeds both outputs. Start or stop each output independently."

                Row {
                    width: parent.width
                    spacing: 18
                    NStat { width: (parent.width - 18) / 2; label: "Capture FPS"; value: App.previewActive ? Math.round(App.captureFps) + " FPS" : "Off" }
                    NStat { width: (parent.width - 18) / 2; label: "Capture size"; value: App.previewActive ? App.captureWidth + " x " + App.captureHeight : "--" }
                }
                Text {
                    text: App.previewActive ? App.captureLabel : "No capture running"
                    color: Theme.textDim
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                    elide: Text.ElideRight
                    width: parent.width
                }
                Row {
                    spacing: 10
                    NButton { text: "Start both"; icon: "spark"; small: true; variant: "primary"; enabled: !App.busy; onClicked: App.startRecordingAndStreaming() }
                    NButton { text: App.recording ? "Stop recording" : "Start recording"; icon: App.recording ? "stop" : "record"; small: true; variant: App.recording ? "danger" : "soft"; onClicked: App.toggleRecording() }
                    NButton { text: App.streaming ? "Stop streaming" : "Start streaming"; icon: App.streaming ? "stop" : "stream"; small: true; variant: App.streaming ? "danger" : "soft"; onClicked: App.toggleStreaming() }
                }
            }
        }

        Column {
            width: (parent.width - 16) / 2
            spacing: 16

            NCard {
                width: parent.width
                title: "Streaming output"
                icon: "stream"
                subtitle: "Streaming-only counters. Recording has separate counters."

                Row {
                    width: parent.width
                    spacing: 18
                    NStat { width: (parent.width - 18) / 2; label: "State"; value: App.streaming ? App.streamState : (App.streamReconnecting ? "Reconnecting" : "Idle"); valueColor: App.streaming ? Theme.success : (App.streamReconnecting || App.streamError.length > 0 ? Theme.warning : Theme.text) }
                    NStat { width: (parent.width - 18) / 2; label: "Duration"; value: App.streamTime }
                    NStat { width: (parent.width - 18) / 2; label: "Resolution"; value: App.streamResolution }
                    NStat { width: (parent.width - 18) / 2; label: "Frame rate"; value: App.streaming ? Math.round(App.streamFps) + " FPS" : "--" }
                    NStat { width: (parent.width - 18) / 2; label: "Bitrate"; value: App.streamBitrate }
                    NStat { width: (parent.width - 18) / 2; label: "Upload rate"; value: App.streamUploadKbps + " kbit/s" }
                    NStat { width: (parent.width - 18) / 2; label: "Network drops"; value: String(App.streamNetworkDropped) }
                    NStat { width: (parent.width - 18) / 2; label: "Encoder lag"; value: App.streamEncoderLag + " frames" }
                    NStat { width: (parent.width - 18) / 2; label: "Encoder"; value: App.streamEncoder !== "" ? App.streamEncoder : "Not active" }
                    NStat { width: (parent.width - 18) / 2; label: "Connection"; value: App.streamReconnecting ? "Reconnecting " + App.streamReconnectAttempt + "/" + App.streamReconnectMax : (App.streaming ? "Live" : (App.streamError.length > 0 ? "Error" : "Offline")); valueColor: App.streaming ? Theme.success : (App.streamReconnecting || App.streamError.length > 0 ? Theme.warning : Theme.text) }
                }
                Text {
                    visible: App.streamError.length > 0
                    width: parent.width
                    text: "Streaming error (" + App.streamErrorKind + "): " + App.streamError
                    color: Theme.warning
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }

            NCard {
                width: parent.width
                title: "System resources"
                icon: "gpu"
                subtitle: "Resource use is shared; output statistics are not."

                Row {
                    width: parent.width
                    spacing: 18
                    NStat { width: (parent.width - 18) / 2; label: "CPU"; value: Math.round(App.monitor.cpuPercent) + "%" }
                    NStat { width: (parent.width - 18) / 2; label: "Memory"; value: Math.round(App.monitor.memoryPercent) + "%"; hint: App.monitor.memoryUsedMb + " / " + App.monitor.memoryTotalMb + " MB" }
                    NStat { width: (parent.width - 18) / 2; label: "GPU"; value: App.monitor.gpuAvailable ? App.monitor.gpuPercent + "%" : "Unavailable"; hint: App.monitor.gpuName }
                    NStat { width: (parent.width - 18) / 2; label: "GPU encoder"; value: App.monitor.gpuAvailable && App.monitor.gpuEncoderPercent >= 0 ? App.monitor.gpuEncoderPercent + "%" : "Unavailable"; hint: App.monitor.gpuAvailable && App.monitor.gpuEncoderPercent >= 0 ? "NVML" : "Needs NVML" }
                    NStat { width: (parent.width - 18) / 2; label: "VRAM"; value: App.monitor.gpuAvailable ? App.monitor.gpuMemoryUsedMb + " / " + App.monitor.gpuMemoryTotalMb + " MB" : "--" }
                    NStat { width: (parent.width - 18) / 2; label: "Disk free"; value: App.diskFreeText; hint: "of " + App.diskTotalText }
                }
            }
        }
    }

    NCard {
        width: parent.width
        title: "Output check"
        icon: "check"
        subtitle: (assessment.summary || "Checking hardware capabilities...") + " No setting is changed automatically."

        NStat { width: parent.width; label: "Result"; value: (assessment.supported ? "Supported" : "Not supported") + (assessment.both_ready ? " · both ready" : "") + (assessment.likely_reliable === false ? " · may not be reliable" : ""); valueColor: assessment.supported ? (assessment.likely_reliable === false ? Theme.warning : Theme.success) : Theme.danger }
        Column {
            width: parent.width
            spacing: 6
            visible: page.warnings.length > 0
            Text { text: "Warnings"; color: Theme.warning; font.family: Theme.fontFamily; font.pixelSize: 11; font.weight: Font.DemiBold }
            Repeater {
                model: page.warnings
                Text { text: "• " + modelData; color: Theme.warning; font.family: Theme.fontFamily; font.pixelSize: 11; wrapMode: Text.WordWrap; width: parent.width }
            }
        }
        Column {
            width: parent.width
            spacing: 6
            visible: page.recommendations.length > 0
            Text { text: "Recommendations"; color: Theme.text; font.family: Theme.fontFamily; font.pixelSize: 11; font.weight: Font.DemiBold }
            Repeater {
                model: page.recommendations
                Text { text: "• " + modelData; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; wrapMode: Text.WordWrap; width: parent.width }
            }
        }
        Column {
            width: parent.width
            spacing: 6
            visible: page.limitations.length > 0
            Text { text: "Limits"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 11; font.weight: Font.DemiBold }
            Repeater {
                model: page.limitations
                Text { text: "• " + modelData; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 11; wrapMode: Text.WordWrap; width: parent.width }
            }
        }
    }

    NCard {
        width: parent.width
        title: "Combined profiles"
        icon: "spark"
        subtitle: "Apply both outputs together. Each output can then be changed independently."

        Repeater {
            model: App.combinedProfiles
            Column {
                width: parent.width
                spacing: 6
                Row {
                    width: parent.width
                    spacing: 12
                    NButton {
                        text: modelData.name
                        small: true
                        variant: "soft"
                        enabled: !App.recording && !App.streaming && !App.busy
                        onClicked: App.applyCombinedProfile(modelData.id)
                    }
                    Text {
                        text: modelData.recording_profile + " + " + modelData.streaming_profile
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                Text {
                    text: modelData.note
                    color: Theme.textDim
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
        title: "Encoder information"
        icon: "gpu"
        subtitle: App.engineSummary

        Row {
            width: parent.width
            spacing: 18
            NStat { width: (parent.width - 90) / 6; label: "NVENC H.264"; value: App.caps.h264 ? "Available" : "Unavailable" }
            NStat { width: (parent.width - 90) / 6; label: "NVENC HEVC"; value: App.caps.hevc ? "Available" : "Unavailable" }
            NStat { width: (parent.width - 90) / 6; label: "HEVC 10-bit"; value: App.caps.tenbit ? "Available" : "Unavailable" }
            NStat { width: (parent.width - 90) / 6; label: "HEVC 4K 120"; value: App.caps.hevc_4k120 ? "Available" : "Unavailable" }
            NStat { width: (parent.width - 90) / 6; label: "x264"; value: App.caps.x264 ? "Available" : "Unavailable" }
            NStat { width: (parent.width - 90) / 6; label: "x265"; value: App.caps.x265 ? "Available" : "Unavailable" }
        }
        Text {
            text: App.caps.note ? App.caps.note : "AMF and Intel QSV are not implemented. VAAPI is probe-only."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }
    }

    readonly property var analysis: App.performanceAnalysisMap
    readonly property var recs: (analysis && analysis.recommendations) ? analysis.recommendations : []
    readonly property var opt: App.optimizationSettingsMap
    readonly property var bench: App.benchmarkResults
    readonly property var capsInfo: App.hardwareCapabilitiesMap

    NCard {
        width: parent.width
        title: "Performance manager"
        icon: "gpu"
        subtitle: "Live measurements and actionable recommendations. Settings are never changed without your permission."

        Row {
            width: parent.width
            spacing: 18
            NStat { width: (parent.width - 54) / 4; label: "Problems"; value: page.recs.length === 0 ? "None detected" : String(page.recs.length); valueColor: page.recs.length === 0 ? Theme.success : Theme.warning }
            NStat { width: (parent.width - 54) / 4; label: "Recording"; value: App.recording ? (App.recordingFps + " fps") : "Idle"; hint: App.recording ? ("dropped " + App.recordingDropped + " · lag " + App.recordingEncoderLag) : "" }
            NStat { width: (parent.width - 54) / 4; label: "Streaming"; value: App.streaming ? (Math.round(App.streamFps) + " fps") : (App.streamReconnecting ? "Reconnecting" : "Idle"); hint: App.streaming ? ("dropped " + App.streamDropped + " · " + Math.round(App.streamStability) + "%") : "" }
            NStat { width: (parent.width - 54) / 4; label: "Simultaneous"; value: (analysis && analysis.can_record_and_stream === true) ? "Supported" : ((analysis && analysis.can_record_and_stream === false) ? "Not ready" : "Unknown"); hint: "Output check" }
        }
        Text {
            visible: page.recs.length === 0
            text: App.recording || App.streaming ? "No immediate performance problem detected for the active output." : "No immediate problem detected. Start a recording or run a benchmark to measure under load."
            color: Theme.textDim
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }
        Repeater {
            model: page.recs
            Rectangle {
                width: parent.width
                height: recColumn.implicitHeight + 18
                radius: Theme.radiusSm
                color: Theme.surfaceAlt
                border.width: 1
                border.color: modelData.severity === "critical" ? "#6A2A33" : (modelData.severity === "warning" ? "#5A4A1A" : Theme.border)
                Column {
                    id: recColumn
                    x: 12
                    y: 9
                    width: parent.width - 24
                    spacing: 4
                    Row {
                        spacing: 8
                        NBadge {
                            text: (modelData.severity || "info").toUpperCase()
                            tint: modelData.severity === "critical" ? Theme.danger : (modelData.severity === "warning" ? Theme.warning : Theme.cyan)
                        }
                        Text { text: modelData.title || modelData.category || "Recommendation"; color: Theme.text; font.family: Theme.fontFamily; font.pixelSize: 12; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
                    }
                    Text { text: modelData.message || ""; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; wrapMode: Text.WordWrap; width: parent.width }
                    Text { text: modelData.suggestion || ""; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 11; wrapMode: Text.WordWrap; width: parent.width }
                }
            }
        }
    }

    NCard {
        width: parent.width
        title: "Automatic optimization"
        icon: "check"
        subtitle: "Optional safe adjustments. Never changes game graphics settings or the VR runtime; recording changes apply at the next start."

        NRow {
            label: "Enable safe automatic optimization"
            description: opt.automatic ? "On" : "Off — recommendations are shown only"
            NSwitch {
                checked: opt.automatic === true
                onToggled: function(value) { App.applyOptimizationPatch({ "automatic": value }) }
            }
        }
        NRow {
            label: "Allow bitrate reduction"
            description: "Streaming can adapt live through the existing bitrate restart; recording bitrate applies at next start."
            NSwitch {
                checked: opt.allow_bitrate_reduction === true
                onToggled: function(value) { App.applyOptimizationPatch({ "allow_bitrate_reduction": value }) }
            }
        }
        NRow {
            label: "Allow recording FPS reduction"
            description: "Applied to saved settings for the next recording start; active output is not interrupted."
            NSwitch {
                checked: opt.allow_fps_reduction === true
                onToggled: function(value) { App.applyOptimizationPatch({ "allow_fps_reduction": value }) }
            }
        }
        NRow {
            label: "Allow recording resolution reduction"
            description: "Applied to saved settings for the next recording start."
            NSwitch {
                checked: opt.allow_resolution_reduction === true
                onToggled: function(value) { App.applyOptimizationPatch({ "allow_resolution_reduction": value }) }
            }
        }
        NRow {
            label: "Cooldown"
            description: "Minimum seconds between automatic changes (5-600)"
            NField {
                id: cooldownField
                numeric: true
                width: 90
                fieldWidth: 90
                text: String(opt.cooldown_seconds || 30)
                onEditingFinished: App.applyOptimizationPatch({ "cooldown_seconds": parseInt(text) })
            }
        }
        Column {
            width: parent.width
            spacing: 4
            visible: (opt.history || []).length > 0
            Text { text: "Recent automatic adjustments"; color: Theme.text; font.family: Theme.fontFamily; font.pixelSize: 11; font.weight: Font.DemiBold }
            Repeater {
                model: page.opt.history || []
                Text {
                    text: "• " + modelData.timestamp + " · " + modelData.kind + " · " + modelData.result + (modelData.verified ? " (verified)" : " (not verified)") + " — " + modelData.message
                    color: modelData.verified ? Theme.textDim : Theme.warning
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }
        }
    }

    NCard {
        width: parent.width
        title: "Benchmarks"
        icon: "play"
        subtitle: "Real encoder, capture and output pipelines with a controlled test pattern. Results are not guaranteed real-game performance."

        Row {
            spacing: 10
            NButton { text: "Encoder"; icon: "play"; small: true; variant: "soft"; enabled: App.benchmarkRunning === "" && !App.busy && !App.recording && !App.streaming; onClicked: App.runPerformanceBenchmark("encoder", 2) }
            NButton { text: "Capture"; icon: "play"; small: true; variant: "soft"; enabled: App.benchmarkRunning === "" && !App.busy && !App.recording && !App.streaming; onClicked: App.runPerformanceBenchmark("capture", 2) }
            NButton { text: "Recording output"; icon: "play"; small: true; variant: "primary"; enabled: App.benchmarkRunning === "" && !App.busy && !App.recording && !App.streaming; onClicked: App.runPerformanceBenchmark("output", 2) }
            NButton { text: "Clear results"; small: true; variant: "ghost"; enabled: App.benchmarkRunning === "" && (page.bench || []).length > 0; onClicked: App.clearBenchmarkResults() }
            Text { visible: App.benchmarkRunning !== ""; text: "Running: " + App.benchmarkRunning; color: Theme.cyan; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
        }
        Text {
            text: ((analysis && analysis.encoder_comparison && analysis.encoder_comparison.comparison && analysis.encoder_comparison.comparison.summary) ? analysis.encoder_comparison.comparison.summary : "Run at least two benchmarks to compare configurations.")
            color: Theme.textDim
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }
        Column {
            width: parent.width
            spacing: 6
            Repeater {
                model: page.bench
                Rectangle {
                    width: parent.width
                    height: benchCol.implicitHeight + 16
                    radius: Theme.radiusSm
                    color: Theme.surfaceAlt
                    border.width: 1
                    border.color: modelData.ok ? Theme.border : "#6A2A33"
                    Column {
                        id: benchCol
                        x: 10
                        y: 8
                        width: parent.width - 20
                        spacing: 3
                        Row {
                            spacing: 8
                            Text { text: modelData.label; color: Theme.text; font.family: Theme.fontFamily; font.pixelSize: 12; font.weight: Font.DemiBold }
                            NBadge { text: modelData.kind; tint: Theme.cyan }
                            NBadge { visible: modelData.ok === true; text: "OK"; tint: Theme.success }
                            NBadge { visible: modelData.ok !== true; text: "Errors"; tint: Theme.warning }
                        }
                        Text {
                            text: (modelData.config_summary || "") + " · encoder: " + (modelData.encoder || "--") + " · avg " + Math.round(modelData.average_fps || 0) + " fps" + ((modelData.minimum_fps || 0) > 0 ? " · min " + Math.round(modelData.minimum_fps) + " fps" : "") + " · dropped " + (modelData.dropped_frames || 0) + " · lag " + (modelData.encoder_lag_frames || 0)
                            color: Theme.textDim
                            font.family: Theme.fontFamily
                            font.pixelSize: 10
                            wrapMode: Text.WordWrap
                            width: parent.width
                        }
                        Text {
                            text: "CPU " + (modelData.cpu_percent >= 0 ? Math.round(modelData.cpu_percent) + "%" : "--") + " · GPU " + (modelData.gpu_percent >= 0 ? modelData.gpu_percent + "%" : "unavailable") + " · VRAM " + (modelData.gpu_memory_used_mb || 0) + " MB · size " + (modelData.file_size_bytes || 0) + " bytes · " + Math.round(modelData.duration_seconds || 0) + " s"
                            color: Theme.textFaint
                            font.family: Theme.fontFamily
                            font.pixelSize: 10
                            wrapMode: Text.WordWrap
                            width: parent.width
                        }
                        Text {
                            visible: (modelData.errors || []).length > 0
                            text: (modelData.errors || []).join(" · ")
                            color: Theme.warning
                            font.family: Theme.fontFamily
                            font.pixelSize: 10
                            wrapMode: Text.WordWrap
                            width: parent.width
                        }
                    }
                }
            }
            Text {
                visible: (page.bench || []).length === 0
                text: "No benchmark results yet."
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: 11
            }
        }
        Text {
            text: "Simultaneous recording + streaming benchmark is available through MCP run_simultaneous_benchmark with a localhost-only RTMP test endpoint. Public stream servers are rejected."
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 10
            wrapMode: Text.WordWrap
            width: parent.width
        }
    }

    NCard {
        width: parent.width
        title: "Hardware capabilities"
        icon: "cpu"
        subtitle: "Detected hardware, honest encoder support and limitations."

        Row {
            width: parent.width
            spacing: 18
            NStat { width: (parent.width - 54) / 4; label: "GPU"; value: ((capsInfo.gpu || {}).model || "Not detected"); hint: ((capsInfo.gpu || {}).vendor || "") + " · driver " + ((capsInfo.gpu || {}).driver || "unknown") }
            NStat { width: (parent.width - 54) / 4; label: "GPU memory"; value: ((capsInfo.gpu || {}).memory_total_mb > 0 ? ((capsInfo.gpu || {}).memory_total_mb + " MB") : "Unavailable"); hint: ((capsInfo.gpu || {}).memory_source || "") }
            NStat { width: (parent.width - 54) / 4; label: "CPU"; value: ((capsInfo.cpu || {}).model || "Unknown"); hint: ((capsInfo.cpu || {}).logical_cores || 0) + " logical cores" }
            NStat { width: (parent.width - 54) / 4; label: "System memory"; value: (capsInfo.memory_total_mb || 0) + " MB"; hint: "Detected" }
        }
        Text {
            text: ((capsInfo.notes || []).join("\n"))
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            lineHeight: 1.25
            wrapMode: Text.WordWrap
            width: parent.width
        }
    }
}
