import QtQuick

NPage {
    id: page
    title: "Streaming"
    subtitle: "Go live to YouTube, Twitch or a custom RTMP/RTMPS server. Streaming has its own encoder, bitrate and audio mix."

    property string warningText: ""
    property string infoText: ""
    property bool showKey: false
    property bool editorOpen: false
    property string editId: ""
    property string editName: ""
    property int editProvider: 0
    property string editUrl: ""
    property string editKey: ""
    property bool editClearKey: false
    property bool editSupportsHevc: false
    property bool editKeyConfigured: false
    property string testResult: ""
    property string confirmDeleteId: ""
    property string presetName: ""

    function providerName(index) {
        return index === 0 ? "YouTube" : index === 1 ? "Twitch" : "Custom RTMP"
    }

    function activeDestination() {
        var list = App.streamDestinations
        for (var i = 0; i < list.length; ++i) {
            if (list[i].active)
                return list[i]
        }
        return list.length > 0 ? list[0] : ({})
    }

    function destinationSupportsHevc() {
        var d = page.activeDestination()
        return d.provider_index === 2 && d.supports_hevc === true
    }

    function resolutionIndex() {
        var v = App.streamingVideo
        if (v.width === 1280 && v.height === 720) return 0
        if (v.width === 1920 && v.height === 1080) return 1
        if (v.width === 2560 && v.height === 1440) return 2
        if (v.width === 3840 && v.height === 2160) return 3
        return 4
    }

    function streamModeIndex() {
        var m = App.streamingVideo.modeIndex
        if (m === 1) return 0
        if (m === 4 || m === 2) return 2
        return 1
    }

    function applyVideo(patch) {
        var r = App.applyStreamVideo(patch)
        if (!r.ok) {
            page.warningText = r.error || "The streaming video setting was rejected."
            return false
        }
        page.warningText = (r.warnings && r.warnings.length > 0) ? r.warnings.join(" ") : ""
        return true
    }

    function applyOptions(patch) {
        var r = App.applyStreamOptions(patch)
        if (!r.ok) {
            page.warningText = r.error || "The streaming option was rejected."
            return false
        }
        page.warningText = ""
        return true
    }

    function openCreate() {
        page.warningText = ""
        page.testResult = ""
        page.confirmDeleteId = ""
        page.editId = ""
        page.editName = ""
        page.editProvider = 0
        page.editUrl = ""
        page.editKey = ""
        page.editClearKey = false
        page.editSupportsHevc = false
        page.editKeyConfigured = false
        page.showKey = false
        page.editorOpen = true
    }

    function openEdit(d) {
        page.warningText = ""
        page.testResult = ""
        page.confirmDeleteId = ""
        page.editId = d.id
        page.editName = d.name
        page.editProvider = d.provider_index
        page.editUrl = d.active ? App.stream.serverUrl : ""
        page.editKey = ""
        page.editClearKey = false
        page.editSupportsHevc = d.supports_hevc === true
        page.editKeyConfigured = d.key_configured === true
        page.showKey = false
        page.editorOpen = true
    }

    function closeEditor() {
        page.editorOpen = false
        page.editKey = ""
        page.editClearKey = false
        page.showKey = false
    }

    function saveEditor() {
        var url = page.editUrl.trim()
        var key = page.editKey.trim()
        if (page.editId === "") {
            var r = App.createStreamDestination(page.editName, page.editProvider, url, key, page.editSupportsHevc)
            if (!r.ok) {
                page.warningText = r.error || "The destination could not be saved."
                return
            }
            page.editorOpen = false
            page.editKey = ""
            page.infoText = "Saved destination " + page.editName + "."
        } else {
            var u = App.updateStreamDestination(page.editId, page.editName, page.editProvider, url,
                                                 key, page.editClearKey, page.editSupportsHevc)
            if (!u.ok) {
                page.warningText = u.error || "The destination could not be updated."
                return
            }
            page.editorOpen = false
            page.editKey = ""
            page.editClearKey = false
            page.infoText = "Updated destination " + page.editName + "."
        }
        page.warningText = ""
    }

    function deleteDestination(id) {
        if (page.confirmDeleteId !== id) {
            page.confirmDeleteId = id
            return
        }
        page.confirmDeleteId = ""
        if (!App.deleteStreamDestination(id)) {
            page.warningText = "The destination could not be deleted. Stop streaming before deleting the active destination, and keep at least one destination."
            return
        }
        page.warningText = ""
        page.infoText = "Destination deleted and its stored key removed."
        if (page.editId === id)
            page.closeEditor()
    }

    function runTest(id) {
        var r = App.testStreamConnection(id)
        page.testResult = r.host
            ? (r.reachable
               ? "Reachable: " + r.host + ":" + r.port + (r.tls ? " (TLS handshake ok)" : " (TCP)") + ". Key not sent."
               : "Not reachable: " + r.host + ":" + r.port + " — " + (r.error || "connection failed") + ". Key not sent.")
            : (r.error || "Connection test failed.")
    }

    function applyPreset(id) {
        var r = App.applyStreamPreset(id)
        if (!r.ok) {
            page.warningText = r.error || "The preset is not compatible with the destination or hardware."
            return
        }
        page.warningText = (r.warnings && r.warnings.length > 0) ? r.warnings.join(" ") : ""
        page.infoText = "Applied preset " + r.name + "."
    }

    function savePreset() {
        var r = App.saveStreamPreset(page.presetName)
        if (!r.ok) {
            page.warningText = r.error || "The preset could not be saved."
            return
        }
        page.warningText = ""
        page.infoText = r.replaced ? "Replaced streaming preset." : "Saved streaming preset."
        page.presetName = ""
    }

    function deletePreset(id) {
        if (!App.deleteStreamPreset(id)) {
            page.warningText = "The preset could not be deleted. Built-in presets cannot be removed."
            return
        }
        page.warningText = ""
        page.infoText = "Custom streaming preset deleted."
    }

    // ------------------------------------------------------------------ live header
    NCard {
        width: parent.width
        title: "Live control"
        icon: "stream"

        Row {
            width: parent.width
            spacing: 12

            NBadge {
                text: App.streaming ? "LIVE · " + App.streamState : (App.streamReconnecting ? "RECONNECTING" : (App.streamState === "Connecting" ? "CONNECTING" : "Offline"))
                tint: App.streaming ? Theme.success : (App.streamReconnecting || App.streamState === "Connecting" ? Theme.warning : Theme.textFaint)
                dot: true
            }
            NBadge {
                visible: App.streaming
                text: App.streamEncoder
                tint: Theme.accent
            }
            NBadge {
                text: App.streamDestinationName
                tint: Theme.cyan
            }
            Item { width: 1; height: 1 }
        }

        Row {
            width: parent.width
            spacing: 10
            NStat { width: (parent.width - 40) / 5; label: "Destination"; value: App.streamDestinationName }
            NStat { width: (parent.width - 40) / 5; label: "Duration"; value: App.streaming ? App.streamTime : "--" }
            NStat { width: (parent.width - 40) / 5; label: "Bitrate"; value: App.streaming ? App.streamBitrate : "--"; valueColor: Theme.cyan }
            NStat {
                width: (parent.width - 40) / 5
                label: "Resolution"
                value: App.streamingVideo.resolutionLabel + " " + App.streamingVideo.fps + " FPS"
            }
            NStat {
                width: (parent.width - 40) / 5
                label: "Target"
                value: App.streamingVideo.modeLabel + " · " + App.streamingVideo.targetBitrateText
                valueColor: Theme.cyan
            }
        }

        Row {
            width: parent.width
            spacing: 10
            NButton {
                text: App.streaming ? "Stop streaming" : "Go live"
                icon: App.streaming ? "stop" : "stream"
                variant: App.streaming ? "danger" : "primary"
                onClicked: App.toggleStreaming()
            }
            NButton {
                visible: App.streamReconnecting
                text: "Cancel reconnect"
                icon: "close"
                variant: "ghost"
                onClicked: App.stopStreaming()
            }
            NButton {
                text: "Test connection"
                icon: "spark"
                variant: "ghost"
                small: true
                onClicked: page.runTest(App.streamDestinationId)
            }
            NButton {
                text: App.stream.previewEnabled ? "Disable preview" : "Enable preview"
                icon: "monitor"
                variant: "ghost"
                small: true
                onClicked: page.applyOptions({ preview: !App.stream.previewEnabled })
            }
        }

        Text {
            visible: page.testResult !== ""
            text: page.testResult
            color: page.testResult.indexOf("Reachable:") === 0 ? Theme.success : Theme.warning
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }

        Rectangle {
            visible: page.warningText !== ""
            width: parent.width
            height: warningLabel.implicitHeight + 20
            radius: Theme.radiusSm
            color: "#2A2110"
            border.width: 1
            border.color: "#5A4A1A"
            Text {
                id: warningLabel
                anchors.fill: parent
                anchors.margins: 10
                text: page.warningText
                color: Theme.warning
                font.family: Theme.fontFamily
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }
        }

        Text {
            visible: App.streamError !== ""
            text: "Stream error (" + (App.streamErrorKind || "unknown") + "): " + App.streamError
            color: Theme.danger
            font.family: Theme.fontFamily
            font.pixelSize: 12
            wrapMode: Text.WordWrap
            width: parent.width
        }

        Text {
            visible: page.infoText !== ""
            text: page.infoText
            color: Theme.textDim
            font.family: Theme.fontFamily
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            width: parent.width
        }
    }

    Row {
        width: parent.width
        spacing: 16

        Column {
            width: parent.width - 356 - 16
            spacing: 16

            // ---------------------------------------------------------- destinations
            NCard {
                width: parent.width
                title: "Destinations"
                icon: "stream"
                subtitle: "Saved services and custom servers. Keys are stored securely, never shown and never sent to MCP."

                Row {
                    width: parent.width
                    spacing: 10
                    NBadge {
                        text: App.streamDestinations.length === 1 ? "1 destination" : App.streamDestinations.length + " destinations"
                        tint: Theme.cyan
                    }
                    Text {
                        text: "Active: " + App.streamDestinationName
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Item { width: 1; height: 1 }
                    NButton {
                        text: "Add destination"
                        icon: "plus"
                        small: true
                        onClicked: page.openCreate()
                    }
                }

                Column {
                    width: parent.width
                    spacing: 8

                    Repeater {
                        model: App.streamDestinations

                        Rectangle {
                            width: parent.width
                            height: 68
                            radius: Theme.radiusSm
                            color: modelData.active ? Theme.accentSoft : Theme.surfaceAlt
                            border.width: 1
                            border.color: modelData.active ? Theme.accent : Theme.border

                            Row {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 10
                                spacing: 8

                                Column {
                                    width: Math.max(130, parent.width - 430)
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 3
                                    Row {
                                        spacing: 6
                                        Text {
                                            text: modelData.name
                                            color: Theme.text
                                            font.family: Theme.fontFamily
                                            font.pixelSize: 13
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                        }
                                        NBadge {
                                            visible: modelData.active
                                            text: "Active"
                                            tint: Theme.accent
                                        }
                                    }
                                    Text {
                                        text: modelData.provider + " · " + modelData.server_url_origin
                                              + (modelData.rtmps ? " · RTMPS" : " · RTMP")
                                              + (modelData.supports_hevc ? " · HEVC" : "")
                                        color: Theme.textFaint
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 10
                                        elide: Text.ElideRight
                                        width: parent.width
                                    }
                                }

                                NBadge {
                                    text: modelData.key_configured ? "Key saved" : "No key"
                                    tint: modelData.key_configured ? Theme.success : Theme.warning
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                NButton {
                                    width: 54
                                    small: true
                                    text: "Use"
                                    enabled: !modelData.active
                                    variant: modelData.active ? "ghost" : "primary"
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: {
                                        App.setActiveStreamDestination(modelData.id)
                                        page.testResult = ""
                                    }
                                }
                                NButton {
                                    width: 54
                                    small: true
                                    text: "Test"
                                    variant: "ghost"
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: page.runTest(modelData.id)
                                }
                                NButton {
                                    width: 54
                                    small: true
                                    text: "Edit"
                                    variant: "ghost"
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: page.openEdit(modelData)
                                }
                                NButton {
                                    width: 68
                                    small: true
                                    text: page.confirmDeleteId === modelData.id ? "Confirm" : "Delete"
                                    variant: "danger"
                                    enabled: App.streamDestinations.length > 1
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: page.deleteDestination(modelData.id)
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 1
                    color: Theme.border
                }

                Text {
                    visible: !page.editorOpen
                    text: "Select a destination, add a new one, or edit its server and key. Switching destinations does not require re-entering keys."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }

                Column {
                    visible: page.editorOpen
                    width: parent.width
                    spacing: 10

                    Text {
                        text: page.editId === "" ? "New destination" : "Edit destination"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }

                    NRow {
                        label: "Name"
                        description: "Shown in lists and the overlay"
                        NField {
                            id: editNameField
                            width: 280
                            text: page.editName
                            placeholderText: "e.g. YouTube main"
                            onEditingFinished: page.editName = text
                            Binding { target: editNameField; property: "text"; value: page.editName }
                        }
                    }

                    NRow {
                        label: "Service"
                        description: "YouTube and Twitch use RTMPS by default. Custom supports any RTMP or RTMPS server."
                        NSegmented {
                            model: ["YouTube", "Twitch", "Custom RTMP"]
                            currentIndex: page.editProvider
                            onActivated: function(index) {
                                page.editProvider = index
                                var list = App.streamServerList(index)
                                page.editUrl = list.length > 0 ? list[0].url : ""
                                if (index !== 2)
                                    page.editSupportsHevc = false
                            }
                        }
                    }

                    NRow {
                        label: "Server preset"
                        description: page.editProvider === 2 ? "Optional. Choose a known server or type a custom URL below."
                                                        : "Primary or backup ingest server"
                        NPicker {
                            width: 300
                            options: {
                                var out = []
                                var list = App.streamServerList(page.editProvider)
                                if (page.editProvider === 2)
                                    out.push("Custom server URL")
                                for (var i = 0; i < list.length; ++i)
                                    out.push(list[i].name + (list[i].backup ? " (backup)" : ""))
                                return out
                            }
                            values: {
                                var out = []
                                var list = App.streamServerList(page.editProvider)
                                if (page.editProvider === 2)
                                    out.push("")
                                for (var i = 0; i < list.length; ++i)
                                    out.push(list[i].url)
                                return out
                            }
                            value: page.editUrl
                            placeholder: "Custom server URL"
                            onChosen: function(index) {
                                var vals = []
                                var list = App.streamServerList(page.editProvider)
                                if (page.editProvider === 2)
                                    vals.push("")
                                for (var i = 0; i < list.length; ++i)
                                    vals.push(list[i].url)
                                if (vals[index] !== "")
                                    page.editUrl = vals[index]
                            }
                        }
                    }

                    NRow {
                        label: "Server URL"
                        description: page.editId !== "" && page.editUrl === "" && page.editProvider !== 2
                                     ? "Leave empty to keep the saved server"
                                     : "Must start with rtmp:// or rtmps://"
                        NField {
                            id: editUrlField
                            width: 360
                            text: page.editUrl
                            placeholderText: page.editId !== "" ? "Leave empty to keep current URL" : "rtmps://host:443/app"
                            onEditingFinished: page.editUrl = text
                            Binding { target: editUrlField; property: "text"; value: page.editUrl }
                        }
                    }

                    NRow {
                        visible: page.editProvider === 2
                        label: "Enhanced RTMP HEVC"
                        description: "Only enable when the custom server supports HEVC over Enhanced RTMP"
                        NSwitch {
                            checked: page.editSupportsHevc
                            onToggled: function(value) { page.editSupportsHevc = value }
                        }
                    }

                    NRow {
                        label: "Stream key"
                        description: page.editId === ""
                                     ? "Stored in the system keyring where available. Needs confirm when changed through MCP."
                                     : (page.editKeyConfigured ? "A key is saved. Enter a new key to replace it, or clear it below."
                                                               : "No key saved yet.")
                        NField {
                            id: editKeyField
                            width: 280
                            echoMode: page.showKey ? TextInput.Normal : TextInput.Password
                            text: page.editKey
                            placeholderText: page.editKeyConfigured ? "New key (optional)" : "Paste the stream key"
                            onEditingFinished: page.editKey = text
                            Binding { target: editKeyField; property: "text"; value: page.editKey }
                        }
                        NButton {
                            text: page.showKey ? "Hide" : "Show"
                            small: true
                            variant: "ghost"
                            onClicked: page.showKey = !page.showKey
                        }
                        NSwitch {
                            visible: page.editId !== ""
                            checked: page.editClearKey
                            onToggled: function(value) { page.editClearKey = value }
                        }
                        Text {
                            visible: page.editId !== ""
                            text: "Clear key"
                            color: Theme.textDim
                            font.family: Theme.fontFamily
                            font.pixelSize: 11
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    Row {
                        spacing: 10
                        NButton {
                            text: "Save destination"
                            icon: "check"
                            variant: "primary"
                            onClicked: page.saveEditor()
                        }
                        NButton {
                            text: "Cancel"
                            variant: "ghost"
                            onClicked: page.closeEditor()
                        }
                    }
                }
            }

            // ---------------------------------------------------------- stream video
            NCard {
                width: parent.width
                title: "Stream video"
                icon: "video"
                subtitle: "Independent from recording. Unsupported combinations are rejected with an explanation; values are never changed silently."

                NRow {
                    label: "Resolution"
                    description: "Encoder output size for the stream only"
                    NSegmented {
                        model: ["720p", "1080p", "1440p", "4K", "Custom"]
                        currentIndex: page.resolutionIndex()
                        onActivated: function(index) {
                            if (index === 0) page.applyVideo({ width: 1280, height: 720 })
                            else if (index === 1) page.applyVideo({ width: 1920, height: 1080 })
                            else if (index === 2) page.applyVideo({ width: 2560, height: 1440 })
                            else if (index === 3) page.applyVideo({ width: 3840, height: 2160 })
                        }
                    }
                }

                NRow {
                    visible: page.resolutionIndex() === 4
                    label: "Custom size"
                    description: "Width and height in pixels, even numbers"
                    NField {
                        id: streamWidthField
                        numeric: true
                        fieldWidth: 90
                        text: App.streamingVideo.width
                        onEditingFinished: page.applyVideo({ width: parseInt(text), height: App.streamingVideo.height })
                        Binding { target: streamWidthField; property: "text"; value: App.streamingVideo.width }
                    }
                    Text { text: "×"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 13; anchors.verticalCenter: parent.verticalCenter }
                    NField {
                        id: streamHeightField
                        numeric: true
                        fieldWidth: 90
                        text: App.streamingVideo.height
                        onEditingFinished: page.applyVideo({ width: App.streamingVideo.width, height: parseInt(text) })
                        Binding { target: streamHeightField; property: "text"; value: App.streamingVideo.height }
                    }
                }

                NRow {
                    label: "Frame rate"
                    description: "Streaming FPS is independent from recording"
                    NSegmented {
                        model: ["30", "60", "120"]
                        currentIndex: App.streamingVideo.fps === 30 ? 0 : App.streamingVideo.fps === 60 ? 1 : App.streamingVideo.fps === 120 ? 2 : -1
                        onActivated: function(index) { page.applyVideo({ fps: [30, 60, 120][index] }) }
                    }
                    NField {
                        id: streamFpsField
                        numeric: true
                        fieldWidth: 74
                        text: App.streamingVideo.fps
                        onEditingFinished: page.applyVideo({ fps: parseInt(text) })
                        Binding { target: streamFpsField; property: "text"; value: App.streamingVideo.fps }
                    }
                    NBadge { text: App.streamingVideo.fps + " FPS"; tint: Theme.textDim }
                }

                NRow {
                    label: "Codec"
                    description: page.destinationSupportsHevc()
                                 ? "HEVC uses Enhanced RTMP on this custom destination"
                                 : "This destination supports H.264 only. HEVC requires a custom destination with Enhanced RTMP HEVC enabled."
                    NSegmented {
                        model: ["H.264", "HEVC"]
                        currentIndex: App.streamingVideo.codecIndex
                        onActivated: function(index) {
                            if (index === 1 && !page.destinationSupportsHevc()) {
                                page.warningText = "HEVC streaming is not supported by this destination. Select a custom destination with Enhanced RTMP HEVC enabled, or keep H.264."
                                return
                            }
                            page.applyVideo({ codec: index === 1 ? "hevc" : "h264" })
                        }
                    }
                    NBadge {
                        text: page.destinationSupportsHevc() ? "HEVC destination" : "H.264 destination"
                        tint: page.destinationSupportsHevc() ? Theme.success : Theme.textDim
                    }
                }

                NRow {
                    label: "Encoder"
                    description: "Hardware encoding is preferred automatically"
                    NSegmented {
                        model: ["Auto", "Hardware", "CPU"]
                        currentIndex: App.streamingVideo.encoderIndex
                        onActivated: function(index) { page.applyVideo({ encoder_index: index }) }
                    }
                    NBadge {
                        text: App.streamingVideo.encoderLabel
                        tint: App.streamingVideo.hardwareAvailable ? Theme.success : Theme.warning
                    }
                }

                NRow {
                    label: "Bitrate mode"
                    description: "Constant is the default streaming rate control. Automatic adjusts from real network health. Variable is best effort and server-dependent."
                    NSegmented {
                        model: ["Automatic", "Constant", "Variable"]
                        currentIndex: page.streamModeIndex()
                        onActivated: function(index) {
                            page.applyVideo({ mode_index: index === 0 ? 1 : index === 1 ? 3 : 4 })
                        }
                    }
                }

                NRow {
                    label: App.streamingVideo.modeLabel === "Automatic" ? "Starting bitrate" : "Target bitrate"
                    description: "kbit/s. Validated against the destination limit."
                    NField {
                        id: streamBitrateField
                        numeric: true
                        fieldWidth: 120
                        text: App.streamingVideo.bitrateKbps
                        onEditingFinished: page.applyVideo({ bitrate_kbps: parseInt(text) })
                        Binding { target: streamBitrateField; property: "text"; value: App.streamingVideo.bitrateKbps }
                    }
                    NBadge { text: App.streamingVideo.targetBitrateText; tint: Theme.cyan }
                }

                Row {
                    visible: App.streamingVideo.modeIndex === 4
                    spacing: 8
                    NButton { text: "6000"; small: true; variant: "ghost"; onClicked: page.applyVideo({ bitrate_kbps: 6000 }) }
                    NButton { text: "8000"; small: true; variant: "ghost"; onClicked: page.applyVideo({ bitrate_kbps: 8000 }) }
                    NButton { text: "12000"; small: true; variant: "ghost"; onClicked: page.applyVideo({ bitrate_kbps: 12000 }) }
                    NButton { text: "20000"; small: true; variant: "ghost"; onClicked: page.applyVideo({ bitrate_kbps: 20000 }) }
                }

                Row {
                    visible: App.streamingVideo.modeIndex === 4
                    width: parent.width
                    spacing: 16
                    NRow {
                        width: (parent.width - 16) / 2
                        label: "VBR minimum"
                        description: "kbit/s, 0 = derive"
                        NField {
                            id: streamVbrMinField
                            numeric: true
                            fieldWidth: 90
                            text: App.streamingVideo.minBitrateKbps
                            onEditingFinished: page.applyVideo({ min_bitrate_kbps: parseInt(text) })
                            Binding { target: streamVbrMinField; property: "text"; value: App.streamingVideo.minBitrateKbps }
                        }
                    }
                    NRow {
                        width: (parent.width - 16) / 2
                        label: "VBR maximum"
                        description: "kbit/s, 0 = derive"
                        NField {
                            id: streamVbrMaxField
                            numeric: true
                            fieldWidth: 90
                            text: App.streamingVideo.maxBitrateKbps
                            onEditingFinished: page.applyVideo({ max_bitrate_kbps: parseInt(text) })
                            Binding { target: streamVbrMaxField; property: "text"; value: App.streamingVideo.maxBitrateKbps }
                        }
                    }
                }

                NRow {
                    visible: App.streamingVideo.modeIndex === 1
                    label: "Automatic bitrate range"
                    description: "Adjusts between these limits from network drops, write latency, stability and encoder load"
                    NField {
                        id: autoMinField
                        numeric: true
                        fieldWidth: 90
                        text: App.stream.autoBitrateMinKbps
                        onEditingFinished: page.applyOptions({ auto_bitrate_min_kbps: parseInt(text) })
                        Binding { target: autoMinField; property: "text"; value: App.stream.autoBitrateMinKbps }
                    }
                    NField {
                        id: autoMaxField
                        numeric: true
                        fieldWidth: 90
                        text: App.stream.autoBitrateMaxKbps
                        placeholderText: "0 = max"
                        onEditingFinished: page.applyOptions({ auto_bitrate_max_kbps: parseInt(text) })
                        Binding { target: autoMaxField; property: "text"; value: App.stream.autoBitrateMaxKbps }
                    }
                }

                NRow {
                    width: parent.width - 32
                    label: "Keyframe interval"
                    description: "Seconds between keyframes. 2 is recommended for live streaming."
                    NField {
                        id: streamKeyframeField
                        numeric: true
                        fieldWidth: 80
                        text: App.streamingVideo.keyframeSeconds
                        onEditingFinished: page.applyVideo({ keyframe_seconds: parseInt(text) })
                        Binding { target: streamKeyframeField; property: "text"; value: App.streamingVideo.keyframeSeconds }
                    }
                }

                NRow {
                    width: parent.width - 32
                    label: "Encoder preset"
                    description: "Auto picks a streaming-friendly speed. NVENC accepts p1-p7, CPU accepts x264/x265 names."
                    NField {
                        id: streamPresetField
                        fieldWidth: 160
                        text: App.streamingVideo.encoderPreset
                        placeholderText: "auto"
                        onEditingFinished: page.applyVideo({ encoder_preset: text })
                        Binding { target: streamPresetField; property: "text"; value: App.streamingVideo.encoderPreset }
                    }
                }

                NRow {
                    width: parent.width - 32
                    label: "Colour range"
                    description: "Limited matches broadcast; Full matches the desktop"
                    NSegmented {
                        model: ["Limited", "Full"]
                        currentIndex: App.streamingVideo.fullRange ? 1 : 0
                        onActivated: function(index) { page.applyVideo({ full_range: index === 1 }) }
                    }
                }

                NRow {
                    width: parent.width - 32
                    label: "Colour format"
                    description: "4:2:0 8-bit or 10-bit. 10-bit needs HEVC and a compatible destination."
                    NPicker {
                        width: 170
                        options: ["Auto", "8-bit 4:2:0", "10-bit 4:2:0"]
                        values: [0, 1, 2]
                        value: String(App.streamingVideo.colorFormatIndex)
                        onChosen: function(index) {
                            if (index === 2) {
                                if (!page.destinationSupportsHevc() || App.streamingVideo.codecIndex !== 1) {
                                    page.warningText = "10-bit streaming needs HEVC and a custom destination with Enhanced RTMP HEVC enabled."
                                    return
                                }
                            }
                            page.applyVideo({ color_format: index === 0 ? "auto" : index === 1 ? "nv12" : "p010" })
                        }
                    }
                    NBadge { text: App.streamingVideo.colorFormatLabel; tint: Theme.textDim }
                }

                NRow {
                    width: parent.width - 32
                    label: "Scaling"
                    description: "Filter used when capture size differs from stream size"
                    NPicker {
                        width: 190
                        options: ["Nearest", "Bilinear", "Bicubic", "Lanczos"]
                        values: [0, 1, 2, 3]
                        value: String(App.streamingVideo.scalingIndex)
                        onChosen: function(index) { page.applyVideo({ scaling_index: index }) }
                    }
                    NBadge { text: App.streamingVideo.scalingLabel; tint: Theme.textDim }
                }

                NRow {
                    width: parent.width - 32
                    label: "Custom encoder options"
                    description: "Optional safe picture options, for example tune=hq; aq-strength=6"
                    NField {
                        id: streamCustomField
                        fieldWidth: 250
                        text: App.streamingVideo.customOptions
                        placeholderText: "key=value; key=value"
                        onEditingFinished: page.applyVideo({ custom_options: text })
                        Binding { target: streamCustomField; property: "text"; value: App.streamingVideo.customOptions }
                    }
                }

                Row {
                    spacing: 10
                    NButton {
                        text: "Open recording video"
                        icon: "video"
                        small: true
                        variant: "ghost"
                        onClicked: { Nav.page = 3; Nav.videoTab = 0 }
                    }
                    NButton {
                        text: "Open stream audio routing"
                        icon: "audio"
                        small: true
                        variant: "ghost"
                        onClicked: { Nav.page = 2; Nav.audioTab = 1 }
                    }
                }
            }

            // ---------------------------------------------------------- stream audio
            NCard {
                width: parent.width
                title: "Stream audio mixer"
                icon: "audio"
                subtitle: "Independent from the recording mix. Application exclusions here do not change recording."

                NRow {
                    label: "Microphone"
                    description: App.streamingAudio.micNode.length > 0 ? "PipeWire input" : "No microphone selected"
                    NPicker {
                        width: 240
                        options: App.micDeviceLabels
                        values: App.micDeviceValues
                        value: App.streamingAudio.micNode
                        placeholder: "No microphone found"
                        onChosen: function(index) { App.streamingAudio.micNode = App.micDeviceValues[index] }
                    }
                    NSwitch {
                        checked: App.streamingAudio.micEnabled
                        onToggled: function(value) { App.streamingAudio.micEnabled = value }
                    }
                    NBadge {
                        visible: App.streamingAudio.micMuted || !App.streamingAudio.micEnabled
                        text: App.streamingAudio.micMuted ? "Muted" : "Off"
                        tint: Theme.warning
                    }
                    NButton {
                        small: true
                        variant: App.streamingAudio.micMuted ? "danger" : "ghost"
                        text: App.streamingAudio.micMuted ? "Unmute" : "Mute"
                        onClicked: App.streamingAudio.micMuted = !App.streamingAudio.micMuted
                    }
                    NSlider {
                        id: streamMicSlider
                        width: 110
                        from: 0
                        to: 2
                        stepSize: 0.01
                        onMoved: App.streamingAudio.micVolume = value
                        Binding { target: streamMicSlider; property: "value"; value: App.streamingAudio.micVolume }
                    }
                }

                NRow {
                    label: "Desktop audio"
                    description: "Output device captured for the stream"
                    NPicker {
                        width: 240
                        options: App.sinkDeviceLabels
                        values: App.sinkDeviceValues
                        value: App.streamingAudio.desktopSink
                        placeholder: "Default output"
                        onChosen: function(index) { App.streamingAudio.desktopSink = App.sinkDeviceValues[index] }
                    }
                    NSwitch {
                        checked: App.streamingAudio.desktopEnabled
                        onToggled: function(value) { App.streamingAudio.desktopEnabled = value }
                    }
                    NButton {
                        small: true
                        variant: App.streamingAudio.desktopMuted ? "danger" : "ghost"
                        text: App.streamingAudio.desktopMuted ? "Unmute" : "Mute"
                        onClicked: App.streamingAudio.desktopMuted = !App.streamingAudio.desktopMuted
                    }
                    NSlider {
                        id: streamDesktopSlider
                        width: 110
                        from: 0
                        to: 2
                        stepSize: 0.01
                        onMoved: App.streamingAudio.desktopVolume = value
                        Binding { target: streamDesktopSlider; property: "value"; value: App.streamingAudio.desktopVolume }
                    }
                }

                NRow {
                    label: "Application audio"
                    description: "Include selected, exclude selected or capture all"
                    NSwitch {
                        checked: App.streamingAudio.appsEnabled
                        onToggled: function(value) { App.streamingAudio.appsEnabled = value }
                    }
                    NSegmented {
                        model: ["Include selected", "Exclude selected", "Capture all"]
                        currentIndex: App.streamingAudio.appModeIndex
                        onActivated: function(index) { App.streamingAudio.appModeIndex = index }
                    }
                    NSlider {
                        id: streamAppsSlider
                        width: 100
                        from: 0
                        to: 2
                        stepSize: 0.01
                        onMoved: App.streamingAudio.appsVolume = value
                        Binding { target: streamAppsSlider; property: "value"; value: App.streamingAudio.appsVolume }
                    }
                    NButton {
                        small: true
                        variant: "ghost"
                        text: "Refresh"
                        onClicked: App.refreshAudio()
                    }
                }

                Rectangle { width: parent.width; height: 1; color: Theme.border }

                Row {
                    width: parent.width
                    spacing: 10
                    Text { width: 28; text: "" }
                    Text { width: Math.max(120, parent.width - 320); text: "APPLICATION"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
                    Text { width: 54; text: "STREAM"; horizontalAlignment: Text.AlignHCenter; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
                    Text { width: 64; text: "MUTE"; horizontalAlignment: Text.AlignHCenter; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
                    Text { width: 120; text: "VOLUME"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; font.letterSpacing: 1 }
                }

                Column {
                    width: parent.width
                    spacing: 2

                    Repeater {
                        model: App.audioApps

                        Rectangle {
                            width: parent.width
                            height: 42
                            radius: 7
                            color: rowHover.hovered ? Theme.surfaceAlt : "transparent"
                            opacity: live ? 1 : 0.62

                            Row {
                                anchors.fill: parent
                                anchors.leftMargin: 6
                                anchors.rightMargin: 6
                                spacing: 10

                                Item { width: 28; height: 28; anchors.verticalCenter: parent.verticalCenter }
                                Column {
                                    width: Math.max(120, parent.width - 310)
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 1
                                    Text {
                                        text: display
                                        color: Theme.text
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                        width: parent.width
                                    }
                                    Text {
                                        text: live ? "Running" : "Not running · saved selection"
                                        color: Theme.textFaint
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 10
                                        elide: Text.ElideRight
                                        width: parent.width
                                    }
                                }
                                Item {
                                    width: 54
                                    height: parent.height
                                    NCheck {
                                        anchors.centerIn: parent
                                        checked: streamEnabled
                                        interactive: App.streamingAudio.appModeIndex !== 2
                                        onToggled: function(value) { App.audioApps.setStreamEnabled(index, value) }
                                    }
                                }
                                Item {
                                    width: 64
                                    height: parent.height
                                    NButton {
                                        anchors.centerIn: parent
                                        width: 60
                                        small: true
                                        text: streamMuted ? "Unmute" : "Mute"
                                        variant: streamMuted ? "danger" : "ghost"
                                        onClicked: App.audioApps.setStreamMuted(index, !streamMuted)
                                    }
                                }
                                Item {
                                    width: 120
                                    height: parent.height
                                    NSlider {
                                        id: appStreamSlider
                                        width: parent.width
                                        anchors.verticalCenter: parent.verticalCenter
                                        from: 0
                                        to: 2
                                        stepSize: 0.01
                                        fillColor: Theme.cyan
                                        onMoved: App.audioApps.setStreamVolume(index, value)
                                        Binding { target: appStreamSlider; property: "value"; value: streamVolume }
                                    }
                                }
                            }
                            HoverHandler { id: rowHover }
                        }
                    }
                }

                Rectangle { width: parent.width; height: 1; color: Theme.border }

                Row {
                    width: parent.width
                    spacing: 12
                    NStat { width: (parent.width - 24) / 3; label: "Audio codec"; value: App.streamingAudio.audioCodec.toUpperCase() }
                    NStat { width: (parent.width - 24) / 3; label: "Sample rate"; value: App.streamingAudio.audioSampleRate + " Hz" }
                    NStat { width: (parent.width - 24) / 3; label: "Audio status"; value: App.streaming ? (App.streamAudioActive ? "Active" : "Waiting") : "Idle"; valueColor: App.streaming && App.streamAudioActive ? Theme.success : Theme.textFaint }
                }

                NRow {
                    label: "Audio bitrate"
                    description: "kbit/s for the stream. 160 is a good default; 128-320 suits most services."
                    NField {
                        id: audioBitrateField
                        numeric: true
                        fieldWidth: 90
                        text: App.streamingAudio.audioBitrateKbps
                        onEditingFinished: App.streamingAudio.audioBitrateKbps = parseInt(text)
                        Binding { target: audioBitrateField; property: "text"; value: App.streamingAudio.audioBitrateKbps }
                    }
                    NSegmented {
                        model: ["128", "160", "192", "256", "320"]
                        onActivated: function(index) { App.streamingAudio.audioBitrateKbps = [128, 160, 192, 256, 320][index] }
                    }
                }

                NRow {
                    label: "Sample rate & channels"
                    description: "Streaming audio format"
                    NPicker {
                        width: 130
                        options: ["44.1 kHz", "48 kHz"]
                        values: [44100, 48000]
                        value: String(App.streamingAudio.audioSampleRate)
                        onChosen: function(index) { App.streamingAudio.audioSampleRate = [44100, 48000][index] }
                    }
                    NPicker {
                        width: 110
                        options: ["Stereo", "Mono"]
                        values: [2, 1]
                        value: String(App.streamingAudio.audioChannels)
                        onChosen: function(index) { App.streamingAudio.audioChannels = [2, 1][index] }
                    }
                }

                NMeter { width: parent.width; value: App.streamingMicLevel; segments: 16 }
                NMeter { width: parent.width; value: App.streamingDesktopLevel; segments: 16 }
                NMeter { width: parent.width; value: App.streamingAppsLevel; segments: 16 }
            }
        }

        Column {
            width: 340
            spacing: 16

            // ---------------------------------------------------------- preview
            NCard {
                width: parent.width
                title: "Stream preview"
                icon: "monitor"

                Rectangle {
                    width: parent.width
                    height: width * 9 / 16
                    radius: Theme.radiusSm
                    color: Theme.bgDeep
                    border.width: 1
                    border.color: Theme.border
                    clip: true

                    Image {
                        anchors.fill: parent
                        anchors.margins: 1
                        source: App.stream.previewEnabled && App.previewActive ? App.previewSource : ""
                        cache: false
                        asynchronous: false
                        fillMode: Image.PreserveAspectFit
                        visible: App.stream.previewEnabled && App.previewActive && status === Image.Ready
                    }
                    Column {
                        anchors.centerIn: parent
                        spacing: 6
                        visible: !App.stream.previewEnabled || !App.previewActive
                        NIcon { name: "monitor"; size: 30; opacity: 0.3; anchors.horizontalCenter: parent.horizontalCenter }
                        Text {
                            text: !App.stream.previewEnabled
                                  ? "Preview is disabled to save GPU work"
                                  : (App.streaming ? "Waiting for stream output frames" : "Start streaming or capture to see the composition")
                            color: Theme.textFaint
                            font.family: Theme.fontFamily
                            font.pixelSize: 11
                            width: parent.parent.width - 30
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.WordWrap
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                    }
                    NBadge {
                        visible: App.streaming
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.margins: 10
                        text: "LIVE"
                        tint: Theme.danger
                        dot: true
                    }
                }

                Row {
                    width: parent.width
                    spacing: 8
                    NSwitch {
                        checked: App.stream.previewEnabled
                        onToggled: function(value) { page.applyOptions({ preview: value }) }
                    }
                    Text {
                        text: "Show preview (disabled avoids extra GPU rendering)"
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        width: parent.width - 60
                        wrapMode: Text.WordWrap
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                Text {
                    text: "Preview shows the live capture composition that the stream encoder receives. Disabling it skips preview rendering to save GPU work."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }

            // ---------------------------------------------------------- presets
            NCard {
                width: parent.width
                title: "Streaming presets"
                icon: "library"
                subtitle: "Validated against the active destination and hardware before applying."

                Column {
                    width: parent.width
                    spacing: 6

                    Repeater {
                        model: App.streamPresets

                        Rectangle {
                            width: parent.width
                            height: 54
                            radius: Theme.radiusSm
                            color: Theme.surfaceAlt
                            border.width: 1
                            border.color: Theme.border

                            Row {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 8
                                spacing: 8

                                Column {
                                    width: parent.width - 108
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 2
                                    Text {
                                        text: modelData.name
                                        color: Theme.text
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 12
                                        font.weight: Font.Medium
                                        elide: Text.ElideRight
                                        width: parent.width
                                    }
                                    Text {
                                        text: modelData.width + "×" + modelData.height + " · " + modelData.fps + " FPS · "
                                              + String(modelData.codec).toUpperCase() + " · " + modelData.bitrate_kbps + " kbps · " + modelData.mode.toUpperCase()
                                        color: Theme.textFaint
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 10
                                        elide: Text.ElideRight
                                        width: parent.width
                                    }
                                }
                                NButton {
                                    width: 52
                                    small: true
                                    text: "Apply"
                                    variant: "primary"
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: page.applyPreset(modelData.id)
                                }
                                NButton {
                                    visible: !modelData.builtin
                                    width: 42
                                    small: true
                                    text: "×"
                                    variant: "danger"
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: page.deletePreset(modelData.id)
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
                        width: parent.width - 118
                        text: page.presetName
                        placeholderText: "Custom preset name"
                        onEditingFinished: page.presetName = text
                        Binding { target: presetNameField; property: "text"; value: page.presetName }
                    }
                    NButton {
                        width: 110
                        small: true
                        text: "Save current"
                        variant: "ghost"
                        onClicked: page.savePreset()
                    }
                }
            }

            // ---------------------------------------------------------- live status
            NCard {
                width: parent.width
                title: "Live stream status"
                icon: "spark"

                Column {
                    width: parent.width
                    spacing: 8

                    NRow { label: "Status"; description: App.streamState; NBadge { text: App.streaming ? "Live" : (App.streamReconnecting ? "Reconnecting" : "Offline"); tint: App.streaming ? Theme.success : (App.streamReconnecting ? Theme.warning : Theme.textFaint); dot: true } }
                    NRow { label: "Destination"; description: App.streamDestinationName + (App.stream.keyConfigured ? " · key saved" : " · no key") }
                    NRow { label: "Duration"; description: App.streaming ? App.streamTime : "--" }
                    NRow { label: "Current bitrate"; description: App.streaming ? App.streamBitrate + " (" + App.streamCurrentKbps + " kbit/s video + audio)" : "--" }
                    NRow { label: "Target bitrate"; description: App.streamTargetKbps > 0 ? App.streamTargetKbps + " kbit/s" : "--" }
                    NRow { label: "Network upload"; description: App.streaming ? App.streamUploadKbps + " kbit/s" : "--" }
                    NRow { label: "Network stability"; description: App.streaming ? Math.round(App.streamStability) + "%" : "--" }
                    NRow { label: "Encoder"; description: App.streamEncoder.length > 0 ? App.streamEncoder + " · " + App.streamEncodeMs.toFixed(1) + " ms" : "--" }
                    NRow { label: "Encoder FPS"; description: App.streaming ? App.streamFps.toFixed(1) + " FPS" : "--" }
                    NRow { label: "Capture FPS"; description: App.captureFps > 0 ? App.captureFps.toFixed(1) + " FPS" : "--" }
                    NRow { label: "Audio"; description: App.streaming ? (App.streamAudioActive ? "Active" : "Waiting for audio") : "Idle" }
                    NRow {
                        visible: App.streamReconnecting || App.streamReconnectAttempt > 0
                        label: "Reconnection"
                        description: "Attempt " + App.streamReconnectAttempt + " of " + App.streamReconnectMax
                    }
                }

                Rectangle { width: parent.width; height: 1; color: Theme.border }

                Row {
                    width: parent.width
                    spacing: 8
                    NStat {
                        width: (parent.width - 24) / 4
                        label: "Network drops"
                        value: App.streaming ? String(App.streamNetworkDropped) : "--"
                        valueColor: App.streamNetworkDropped > 0 ? Theme.warning : Theme.text
                    }
                    NStat {
                        width: (parent.width - 24) / 4
                        label: "Encoder drops"
                        value: App.streaming ? String(App.streamEncoderDropped) : "--"
                        valueColor: App.streamEncoderDropped > 0 ? Theme.warning : Theme.text
                    }
                    NStat {
                        width: (parent.width - 24) / 4
                        label: "Encoder lag"
                        value: App.streaming ? String(App.streamEncoderLag) : "--"
                        valueColor: App.streamEncoderLag > 0 ? Theme.warning : Theme.text
                    }
                    NStat {
                        width: (parent.width - 24) / 4
                        label: "Capture drops"
                        value: App.streaming ? String(App.streamCaptureDropped) : "--"
                        valueColor: App.streamCaptureDropped > 0 ? Theme.warning : Theme.text
                    }
                }
                Text {
                    text: "Dropped-frame causes are tracked separately: network backpressure, encoder drops/lag and capture/render lag are not combined."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }

            // ---------------------------------------------------------- reconnection
            NCard {
                width: parent.width
                title: "Reconnection & options"
                icon: "refresh"

                Row {
                    width: parent.width
                    spacing: 8
                    NSwitch {
                        checked: App.stream.autoReconnect
                        onToggled: function(value) { page.applyOptions({ auto_reconnect: value }) }
                    }
                    Text {
                        text: "Reconnect automatically after a connection loss"
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        width: parent.width - 60
                        wrapMode: Text.WordWrap
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                NRow {
                    label: "Maximum attempts"
                    description: "0 stops retrying immediately; up to 50"
                    NField {
                        id: reconnectMaxField
                        numeric: true
                        fieldWidth: 80
                        text: App.stream.reconnectMaxAttempts
                        onEditingFinished: page.applyOptions({ reconnect_max_attempts: parseInt(text) })
                        Binding { target: reconnectMaxField; property: "text"; value: App.stream.reconnectMaxAttempts }
                    }
                }
                NRow {
                    label: "First delay"
                    description: "Milliseconds before the first retry (250-60000)"
                    NField {
                        id: reconnectInitialField
                        numeric: true
                        fieldWidth: 100
                        text: App.stream.reconnectInitialDelayMs
                        onEditingFinished: page.applyOptions({ reconnect_initial_delay_ms: parseInt(text) })
                        Binding { target: reconnectInitialField; property: "text"; value: App.stream.reconnectInitialDelayMs }
                    }
                }
                NRow {
                    label: "Maximum delay"
                    description: "Retries back off exponentially up to this delay"
                    NField {
                        id: reconnectMaxDelayField
                        numeric: true
                        fieldWidth: 100
                        text: App.stream.reconnectMaxDelayMs
                        onEditingFinished: page.applyOptions({ reconnect_max_delay_ms: parseInt(text) })
                        Binding { target: reconnectMaxDelayField; property: "text"; value: App.stream.reconnectMaxDelayMs }
                    }
                }
                Text {
                    text: "Invalid keys and authentication failures are not retried. Encoder and configuration failures stop with an explanation. Stopping cancels any pending reconnect."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }

            // ---------------------------------------------------------- error history
            NCard {
                visible: App.streamErrors.length > 0
                width: parent.width
                title: "Recent stream errors"
                icon: "warning"

                Column {
                    width: parent.width
                    spacing: 6
                    Repeater {
                        model: App.streamErrors
                        Column {
                            width: parent.width
                            spacing: 1
                            Text {
                                text: modelData.time + " · " + modelData.kind
                                color: Theme.textFaint
                                font.family: Theme.fontFamily
                                font.pixelSize: 10
                            }
                            Text {
                                text: modelData.message
                                color: Theme.warning
                                font.family: Theme.fontFamily
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                                width: parent.width
                            }
                        }
                    }
                }
            }
        }
    }
}
