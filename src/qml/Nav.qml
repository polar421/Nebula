pragma Singleton
import QtQuick

QtObject {
    property int page: 0
    property int videoTab: 0
    property int audioTab: 0
    readonly property var titles: ["Home", "Streaming", "Audio", "Recording", "Shared Sources", "VR",
                                   "Performance", "Profiles", "Recordings", "Settings"]
    readonly property var subtitles: [
        "Record, monitor and control everything from one place",
        "Go live with an independent video and audio setup",
        "PipeWire routing with separate recording and streaming mixes",
        "Recording-only resolution, frame rate, codec, quality and colour",
        "Shared capture sources: desktop, window, VR mirror or a node",
        "VR runtime, WiVRn, mirror capture, audio, profiles and performance",
        "Resource usage, encoder information, recommendations, optimization and benchmarks",
        "Unified profiles, per-game assignments and automatic switching",
        "Every recording, with size, duration and a thumbnail",
        "Output, diagnostics and logs"
    ]
}
