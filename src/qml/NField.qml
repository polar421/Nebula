import QtQuick
import QtQuick.Controls

TextField {
    id: field
    property bool numeric: false
    property int fieldWidth: 120
    implicitHeight: 38
    implicitWidth: fieldWidth
    font.family: Theme.fontFamily
    font.pixelSize: 13
    color: Theme.text
    placeholderTextColor: Theme.textFaint
    leftPadding: 12
    rightPadding: 12
    selectByMouse: true
    validator: numeric ? intValidator : null
    IntValidator { id: intValidator; bottom: 0; top: 300000 }

    background: Rectangle {
        radius: Theme.radiusSm
        color: Theme.surfaceAlt
        border.width: 1
        border.color: field.activeFocus ? Theme.accent : Theme.border
    }
}
