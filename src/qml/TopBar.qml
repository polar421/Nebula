import QtQuick

Rectangle {
    id: topBar
    color: Theme.bg
    border.width: 0

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Theme.border
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: 26
        anchors.verticalCenter: parent.verticalCenter
        spacing: 10
        Rectangle {
            visible: !App.recording && !App.streaming
            width: 8; height: 8; radius: 4
            color: App.previewActive ? Theme.success : Theme.textFaint
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            visible: !App.recording && !App.streaming
            text: App.captureLabel
            color: Theme.textDim
            font.family: Theme.fontFamily
            font.pixelSize: 12
            font.weight: Font.Medium
            anchors.verticalCenter: parent.verticalCenter
        }
        Rectangle {
            visible: App.recording
            width: 8; height: 8; radius: 4
            color: Theme.danger
            anchors.verticalCenter: parent.verticalCenter
            SequentialAnimation on opacity {
                running: App.recording
                loops: Animation.Infinite
                NumberAnimation { to: 0.35; duration: 700 }
                NumberAnimation { to: 1; duration: 700 }
            }
        }
        Text {
            visible: App.recording
            text: "REC " + App.recordingTime
            color: "#FFB7BF"
            font.family: Theme.fontFamily
            font.pixelSize: 12
            font.weight: Font.Medium
            anchors.verticalCenter: parent.verticalCenter
        }
        Rectangle {
            visible: App.streaming
            width: 8; height: 8; radius: 4
            color: Theme.success
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            visible: App.streaming
            text: "LIVE " + App.streamTime
            color: "#9DF5D3"
            font.family: Theme.fontFamily
            font.pixelSize: 12
            font.weight: Font.Medium
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            visible: !App.recording && !App.streaming
            text: App.captureDetail
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            anchors.verticalCenter: parent.verticalCenter
            elide: Text.ElideRight
            width: Math.min(implicitWidth, 380)
        }
    }

    Row {
        anchors.right: parent.right
        anchors.rightMargin: 22
        anchors.verticalCenter: parent.verticalCenter
        spacing: 10

        NPicker {
            width: 172
            compact: true
            placeholder: "Custom setup"
            options: App.unifiedProfiles.map(function(p) { return p.name })
            values: App.unifiedProfiles.map(function(p) { return p.id })
            value: App.activeProfileId
            onChosen: function(index) {
                var list = App.unifiedProfiles
                if (index >= 0 && index < list.length)
                    App.applyUnifiedProfile(list[index].id)
            }
        }

        NButton {
            text: "Start both"
            icon: "spark"
            variant: "soft"
            visible: !(App.recording && App.streaming)
            enabled: !App.busy
            onClicked: App.startRecordingAndStreaming()
        }

        NButton {
            text: App.streaming ? "Stop stream" : "Go live"
            icon: App.streaming ? "stop" : "stream"
            variant: App.streaming ? "success" : "soft"
            onClicked: App.toggleStreaming()
        }

        Rectangle {
            width: 1
            height: 24
            color: Theme.border
        }

        NButton {
            text: App.recording ? "Stop recording" : "Record"
            icon: App.recording ? "stop" : "record"
            variant: App.recording ? "danger" : "primary"
            onClicked: App.toggleRecording()
        }
    }
}
