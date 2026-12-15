pragma Singleton
import QtQuick

QtObject {
    readonly property color bg: "#090B10"
    readonly property color bgDeep: "#06080C"
    readonly property color surface: "#131721"
    readonly property color surfaceAlt: "#171C27"
    readonly property color surfaceHi: "#1E2431"
    readonly property color border: "#232A38"
    readonly property color borderStrong: "#2F3849"

    readonly property color text: "#E9EDF7"
    readonly property color textDim: "#9BA7BD"
    readonly property color textFaint: "#6A7488"

    readonly property color accent: "#7C6BFF"
    readonly property color accentHi: "#9486FF"
    readonly property color accentSoft: "#2A2545"
    readonly property color cyan: "#3DDCFF"
    readonly property color success: "#34D399"
    readonly property color warning: "#FBBF24"
    readonly property color danger: "#FB5E72"
    readonly property color dangerSoft: "#3A1720"

    readonly property int radius: 14
    readonly property int radiusSm: 9
    readonly property int gap: 16
    readonly property int pad: 18

    readonly property int fontSize: 13
    readonly property int smallFontSize: 11
    readonly property int titleSize: 15

    readonly property string fontFamily: "Noto Sans"
    readonly property string monoFamily: "JetBrains Mono"

    readonly property int animFast: 120
    readonly property int anim: 180
}
