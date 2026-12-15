import QtQuick

Image {
    id: icon
    property string name: "dot"
    property int size: 18
    source: name !== "" ? "qrc:/icons/" + name + ".svg" : ""
    width: size
    height: size
    fillMode: Image.PreserveAspectFit
    smooth: true
    opacity: 0.78
}
