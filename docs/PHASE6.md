# Phase 6 — VR and WiVRn support

Nebula records VR games as a native part of the same capture/encode/record/stream
pipeline as desktop recordings. WiVRn, OpenXR, OpenVR compatibility layers, VR
application launches, mirror windows and headset/session changes are detected
automatically. Desktop recording and streaming keep their own settings.

## Status summary

| Area | Status |
|---|---|
| WiVRn D-Bus detection, headset/session/application detection | Implemented and verified with the test-state hook and real WiVRn D-Bus properties |
| OpenXR runtime and OpenVR/xrizer/OpenComposite detection | Implemented; read-only, never replaces or edits runtime configuration |
| KDE/KWin mirror window probe | Implemented as `io.github.nebula.VRWindowProbe`; live KWin metadata was not exercised in this automated session |
| Desktop mirror capture (Mode A) | Implemented through the existing portal capture path; automated tests use the synthetic VR test pattern, not a physical headset or portal click |
| Direct OpenXR eye-buffer capture (Mode B) | **Unsupported** on WiVRn/Monado with documented external APIs; no Vulkan layer injection |
| Stereo / separate-eye capture (Mode C) | **Unavailable** because Mode B is unsupported |
| VR recording, H.264/HEVC, 60/90/120 FPS, 4K | Implemented and verified with the VR test pattern on the reference RTX 3060 (NVENC H.264/HEVC, including 4K) |
| Simultaneous VR recording and streaming | Implemented and verified with a local RTMP listener; independent video sizes and audio mixes |
| VR audio routing and device hotplug | Implemented and verified with virtual WiVRn-named PipeWire sink/mic nodes and real tones |
| VR profiles, including per-game preferences | Implemented and verified; a profile can match a game by name/process/executable |
| VR page and overlay VR section | Built and checked with `qmllint`; not visually inspected on a live desktop/headset |
| MCP tools/resources | Implemented and verified (172 tools and 48 resources in total) |
| Automated tests | Unit and integration tests pass; live headset and real portal mirror capture remain untested |

## Installation requirements (Arch Linux and CachyOS)

Nebula's normal build dependencies are listed in the [README](../README.md). For VR
support install the OpenXR loader and a runtime. Package names vary between the
official repositories and the AUR; use the packages your system already provides and
do not replace a working runtime.

```bash
sudo pacman -S --needed base-devel cmake ninja qt6-base qt6-declarative qt6-svg \
    qt6-tools ffmpeg pipewire wireplumber openxr-loader \
    xdg-desktop-portal xdg-desktop-portal-kde kglobalaccel layer-shell-qt kscreen \
    nvidia-utils libsecret
```

On Arch/CachyOS:

- **WiVRn**: install from the AUR with your helper (for example `paru -S wivrn` or
  the current `wivrn-bin`/`wivrn-git` package) or follow the upstream WiVRn Arch
  instructions. Nebula needs the `wivrn-server` service and the
  `io.github.wivrn.Server` D-Bus service. It does not hardcode executable or
  configuration paths.
- **OpenXR loader**: `openxr-loader` from the repositories, or `openxr-loader-git`
  from the AUR. The loader library is detected dynamically; its path is not assumed.
- **xrizer / OpenComposite** (optional, for OpenVR games): install from the AUR
  (`xrizer`/`xrizer-git`, `opencomposite-git`) or build from upstream. Nebula detects
  the active OpenVR runtime from the OpenVR paths file (`openvrpaths.vrpath`) and the
  `XR_RUNTIME_JSON`/OpenXR manifest directories. The reference system uses xrizer
  under `/opt/xrizer`; that path is an example only.
- **NVIDIA**: use the proprietary driver for NVENC. The reference system is an RTX
  3060 12 GB with KDE Plasma Wayland and a Meta Quest 3S over WiVRn.

WiVRn wired and wireless connections are handled the same way. The WiVRn D-Bus
service reports connection and session state, not transport type.

## How detection works

`VrManager` refreshes state at a low rate (2.5 s) and immediately on WiVRn D-Bus
property changes and service registration/unregistration:

1. **OpenXR loader and runtimes**: reads `XR_RUNTIME_JSON`, the user
   `active_runtime.json`, system/data-dir manifests and library files. It only reads
   these files; it never rewrites `active_runtime.json` or replaces a runtime.
2. **WiVRn**: finds the server/dashboard processes and queries the documented
   `io.github.wivrn.Server` D-Bus service at `/io/github/wivrn/Server` for properties
   such as `HeadsetConnected`, `SessionRunning`, `SystemName`, bitrate, refresh rate,
   supported codecs and JSON configuration. `KnownKeys` is never read because it
   contains the pairing key. WiVRn is never restarted or reconfigured by Nebula.
3. **OpenVR compatibility**: reads the OpenVR paths file and detects xrizer,
   OpenComposite or SteamVR. SteamVR is not required for native OpenXR games.
4. **VR applications**: scans `/proc` for processes loading OpenXR (`libopenxr`) or
   OpenVR (`libopenvr_api`/`vrclient`) libraries; runtime/launcher processes are
   ignored. Start and stop signals drive profile matching and automatic recovery.
   Process scanning runs only with the existing VR refresh timer.
5. **Mirror windows**: on KDE Plasma Wayland a small KWin script reports window
   metadata through the session D-Bus service `io.github.nebula.VRWindowProbe`.
   Window titles/classes are matched against running VR applications. WiVRn does not
   create desktop mirror windows itself; games expose their own desktop window or you
   capture a display. The first portal capture opens the KDE screen-sharing picker.

For automated tests, `NEBULA_TEST_VR_STATE_FILE` points to a JSON file that overrides
WiVRn, OpenXR, OpenVR, application, window and application-FPS state. It is a test
hook only; normal operation uses the real detection paths.

## Capture modes

### Mode A: desktop mirror capture (supported)

- Detected mirror windows are suggested automatically; you can choose another window,
  a display or the diagnostic test pattern manually.
- Uses the existing portal capture path and reuses restore tokens. Configure
  resolution, FPS, codec, encoder, quality/bitrate, colour depth/range, scaling,
  cropping, aspect ratio and cursor visibility on the **VR** page.
- Crop and aspect-ratio fields trim the source before scaling; output resolution is
  unchanged. The source assessment reports source and output resolution separately and
  marks upscaling explicitly with a warning such as
  "Upscaling: output 3840x2160 from source 1920x1080 ... adds no native detail from the
  VR scene."
- If the mirror window disappears, Nebula records that it is missing and keeps the
  selected window metadata. When it reappears, capture recovery reopens the source if
  automatic recovery is enabled. If KWin gives the reappearing window a new window ID,
  Nebula matches it by resource class, PID and caption, stores the new ID and recovers.

### Mode B: direct OpenXR eye-buffer capture (unsupported)

Nebula does **not** implement direct eye-buffer capture. Checked against the OpenXR
loader and WiVRn 26.11/Monado interfaces:

- No documented external API exposes a running application's eye swapchain images to
  another process.
- The runtime's debug readback path is optional, compile-time gated and debug-only; it
  is not a reliable recording interface.
- A Vulkan/OpenXR API layer that hooks `xrEndFrame` could copy eye images into a shared
  texture, but it requires an optional layer, per-runtime validation and risks
  interfering with VR rendering and frame timing. Nebula does not inject untested
  layers into VR games.

The MCP API rejects `capture_mode: "direct"` and `"stereo"` with a structured
`unsupported` error. The source list shows them as unavailable/unsupported. No
left-eye, right-eye, stereo or synchronized frame capture is claimed.

### Mode C: stereo capture (unavailable)

Side-by-side, separate-eye and stereo preview options are unavailable because they
depend on Mode B.

## VR recording settings and profiles

Built-in VR profiles live in code and are shared by the GUI and MCP:

| ID | Name | Output |
|---|---|---|
| `vr-1080p60-h264` | VR 1080p60 H.264 | 1920x1080, 60 FPS, H.264 |
| `vr-1440p60-hevc` | VR 1440p60 HEVC | 2560x1440, 60 FPS, HEVC (default) |
| `vr-4k60-hevc` | VR 4K60 HEVC | 3840x2160, 60 FPS, HEVC |
| `vr-4k120-hevc` | VR 4K120 HEVC | 3840x2160, 120 FPS, HEVC |

User profiles can be created, updated, activated and deleted through MCP or saved from
the VR page. A profile has an optional **application** match (name, process or
executable). When a VR game starts and no recording/streaming is running, the matching
user profile is applied automatically; otherwise the active default profile is used.
You never need to add every game manually. Per-game example: a "Roblox VR 4K120"
profile with application `Roblox`, 3840x2160, 120 FPS, HEVC.

Desktop and VR settings are stored separately. Streaming uses `streamingVideo` and
`streamingAudio`, so VR recording can be 4K 120 HEVC while streaming stays 1440p/720p
H.264 with its own bitrate. A profile that requests direct/stereo mode is rejected.

## VR audio

The existing PipeWire engine is reused; VR routing applies when VR mode is active or
a VR session is detected:

- **VR game audio**: the running VR application's PipeWire stream is matched by
  name/process/ID and included or excluded separately for recording and streaming.
- **WiVRn/Monado virtual speaker**: detected as a sink whose node/label contains
  `wivrn` or `monado`; can be used as the desktop-audio sink for either mix.
- **Headset microphone**: detected as a source with `wivrn`/`monado`; when enabled it
  is added to that mix as an extra microphone (or becomes the selected mic when no
  desktop mic is selected). It works even when the desktop microphone is disabled, and
  is included or excluded independently for recording and streaming.
- **Double-capture guard**: when application streams feed the selected sink, the
  mixer uses those application streams instead of the sink monitor for that mix, so
  audio is not counted twice through both the game stream and the virtual speaker.
- **Hotplug**: sink/mic nodes disappearing or reappearing produce clear warnings and
  routing re-syncs without restarting recording.

## VR and desktop modes

- VR mode is active when VR is enabled, capture mode is `mirror`, and a VR source is
  configured, auto-switch is enabled with an active VR session, or a portal restore
  token exists. The VR page has **Enable VR mode**, **Switch automatically during VR
  sessions** and **Use desktop recording** controls; the audio switches on the VR page
  apply through `setVrAudioFlag`. Disabling VR returns desktop recording to
  `recordingVideo` and the normal audio mix. Choosing Entire desktop, Application window,
  Test pattern or a PipeWire node in Shared Sources also leaves VR mode and selects the
  desktop configuration.
- **Stop on session end** (default on) stops VR recording/streaming when the headset
  disconnects, the session ends or the VR application closes. Turning it off keeps the
  capture running; you stop it manually.
- **Automatic capture recovery** retries the VR capture source when it returns and
  resumes outputs that were active when it was lost.

## Performance monitoring

`get_vr_performance` and `vr://performance` report:

- VR application FPS. WiVRn/Monado and the OpenXR loader do not expose a running
  application's render FPS to external processes, so real sessions report
  `available: false`, `source: "unavailable"` with a note; it is never estimated from
  headset refresh or recording FPS. Test state can supply `app_fps` for automated tests
  (`source: "test_state"`).
- Headset refresh rate separately, with a note that it is never recording FPS.
- VR capture FPS, real recording FPS and streaming FPS.
- Dropped capture frames, recording/streaming dropped frames and encoder lag.
- Encoding time, GPU/GPU-encoder percent, GPU memory, CPU/memory percent and capture
  latency.
- Warnings for upscaling, requesting FPS above headset refresh, capture FPS below the
  request, H.264 widths above 4096, crop trimming and missing portal grants.

Nebula never lowers VR game settings automatically.

## Gaming overlay

The overlay has a lightweight VR strip showing headset state, runtime, running VR
game, capture source, recording/capture status and streaming status. Its buttons start
or stop VR recording/streaming and open the VR page. The overlay calls the same
`AppController` VR actions as the main window.

The desktop overlay is excluded from capture through the KWin capture rule when
**Hide from capture** is enabled. It is a desktop surface and does not appear inside
the headset; an in-headset OpenXR overlay is a separate advanced feature and is not
implemented. The automated test verifies the exclusion setting and overlay IPC, but
does not visually inspect recorded gameplay to confirm the overlay is absent.

## MCP integration

See [MCP.md](MCP.md) for setup. Phase 6 adds:

- Status: `get_vr_status`, `get_vr_runtime`, `get_vr_session`,
  `get_vr_application`, `get_wivrn_status`, `get_headset_status`.
- Capture: `list_vr_sources`, `get_vr_capture_source`, `set_vr_capture_source`,
  `get_vr_capture_settings`, `set_vr_capture_settings`, `start_vr_capture`,
  `stop_vr_capture`, `get_vr_capture_status`, `refresh_vr_sources`.
- Profiles: `list_vr_profiles`, `get_vr_profile`, `create_vr_profile`,
  `update_vr_profile`, `delete_vr_profile`, `activate_vr_profile`.
- Audio: `list_vr_audio_devices`, `get_vr_audio_settings`, `set_vr_audio_settings`.
- Diagnostics: `get_vr_diagnostics`, `get_openxr_status`, `get_wivrn_diagnostics`,
  `get_vr_performance`.
- Resources: `vr://status`, `vr://runtime`, `vr://session`, `vr://application`,
  `vr://sources`, `vr://capture-settings`, `vr://audio`, `vr://performance`,
  `vr://diagnostics`, `wivrn://status`.

Every mutating tool validates the source/settings first. `set_vr_capture_settings`
rejects unavailable sources, unsupported modes and invalid video values.
`set_vr_audio_settings` accepts full maps and treats re-sending the same values as a
successful no-op. Status tools never invent a connected headset or a live session.

Freebuff example requests:

- "Check whether my Quest 3S is connected." -> `get_headset_status`,
  `get_wivrn_status`.
- "Check whether WiVRn is running." -> `get_wivrn_status`.
- "Find my current VR game mirror." -> `list_vr_sources`, `refresh_vr_sources`.
- "Record my VR gameplay at 4K 60 FPS." -> `get_encoder_capabilities`,
  `set_vr_capture_settings`, `start_vr_capture`.
- "Check whether direct OpenXR capture is supported." -> `get_vr_runtime` /
  `get_openxr_status` (returns unsupported with the reason).
- "Record my VR gameplay while streaming at 1440p 60 FPS." -> independent VR and
  streaming settings plus `start_vr_capture` with `start_recording` and
  `start_streaming`.
- "Include VR game audio but exclude Discord." -> `list_vr_audio_devices`,
  `set_vr_audio_settings`, `set_streaming_audio_mix` / `set_application_audio`.
- "Tell me why my VR mirror isn't being detected." -> `get_vr_diagnostics`,
  `get_vr_application`, `get_openxr_status`, `get_wivrn_status`.

## Troubleshooting

- **WiVRn installed but server not running**: start WiVRn normally. Nebula does not
  start or restart the WiVRn service.
- **Headset disconnected**: check WiVRn's own dashboard/log. Nebula reads
  `HeadsetConnected`/`SessionRunning` from the documented D-Bus service; it does not
  guess connection state.
- **Mirror window not detected**: keep the game's desktop window open (not minimized).
  On KDE Wayland confirm the KWin probe service is available in VR diagnostics. For
  games without a desktop window, select a display or the test pattern.
- **Portal picker**: the first capture of a window/display opens the system picker.
  A stored restore token is reused; the picker cannot be automated headlessly.
- **4K looks soft**: check the source assessment. A 1080p mirror upscaled to 4K is
  reported as upscaling with no native detail; capture the 4K display/window if
  available.
- **VR game audio missing**: ensure the game has a live PipeWire stream, VR game audio
  is enabled for the intended mix, and the app is in `include_selected` or not
  excluded.
- **No headset microphone / virtual speaker**: confirm PipeWire/WirePlumber shows the
  WiVRn/Monado nodes; the VR audio panel lists missing-device warnings and device
  disappearance is handled without stopping the recording.
- **xrizer/OpenComposite not detected**: check the OpenVR paths file and that the
  compatibility layer's `vrclient` exists. Nebula never modifies the OpenVR config or
  active runtime.

## Testing status

Automated:

- `tests/tst_vr.cpp` (`ctest -R '^vr$'`): built-in profiles, settings round-trip and
  sanitization, runtime/WiVRn detection, headset/session/application signals, mirror
  classification and WiVRn server stop.
- `tests/vr_integration.py` (`ctest -R '^vr_integration$'`): drives the real binary
  over MCP with simulated WiVRn/OpenXR state and real capture/encoding/audio/RTMP
  pipelines. It covers detection (1-5), VR recording at 60/90/120 FPS, 4K HEVC,
  H.264/HEVC (6-12, 24), VR audio routing, game/headset mic/virtual speaker and
  independent mixes (13-15), simultaneous recording and streaming (16), headset
  disconnect and app close (17-18), WiVRn server restart (19), mirror window
  disappear/reappear (20), overlay flags/IPC (21), MCP controls/resources (22),
  diagnostics and performance (23), and a desktop recording regression check.
- Existing Phase 1-5 tests continue to run in the full CTest suite.

Not verified on physical hardware in this session:

- A live Quest 3S connection through WiVRn, real headset audio devices, and a real VR
  game session.
- Real KDE portal window/display mirror capture with a human clicking the picker.
- The KWin window probe against live KDE windows (implemented; tested only through the
  documented test-state hook).
- Visual inspection of the VR page/overlay and frame-by-frame confirmation that the
  overlay is excluded from real recorded footage.
- Direct OpenXR eye-buffer capture and stereo capture remain unsupported.

Do not treat these items as complete until they are checked with a connected headset.

## Known limitations

- WiVRn does not provide a desktop mirror window API; Nebula records the game's
  desktop window or the display through the existing portal.
- The WiVRn D-Bus service does not expose wired/wireless transport; both are detected
  the same way.
- VR application FPS is unavailable on WiVRn/Monado because no supported external
  interface exposes it. Headset refresh and recording FPS are reported separately and
  never substituted for application FPS.
- VR recording and streaming share one capture pipeline sized to the highest requested
  output, as in Phase 5. Each encoder keeps its own resolution/FPS/codec/bitrate/audio.
- Direct eye-buffer capture, stereo capture and an in-headset overlay are not
  implemented.
