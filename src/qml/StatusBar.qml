import QtQuick

Rectangle {
    id: statusBar
    color: Theme.bgDeep
    border.width: 0

    Rectangle {
        anchors.top: parent.top
        width: parent.width
        height: 1
        color: Theme.border
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: 22
        anchors.verticalCenter: parent.verticalCenter
        spacing: 8
        NIcon { name: "spark"; size: 12; opacity: 0.5; anchors.verticalCenter: parent.verticalCenter }
        Text {
            text: App.layoutWarning !== "" ? App.layoutWarning
                  : App.previewActive
                    ? App.sourceKindLabel + " · " + App.captureDetail
                    : "No capture pipeline running"
            color: App.layoutWarning !== "" ? Theme.warning : Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 11
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    Row {
        anchors.right: parent.right
        anchors.rightMargin: 22
        anchors.verticalCenter: parent.verticalCenter
        spacing: 18

        Row {
            spacing: 5
            anchors.verticalCenter: parent.verticalCenter
            Text { text: "CPU"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; anchors.verticalCenter: parent.verticalCenter }
            Text { text: Math.round(App.monitor.cpuPercent) + "%"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
        }
        Row {
            spacing: 5
            anchors.verticalCenter: parent.verticalCenter
            Text { text: "GPU"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; anchors.verticalCenter: parent.verticalCenter }
            Text { text: App.monitor.gpuAvailable ? App.monitor.gpuPercent + "%" : "--"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
        }
        Row {
            spacing: 5
            anchors.verticalCenter: parent.verticalCenter
            Text { text: "VRAM"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; anchors.verticalCenter: parent.verticalCenter }
            Text { text: App.monitor.gpuAvailable ? App.monitor.gpuMemoryUsedMb + " MB" : "--"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
        }
        Row {
            spacing: 5
            anchors.verticalCenter: parent.verticalCenter
            Text { text: "RAM"; color: Theme.textFaint; font.family: Theme.fontFamily; font.pixelSize: 10; anchors.verticalCenter: parent.verticalCenter }
            Text { text: App.monitor.memoryUsedMb + " MB"; color: Theme.textDim; font.family: Theme.fontFamily; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
        }
        NIcon { name: "vr"; size: 13; opacity: App.vrActive ? 0.95 : 0.3; anchors.verticalCenter: parent.verticalCenter }
        Text {
            text: App.vrActive ? "VR" : "VR off"
            color: App.vrActive ? Theme.cyan : Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: 10
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
