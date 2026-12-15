import QtQuick

NPage {
    id: page
    title: "Recordings"
    subtitle: App.recordingsDir

    property string pendingDeletePath: ""
    property string renamePath: ""
    property string detailsPath: ""
    property string searchText: ""
    property int sortIndex: 0
    property bool sortDesc: true
    readonly property var sortFields: ["date", "size", "duration", "name"]
    property var details: detailsPath !== "" ? App.recordingDetailsForPath(detailsPath) : ({})

    function applySort() {
        App.recordings.setSort(page.sortFields[page.sortIndex], page.sortDesc)
    }

    function baseName(path) {
        return path.substring(path.lastIndexOf("/") + 1)
    }

    Component.onCompleted: {
        page.searchText = ""
        page.sortIndex = 0
        page.sortDesc = true
        App.recordings.setSearch("")
        App.recordings.setSort("date", true)
    }

    Row {
        width: parent.width
        spacing: 10
        NButton {
            text: "Open folder"
            icon: "folder"
            small: true
            onClicked: App.openRecordingsFolder()
        }
        NButton {
            text: "Refresh"
            icon: "refresh"
            small: true
            variant: "ghost"
            onClicked: App.refreshRecordings()
        }
        NButton {
            visible: App.recoveryCount > 0
            text: "Repair " + App.recoveryCount + " interrupted"
            icon: "warning"
            small: true
            variant: "soft"
            onClicked: App.recoverAll()
        }
        Item { width: 1; height: 1 }
        NField {
            id: searchField
            width: 230
            fieldWidth: 230
            placeholderText: "Search recordings…"
            text: page.searchText
            onTextChanged: {
                page.searchText = text
                App.recordings.setSearch(text)
            }
        }
        NSegmented {
            model: ["Date", "Size", "Duration", "Name"]
            currentIndex: page.sortIndex
            onActivated: function(index) {
                page.sortIndex = index
                page.applySort()
            }
        }
        NButton {
            text: page.sortDesc ? "↓ Desc" : "↑ Asc"
            small: true
            variant: "ghost"
            onClicked: {
                page.sortDesc = !page.sortDesc
                page.applySort()
            }
        }
        NBadge {
            text: App.recordings.fileCount + (App.recordings.fileCount === App.recordings.totalFileCount
                                              ? " files"
                                              : " of " + App.recordings.totalFileCount + " files")
            tint: Theme.textDim
        }
    }

    NCard {
        width: parent.width
        title: "Storage"
        icon: "folder"
        subtitle: "Recordings are never deleted without your confirmation."

        Row {
            width: parent.width
            spacing: 24

            NStat {
                width: (parent.width - 96) / 4
                label: "Folder"
                value: App.recordingsDir
                hint: App.storageLow ? "Low space" : "Writable"
                valueColor: App.storageLow ? Theme.warning : Theme.text
            }
            NStat {
                width: (parent.width - 96) / 4
                label: "Free space"
                value: App.diskFreeText
                hint: "of " + App.diskTotalText
                valueColor: App.storageLow ? Theme.warning : Theme.success
            }
            NStat {
                width: (parent.width - 96) / 4
                label: "Estimated use"
                value: App.recordingSizeEstimate
                hint: "quality modes are estimates"
            }
            NStat {
                width: (parent.width - 96) / 4
                label: "Files"
                value: String(App.recordings.totalFileCount)
                hint: "MKV and MP4"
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

        Row {
            spacing: 10
            NButton {
                text: "Open folder"
                icon: "folder"
                small: true
                onClicked: App.openRecordingsFolder()
            }
            NButton {
                text: "Storage settings"
                icon: "settings"
                small: true
                variant: "ghost"
                onClicked: Nav.page = 9
            }
            NBadge {
                text: App.general.filenamePreview
                tint: Theme.textFaint
            }
        }
    }

    Rectangle {
        visible: page.pendingDeletePath !== ""
        width: parent.width
        height: 54
        radius: Theme.radiusSm
        color: Theme.dangerSoft
        border.width: 1
        border.color: "#6A2A33"

        Row {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 10
            spacing: 12
            Text {
                width: parent.width - 240
                text: page.pendingDeletePath !== ""
                      ? "Delete " + page.baseName(page.pendingDeletePath) + "? This cannot be undone."
                      : ""
                color: "#FFC9CF"
                font.family: Theme.fontFamily
                font.pixelSize: 12
                elide: Text.ElideMiddle
                anchors.verticalCenter: parent.verticalCenter
            }
            NButton {
                text: "Delete"
                variant: "danger"
                small: true
                anchors.verticalCenter: parent.verticalCenter
                onClicked: {
                    const path = page.pendingDeletePath
                    App.removeRecordingPath(path)
                    if (page.detailsPath === path)
                        page.detailsPath = ""
                    if (page.renamePath === path)
                        page.renamePath = ""
                    page.pendingDeletePath = ""
                }
            }
            NButton {
                text: "Cancel"
                variant: "ghost"
                small: true
                anchors.verticalCenter: parent.verticalCenter
                onClicked: page.pendingDeletePath = ""
            }
        }
    }

    Rectangle {
        visible: page.renamePath !== ""
        width: parent.width
        height: 58
        radius: Theme.radiusSm
        color: Theme.surfaceAlt
        border.width: 1
        border.color: Theme.borderStrong

        Row {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 10
            spacing: 10
            Text {
                text: "New name"
                color: Theme.textDim
                font.family: Theme.fontFamily
                font.pixelSize: 12
                anchors.verticalCenter: parent.verticalCenter
            }
            NField {
                id: renameField
                width: 360
                fieldWidth: 360
                text: page.renamePath !== "" ? page.baseName(page.renamePath) : ""
                anchors.verticalCenter: parent.verticalCenter
                onAccepted: renameButton.clicked()
            }
            NButton {
                id: renameButton
                text: "Rename"
                small: true
                anchors.verticalCenter: parent.verticalCenter
                onClicked: {
                    const path = page.renamePath
                    if (App.renameRecordingPath(path, renameField.text)) {
                        page.renamePath = ""
                        if (page.detailsPath === path)
                            page.detailsPath = ""
                    }
                }
            }
            NButton {
                text: "Cancel"
                small: true
                variant: "ghost"
                anchors.verticalCenter: parent.verticalCenter
                onClicked: page.renamePath = ""
            }
            Text {
                text: "The file stays in " + App.recordingsDir
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: 10
                elide: Text.ElideRight
                width: Math.max(0, parent.width - 620)
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    NCard {
        visible: page.detailsPath !== ""
        width: parent.width
        title: "Recording details"
        icon: "info"
        subtitle: "Metadata is read from the file. The recording is not changed."

        Grid {
            width: parent.width
            columns: 4
            rowSpacing: 14
            columnSpacing: 16
            NStat { width: (parent.width - 48) / 4; label: "Name"; value: page.details.name ? page.details.name : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Resolution"; value: page.details.resolution ? page.details.resolution : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Frame rate"; value: page.details.fps ? page.details.fps + " FPS" : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Codec"; value: page.details.codec ? page.details.codec : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Bitrate"; value: page.details.bitrate ? page.details.bitrate : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Audio"; value: page.details.audioTracks !== undefined ? page.details.audioTracks + " track(s)" : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Size"; value: page.details.sizeText ? page.details.sizeText : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Duration"; value: page.details.durationText ? page.details.durationText : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Recorded"; value: page.details.dateText ? page.details.dateText : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Location"; value: page.details.location ? page.details.location : "--" }
            NStat { width: (parent.width - 48) / 4; label: "Metadata"; value: page.details.valid ? "Readable" : "Unreadable"; valueColor: page.details.valid ? Theme.success : Theme.warning }
            NStat { width: (parent.width - 48) / 4; label: "Audio codec"; value: page.details.audioCodec ? page.details.audioCodec : "--" }
        }

        Text {
            width: parent.width
            text: page.details.path ? page.details.path : ""
            color: Theme.textFaint
            font.family: Theme.monoFamily
            font.pixelSize: 10
            elide: Text.ElideMiddle
        }

        Row {
            spacing: 10
            NButton {
                text: "Play"
                small: true
                onClicked: App.playRecordingPath(page.detailsPath)
            }
            NButton {
                text: "Open location"
                small: true
                variant: "ghost"
                onClicked: App.openRecordingLocationPath(page.detailsPath)
            }
            NButton {
                text: "Close"
                small: true
                variant: "ghost"
                onClicked: page.detailsPath = ""
            }
        }
    }

    Flow {
        id: grid
        width: parent.width
        spacing: 16

        Repeater {
            model: App.recordings

            Rectangle {
                id: tile
                width: (grid.width - 32) / 3
                height: 300
                radius: Theme.radius
                color: Theme.surface
                border.width: 1
                border.color: hoverTile.hovered ? Theme.borderStrong : Theme.border

                Rectangle {
                    width: parent.width - 2
                    height: (parent.width - 2) * 9 / 16
                    x: 1
                    y: 1
                    radius: Theme.radius - 1
                    color: Theme.bgDeep
                    clip: true

                    Image {
                        anchors.fill: parent
                        source: thumbnail
                        asynchronous: true
                        fillMode: Image.PreserveAspectCrop
                    }

                    Column {
                        anchors.centerIn: parent
                        spacing: 6
                        visible: status !== Image.Ready
                        NIcon { name: "video"; size: 26; opacity: 0.3; anchors.horizontalCenter: parent.horizontalCenter }
                        Text {
                            text: resolution
                            color: Theme.textFaint
                            font.family: Theme.fontFamily
                            font.pixelSize: 11
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                    }

                    NBadge {
                        text: durationText
                        tint: Theme.text
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: 8
                    }
                    NBadge {
                        visible: recovered
                        text: "recovered"
                        tint: Theme.warning
                        anchors.left: parent.left
                        anchors.bottom: parent.bottom
                        anchors.margins: 8
                    }
                }

                Column {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 12
                    spacing: 4

                    Text {
                        text: name
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        elide: Text.ElideMiddle
                        width: parent.width
                    }
                    Text {
                        text: resolution + " · " + fps + " FPS · " + codec + " · " + sizeText
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        elide: Text.ElideRight
                        width: parent.width
                    }
                    Text {
                        text: dateText + " · " + audioTracks + " audio"
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        elide: Text.ElideRight
                        width: parent.width
                    }
                    Text {
                        text: location
                        color: Theme.textFaint
                        font.family: Theme.fontFamily
                        font.pixelSize: 10
                        elide: Text.ElideMiddle
                        width: parent.width
                    }

                    Row {
                        spacing: 6
                        NButton {
                            text: "Play"
                            small: true
                            onClicked: App.playRecordingPath(path)
                        }
                        NButton {
                            text: "Folder"
                            small: true
                            variant: "ghost"
                            onClicked: App.openRecordingLocationPath(path)
                        }
                        NButton {
                            text: "Rename"
                            small: true
                            variant: "ghost"
                            onClicked: {
                                page.renamePath = path
                                page.pendingDeletePath = ""
                            }
                        }
                        NButton {
                            text: "Delete"
                            small: true
                            variant: "ghost"
                            onClicked: {
                                page.pendingDeletePath = path
                                page.renamePath = ""
                            }
                        }
                        NButton {
                            text: "Details"
                            small: true
                            variant: "ghost"
                            onClicked: page.detailsPath = path
                        }
                    }
                }

                HoverHandler { id: hoverTile }
            }
        }
    }

    Rectangle {
        visible: App.recordings.fileCount === 0
        width: parent.width
        height: 200
        radius: Theme.radius
        color: Theme.surface
        border.width: 1
        border.color: Theme.border

        Column {
            anchors.centerIn: parent
            spacing: 10
            NIcon { name: "library"; size: 38; opacity: 0.3; anchors.horizontalCenter: parent.horizontalCenter }
            Text {
                text: page.searchText !== "" ? "No recordings match your search" : "No recordings yet"
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: 14
                anchors.horizontalCenter: parent.horizontalCenter
            }
            Text {
                text: page.searchText !== ""
                      ? "Clear the search to see every file."
                      : "Files land in " + App.recordingsDir
                color: Theme.textFaint
                font.family: Theme.fontFamily
                font.pixelSize: 11
                anchors.horizontalCenter: parent.horizontalCenter
            }
            NButton {
                text: page.searchText !== "" ? "Clear search" : "Go to Home"
                small: true
                variant: "ghost"
                anchors.horizontalCenter: parent.horizontalCenter
                onClicked: {
                    if (page.searchText !== "") {
                        page.searchText = ""
                        searchField.text = ""
                        App.recordings.setSearch("")
                    } else {
                        Nav.page = 0
                    }
                }
            }
        }
    }
}
