import QtQuick

NPage {
    id: page
    title: "Profiles"
    subtitle: "Unified recording, streaming, VR and combined profiles. Per-game assignments and safe automatic switching."

    property var profiles: App.unifiedProfiles
    property string selectedId: App.activeProfileId
    property string categoryFilter: "All"
    property string matchType: "name"
    property bool autoStartRecording: false
    property bool autoStartStreaming: false
    property bool confirmDelete: false
    property bool confirmResetAll: false
    property bool overwriteImport: false
    property string initName: ""
    property string initType: "combined"
    property string initCategory: ""
    property string initNote: ""

    readonly property var selectedProfile: {
        var list = profiles || []
        for (var i = 0; i < list.length; ++i)
            if (list[i].id === selectedId) return list[i]
        return list.length > 0 ? list[0] : ({})
    }
    readonly property var categories: {
        var list = profiles || []
        var out = ["All"]
        for (var i = 0; i < list.length; ++i) {
            var c = list[i].category || "Uncategorised"
            if (out.indexOf(c) < 0) out.push(c)
        }
        return out
    }
    readonly property var visibleProfiles: {
        var list = profiles || []
        if (categoryFilter === "All") return list
        return list.filter(function(p) { return (p.category || "Uncategorised") === categoryFilter })
    }
    readonly property var typeLabels: ["Combined", "Recording", "Streaming", "VR"]
    readonly property var typeValues: ["combined", "recording", "streaming", "vr"]
    readonly property var matchLabels: ["Application name", "Process name", "Executable path", "Application id", "Regular expression"]
    readonly property var matchValues: ["name", "process", "exe", "app_id", "regex"]
    readonly property var assignments: App.gameProfileAssignments
    readonly property var detected: App.detectedGames
    readonly property var optimization: App.optimizationSettingsMap

    onSelectedIdChanged: confirmDelete = false

    Row {
        width: parent.width
        spacing: 16

        Column {
            width: 400
            spacing: 16

            NCard {
                width: parent.width
                title: "Profile library"
                icon: "spark"
                subtitle: (profiles || []).length + " profiles · " + App.activeProfileName

                Row {
                    width: parent.width
                    spacing: 10
                    NPicker {
                        width: parent.width - 130
                        compact: true
                        options: page.categories
                        value: page.categoryFilter
                        onChosen: function(index) { page.categoryFilter = page.categories[index] }
                    }
                    NButton {
                        text: "Refresh"
                        small: true
                        variant: "ghost"
                        onClicked: { page.profiles = App.unifiedProfiles }
                    }
                }

                Column {
                    width: parent.width
                    spacing: 8
                    Repeater {
                        model: page.visibleProfiles
                        Rectangle {
                            width: parent.width
                            height: rowColumn.implicitHeight + 18
                            radius: Theme.radiusSm
                            color: modelData.id === page.selectedProfile.id ? Theme.accentSoft : Theme.surfaceAlt
                            border.width: 1
                            border.color: modelData.id === (page.selectedProfile.id || "") ? Theme.accent : Theme.border
                            Column {
                                id: rowColumn
                                x: 12
                                y: 9
                                width: parent.width - 24
                                spacing: 4
                                Row {
                                    width: parent.width
                                    spacing: 8
                                    Text {
                                        text: modelData.name
                                        color: Theme.text
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 13
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                        width: parent.width - badges.width - 8
                                    }
                                    Row {
                                        id: badges
                                        spacing: 4
                                        NBadge { visible: modelData.active === true; text: "Active"; tint: Theme.success }
                                        NBadge { visible: modelData.is_default === true; text: "Default"; tint: Theme.cyan }
                                        NBadge { visible: modelData.builtin === true; text: "Built-in"; tint: Theme.textFaint }
                                    }
                                }
                                Text {
                                    text: (modelData.type_label || modelData.type) + " · " + (modelData.category || "Uncategorised")
                                    color: Theme.textDim
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 11
                                }
                                Text {
                                    text: modelData.summary || ""
                                    color: Theme.textFaint
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                    width: parent.width
                                }
                                Text {
                                    visible: (modelData.assigned_applications || []).length > 0
                                    text: "Games: " + (modelData.assigned_applications || []).join(", ")
                                    color: Theme.textFaint
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                    width: parent.width
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    page.selectedId = modelData.id
                                    page.initName = modelData.name
                                    page.initType = modelData.type
                                    page.initCategory = modelData.category === "Uncategorised" ? "" : modelData.category
                                    page.initNote = modelData.note || ""
                                }
                            }
                        }
                    }
                    Text {
                        visible: (page.visibleProfiles || []).length === 0
                        text: "No profiles in this category."
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                    }
                }
            }

            NCard {
                width: parent.width
                title: "Create or edit"
                icon: "plus"
                subtitle: "Create captures the current recording, streaming and VR configuration. Built-in profiles can be duplicated but not edited."

                NField {
                    id: nameField
                    width: parent.width
                    fieldWidth: parent.width
                    placeholderText: "Profile name"
                    text: page.initName
                }
                NPicker {
                    width: parent.width
                    options: page.typeLabels
                    values: page.typeValues
                    value: page.initType
                    onChosen: function(index) { page.initType = page.typeValues[index] }
                }
                NField {
                    id: categoryField
                    width: parent.width
                    fieldWidth: parent.width
                    placeholderText: "Category (optional)"
                    text: page.initCategory
                }
                NField {
                    id: noteField
                    width: parent.width
                    fieldWidth: parent.width
                    placeholderText: "Note or description"
                    text: page.initNote
                }
                Row {
                    spacing: 10
                    NButton {
                        text: "Create from current settings"
                        icon: "plus"
                        small: true
                        variant: "primary"
                        onClicked: {
                            if (App.createProfileFromCurrent(nameField.text, page.initType, categoryField.text, noteField.text)) {
                                nameField.text = ""
                                noteField.text = ""
                            }
                        }
                    }
                }
                Row {
                    spacing: 10
                    NButton {
                        text: "Save details"
                        icon: "check"
                        small: true
                        variant: "soft"
                        enabled: page.selectedProfile.id !== undefined
                                 && page.selectedProfile.builtin !== true
                                 && nameField.text.trim().length > 0
                        onClicked: App.updateProfileDetails(page.selectedProfile.id, nameField.text,
                                                               categoryField.text, noteField.text)
                    }
                    NButton {
                        text: "Update selected from current"
                        icon: "check"
                        small: true
                        variant: "soft"
                        enabled: page.selectedProfile.id !== undefined && page.selectedProfile.builtin !== true
                        onClicked: App.updateProfileFromCurrent(page.selectedProfile.id)
                    }
                }
                Text {
                    width: parent.width
                    text: "Profiles never contain stream keys or stream URLs. Destinations are referenced by id, name and provider; keys and URLs stay in the live destination settings or keyring."
                    color: Theme.textFaint
                    font.family: Theme.fontFamily
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                }
            }
        }

        Column {
            width: parent.width - 416
            spacing: 16

            NCard {
                width: parent.width
                title: page.selectedProfile.name || "Select a profile"
                icon: "spark"
                subtitle: page.selectedProfile.note || "No description"
                visible: page.selectedProfile.id !== undefined

                Row {
                    width: parent.width
                    spacing: 10
                    NButton {
                        text: page.selectedProfile.active ? "Active" : "Activate"
                        icon: "check"
                        small: true
                        variant: page.selectedProfile.active ? "success" : "primary"
                        enabled: !page.selectedProfile.active
                        onClicked: App.applyUnifiedProfile(page.selectedProfile.id)
                    }
                    NButton {
                        text: "Set default"
                        icon: "check"
                        small: true
                        variant: "soft"
                        enabled: !page.selectedProfile.is_default
                        onClicked: App.setDefaultProfileById(page.selectedProfile.id)
                    }
                    NButton {
                        text: "Duplicate"
                        icon: "library"
                        small: true
                        variant: "soft"
                        onClicked: {
                            var base = page.selectedProfile.name || "Profile"
                            App.duplicateProfileById(page.selectedProfile.id, base + " Copy")
                        }
                    }
                    NButton {
                        text: page.confirmDelete ? "Confirm delete" : "Delete"
                        icon: "trash"
                        small: true
                        variant: "danger"
                        enabled: page.selectedProfile.builtin !== true
                        onClicked: {
                            if (!page.confirmDelete) {
                                page.confirmDelete = true
                            } else {
                                App.deleteProfileById(page.selectedProfile.id)
                                page.confirmDelete = false
                            }
                        }
                    }
                }

                Row {
                    width: parent.width
                    spacing: 18
                    NStat { width: (parent.width - 54) / 4; label: "Type"; value: page.selectedProfile.type_label || "Combined" }
                    NStat { width: (parent.width - 54) / 4; label: "Category"; value: page.selectedProfile.category || "Uncategorised" }
                    NStat { width: (parent.width - 54) / 4; label: "Assigned"; value: ((page.selectedProfile.assigned_applications || []).join(", ") || "None") }
                    NStat { width: (parent.width - 54) / 4; label: "Last used"; value: page.selectedProfile.last_used_at ? String(page.selectedProfile.last_used_at).replace("T", " ").substring(0, 16) : "Never" }
                }

                Column {
                    width: parent.width
                    spacing: 8
                    visible: page.selectedProfile.recording !== undefined
                    Text { text: "Recording"; color: Theme.text; font.family: Theme.fontFamily; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text {
                        text: (page.selectedProfile.recording || {}).summary + " · audio: " + (page.selectedProfile.recording || {}).audio + " · container: " + (page.selectedProfile.recording || {}).container
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        width: parent.width
                    }
                }
                Column {
                    width: parent.width
                    spacing: 8
                    visible: page.selectedProfile.streaming !== undefined
                    Text { text: "Streaming"; color: Theme.text; font.family: Theme.fontFamily; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text {
                        text: (page.selectedProfile.streaming || {}).summary + " · audio: " + (page.selectedProfile.streaming || {}).audio + " · destination: " + (page.selectedProfile.streaming || {}).destination
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        width: parent.width
                    }
                }
                Column {
                    width: parent.width
                    spacing: 8
                    visible: page.selectedProfile.vr !== undefined
                    Text { text: "VR"; color: Theme.text; font.family: Theme.fontFamily; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text {
                        text: (page.selectedProfile.vr || {}).summary + " · runtime: " + ((page.selectedProfile.vr || {}).preferred_runtime || "auto") + " · source: " + ((page.selectedProfile.vr || {}).capture_source || "mirror")
                        color: Theme.textDim
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        width: parent.width
                    }
                }

                Row {
                    width: parent.width
                    spacing: 10
                    NField {
                        id: renameField
                        width: 240
                        fieldWidth: 240
                        placeholderText: "New name"
                    }
                    NButton {
                        text: "Rename"
                        small: true
                        variant: "soft"
                        enabled: renameField.text.trim().length > 0 && page.selectedProfile.builtin !== true
                        onClicked: {
                            if (App.renameProfileById(page.selectedProfile.id, renameField.text)) {
                                renameField.text = ""
                            }
                        }
                    }
                }
                Row {
                    spacing: 10
                    NButton {
                        text: "Reset all settings"
                        icon: "warning"
                        small: true
                        variant: page.confirmResetAll ? "danger" : "soft"
                        onClicked: {
                            if (!page.confirmResetAll) {
                                page.confirmResetAll = true
                            } else {
                                App.resetSettings("all")
                                page.confirmResetAll = false
                            }
                        }
                    }
                    NButton {
                        visible: page.confirmResetAll
                        text: "Cancel"
                        small: true
                        variant: "ghost"
                        onClicked: page.confirmResetAll = false
                    }
                }
            }

            NCard {
                width: parent.width
                title: "Per-game profiles"
                icon: "spark"
                subtitle: "Automatic switching never interrupts active recording or streaming and never starts outputs unless enabled on the assignment."

                NRow {
                    label: "Automatic profile switching"
                    description: App.autoProfileSwitching
                                 ? ("On" + (App.activeGameName !== "" ? " · active game: " + App.activeGameName : ""))
                                 : "Off — games do not switch profiles"
                    NSwitch {
                        checked: App.autoProfileSwitching
                        onToggled: function(value) { App.setAutoSwitchEnabled(value) }
                    }
                }

                Row {
                    width: parent.width
                    spacing: 8
                    NField { id: appField; width: 190; fieldWidth: 190; placeholderText: "Application / game name" }
                    NPicker {
                        width: 170
                        compact: true
                        options: page.matchLabels
                        values: page.matchValues
                        value: page.matchType
                        onChosen: function(index) { page.matchType = page.matchValues[index] }
                    }
                    NField { id: patternField; width: 170; fieldWidth: 170; placeholderText: "Match pattern (optional)" }
                }
                Row {
                    width: parent.width
                    spacing: 14
                    Row {
                        spacing: 6
                        NCheck {
                            checked: page.autoStartRecording
                            onToggled: function(value) { page.autoStartRecording = value }
                        }
                        Text { text: "Start recording on launch"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
                    }
                    Row {
                        spacing: 6
                        NCheck {
                            checked: page.autoStartStreaming
                            onToggled: function(value) { page.autoStartStreaming = value }
                        }
                        Text { text: "Start streaming on launch"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
                    }
                    NButton {
                        text: "Assign selected profile"
                        icon: "plus"
                        small: true
                        variant: "primary"
                        enabled: appField.text.trim().length > 0 && page.selectedProfile.id !== undefined
                        onClicked: {
                            if (App.assignProfileToGame(page.selectedProfile.id, appField.text,
                                                        page.matchType,
                                                        patternField.text.trim().length > 0 ? patternField.text : appField.text,
                                                        page.autoStartRecording, page.autoStartStreaming)) {
                                appField.text = ""
                                patternField.text = ""
                                page.autoStartRecording = false
                                page.autoStartStreaming = false
                            }
                        }
                    }
                }

                Column {
                    width: parent.width
                    spacing: 6
                    Repeater {
                        model: page.assignments
                        Rectangle {
                            width: parent.width
                            height: assignRow.implicitHeight + 12
                            radius: Theme.radiusSm
                            color: Theme.surfaceAlt
                            border.width: 1
                            border.color: Theme.border
                            Row {
                                id: assignRow
                                x: 10
                                y: 6
                                width: parent.width - 20
                                spacing: 10
                                Column {
                                    width: parent.width - removeButton.width - 100
                                    spacing: 2
                                    Text { text: modelData.application + " → " + modelData.profile_name; color: Theme.text; font.family: Theme.fontFamily; font.pixelSize: 12; font.weight: Font.Medium; elide: Text.ElideRight; width: parent.width }
                                    Text { text: (modelData.match_type || "name") + " matches \"" + modelData.pattern + "\"" + (modelData.auto_start_recording ? " · auto record" : "") + (modelData.auto_start_streaming ? " · auto stream" : ""); color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; elide: Text.ElideRight; width: parent.width }
                                }
                                NBadge {
                                    visible: modelData.running === true
                                    text: "Running"
                                    tint: Theme.success
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                NButton {
                                    id: removeButton
                                    text: "Remove"
                                    small: true
                                    variant: "ghost"
                                    anchors.verticalCenter: parent.verticalCenter
                                    onClicked: App.removeProfileAssignmentById(modelData.id)
                                }
                            }
                        }
                    }
                    Text {
                        visible: (page.assignments || []).length === 0
                        text: "No game assignments yet."
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                    }
                }

                Row {
                    width: parent.width
                    spacing: 10
                    Text {
                        text: "Detected games/applications"
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    NButton {
                        text: "Refresh"
                        small: true
                        variant: "ghost"
                        onClicked: App.refreshDetectedGames()
                    }
                }
                Column {
                    width: parent.width
                    spacing: 4
                    Repeater {
                        model: page.detected
                        Row {
                            width: parent.width
                            spacing: 8
                            Text {
                                text: modelData.name + (modelData.vr ? " (VR)" : "") + (modelData.exe ? " · " + modelData.exe : "")
                                color: Theme.textDim
                                font.family: Theme.fontFamily
                                font.pixelSize: 11
                                elide: Text.ElideRight
                                width: parent.width - 130
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            NButton {
                                text: "Assign selected"
                                small: true
                                variant: "ghost"
                                onClicked: App.assignProfileToGame(page.selectedProfile.id, modelData.name, "name", modelData.name, false, false)
                            }
                        }
                    }
                    Text {
                        visible: (page.detected || []).length === 0
                        text: "No games detected right now. Games are matched by name, process, executable, application id or a regular expression."
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        width: parent.width
                    }
                }
            }

            NCard {
                width: parent.width
                title: "Import and export"
                icon: "library"
                subtitle: "Exported profiles are validated JSON and contain no stream keys. Imports cannot run commands or modify unrelated files."

                NButton {
                    text: "Export selected profile"
                    icon: "library"
                    small: true
                    variant: "soft"
                    enabled: page.selectedProfile.id !== undefined
                    onClicked: {
                        exportArea.text = App.exportProfileJsonText(page.selectedProfile.id)
                    }
                }
                Rectangle {
                    width: parent.width
                    height: 150
                    radius: Theme.radiusSm
                    color: Theme.surfaceAlt
                    border.width: 1
                    border.color: Theme.border
                    Flickable {
                        anchors.fill: parent
                        anchors.margins: 8
                        clip: true
                        contentWidth: width
                        contentHeight: exportArea.implicitHeight
                        TextEdit {
                            id: exportArea
                            width: parent.width
                            readOnly: true
                            selectByMouse: true
                            color: Theme.textDim
                            font.family: Theme.monoFamily
                            font.pixelSize: 10
                            wrapMode: TextEdit.WrapAnywhere
                            text: "Exported profile JSON appears here."
                        }
                    }
                }
                Rectangle {
                    width: parent.width
                    height: 120
                    radius: Theme.radiusSm
                    color: Theme.surfaceAlt
                    border.width: 1
                    border.color: Theme.border
                    Flickable {
                        anchors.fill: parent
                        anchors.margins: 8
                        clip: true
                        contentWidth: width
                        contentHeight: Math.max(importArea.implicitHeight, height)
                        TextEdit {
                            id: importArea
                            width: parent.width
                            selectByMouse: true
                            color: Theme.text
                            font.family: Theme.monoFamily
                            font.pixelSize: 10
                            wrapMode: TextEdit.WrapAnywhere
                            text: ""
                        }
                    }
                }
                Row {
                    spacing: 10
                    NButton {
                        text: "Import profile JSON"
                        icon: "plus"
                        small: true
                        variant: "primary"
                        enabled: importArea.text.trim().length > 0
                        onClicked: {
                            if (App.importProfileJsonText(importArea.text, page.overwriteImport)) {
                                importArea.text = ""
                                page.overwriteImport = false
                            }
                        }
                    }
                    NButton {
                        text: page.overwriteImport ? "Overwrite existing: on" : "Overwrite existing: off"
                        small: true
                        variant: page.overwriteImport ? "danger" : "soft"
                        onClicked: page.overwriteImport = !page.overwriteImport
                    }
                }
            }
        }
    }
}
