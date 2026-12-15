import QtQuick

// Records one key combination. The caller owns the stored value and the
// registration, so a rejected shortcut never replaces the old one.
Rectangle {
    id: field
    property string sequence: ""
    property string actionId: ""
    property bool recording: false
    signal captured(string sequence)

    width: 214
    height: 38
    radius: Theme.radiusSm
    color: recording ? Theme.accentSoft : Theme.surfaceAlt
    border.width: 1
    border.color: recording ? Theme.accent : Theme.border
    focus: recording

    function startRecording() {
        recording = true
        errorText = ""
        forceActiveFocus()
    }

    function stopRecording() {
        recording = false
    }

    onRecordingChanged: if (recording) forceActiveFocus()
    onActiveFocusChanged: if (!activeFocus && recording) recording = false

    Keys.onPressed: function(event) {
        if (!field.recording) return
        if (event.key === Qt.Key_Escape) {
            field.stopRecording()
            event.accepted = true
            return
        }
        if (event.key === Qt.Key_Backspace) {
            field.stopRecording()
            field.captured("")
            event.accepted = true
            return
        }
        var seq = App.keySequence(event.key, event.modifiers)
        if (seq === "") {
            event.accepted = true
            return
        }
        field.stopRecording()
        field.captured(seq)
        event.accepted = true
    }

    Text {
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.right: changeHint.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: field.recording ? "Press a key combination…"
             : field.sequence !== "" ? field.sequence : "Not set"
        color: field.recording ? Theme.accentHi
             : field.sequence !== "" ? Theme.text : Theme.textFaint
        font.family: Theme.monoFamily
        font.pixelSize: 11
        elide: Text.ElideRight
    }

    Text {
        id: changeHint
        anchors.right: parent.right
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        text: field.recording ? "Esc" : "Change"
        color: Theme.textFaint
        font.family: Theme.fontFamily
        font.pixelSize: 10
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: field.recording ? field.stopRecording() : field.startRecording()
    }
}
