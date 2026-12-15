# Architecture

Nebula is a native Linux application. The pipeline is:

```
XDG Desktop Portal → PipeWire buffers → FrameSink fan-out → VideoEncoder (NVENC/x264)
                                                          → MediaSession → Matroska / FLV
PipeWire audio graph → per-source capture → per-profile mixers → AAC/Opus → MediaSession
```

## 1. Why not libobs

libobs is not packaged for this system and it brings a whole plugin ABI for a job that
is small here: capture the screen, encode with NVENC, mux to MKV, optionally send RTMP.
A native engine is about 4 000 lines, has no plugin loader, and can hand the same
captured frame to two encoders without copying it through OBS source objects.

The parts that existed and should not be reinvented are used directly:

| Job | Used |
|---|---|
| Wayland capture permission | XDG Desktop Portal `ScreenCast` + `OpenPipeWireRemote` |
| Frame delivery | PipeWire client (`libpipewire-0.3`) |
| Audio graph | PipeWire registry and stream objects, not `pactl` subprocesses |
| Encoding | FFmpeg `libavcodec` with `h264_nvenc`, `hevc_nvenc`, `libx264`, `libx265` |
| Colour conversion | FFmpeg `libswscale` (BGRA → NV12 / P010) |
| Muxing and RTMP | FFmpeg `libavformat` (Matroska, FLV) |
| Audio resampling | FFmpeg `libswresample` |

## 2. Capture

`PortalScreencast` calls `org.freedesktop.portal.ScreenCast.CreateSession`,
`SelectSources` (monitor or window), `Start` and `OpenPipeWireRemote` over D-Bus.
It passes a restore token so later runs skip the picker. The returned file descriptor
is handed to `PipeWireVideo`, a PipeWire stream on its own thread.

Buffers are requested as shared memory (`SPA_DATA_MemFd` / `MemPtr`). KDE's portal
offers DMA-BUF but importing it into NVENC needs CUDA interop, which needs `cuda.h`
and is not part of this build. Shared memory works with every compositor; the cost is
one GPU read-back per frame in the compositor.

`CaptureEngine` owns the only stream and publishes frames to every registered
`FrameSink`. Recording and streaming add their own sink and scale from the captured
frame to their own output size. There is never a second screen capture.

A test pattern source (`CaptureKind::TestPattern`) runs without permissions and is
what `--self-test` and the tests use.

## 3. Audio

`AudioEngine` watches the PipeWire registry for sinks, sources and application streams
(`Stream/Output/Audio`), and creates one `PipeWireAudioSource` per distinct source:
- a source/microphone node, captured directly;
- an application stream node, captured directly in parallel with normal playback;
- a selected output sink's monitor, captured with `stream.capture.sink=true` and
  resolved by node name so the session manager links the correct monitor. The system
  default sink is never changed.

Application channels are keyed `app:<nodeName>#<nodeId>`, which keeps multiple streams
from the same application separate while routing is matched by stable identity
(`application.id` first, then application name, then node name). All saved routing,
including offline applications, lives in the `AudioProfile` settings. Live changes
are reconciled into the running mixer without restarting a recording.

For every sample block each profile computes its own gain from that profile's
application include/exclude mode, desktop/microphone/application enabled flags,
volume and mute, and writes into its own stereo ring. One mixer thread sums sources
into stereo `AudioBus` rings on one 48 kHz clock: two profiles (recording and
streaming) × four tracks. Summing on one clock keeps each track's length equal to the
recording length even when a track has fewer sources.

The two profiles are independent by construction: each has its own routing mode,
exclusions, source volumes/mutes, quality settings and buses. When applications cover
the selected output sink the desktop monitor fallback is skipped, so desktop audio is
not captured twice. Applications excluded from a profile are skipped at the source
channel rather than removed after summing. The recording and streaming sessions are
the single consumers of their respective buses.

Each profile has a `MicProcessor`: channel selection, gain, adaptive noise reduction,
noise gate and compressor, all built in. Microphone monitoring, when enabled, is sent
from the profile mixer to the active output with `pw-cat --playback --raw` at 48 kHz
stereo f32; it is off by default. Disconnecting a device removes its channel, keeps
the recorder running with silence for that source and raises a warning; the saved
selection stays until the user picks another device.

### Audio tracks and quality

Recording tracks are cut from the four recording buses. Each track has a name, enabled
flag, volume, mute and desktop/microphone/application source flags plus explicit
application assignments. Only enabled tracks are muxed; each is encoded independently
to AAC or Opus and written as a Matroska stream with its title in stream metadata. A
muted track is still written as silence to preserve the layout.

`AudioEncoder` uses FFmpeg `libswresample` for channel/sample-rate conversion and
`libavcodec` for AAC (44.1/48 kHz mono/stereo) and Opus (48 kHz mono/stereo). Quality
is validated before apply; Opus at 44.1 kHz is rejected and Opus recordings stay in
Matroska.

## 4. Video encoding

`BitratePlanner` turns settings into an `EncoderPlan`:

- **Quality mode** uses constant quality (`cq`/CRF), with a max-rate ceiling derived
  from resolution, frame rate and a bits-per-pixel table. HEVC uses 70 % of the H.264
  bpp. Four levels map to CQ 28 / 23 / 19 / 15 and NVENC presets p4 / p5 / p6 / p7.
- **Constant bitrate** sets target, minimum and maximum to one value. NVENC uses
  `rc=cbr`; x264/x265 use VBV with CBR filler.
- **Variable bitrate** uses a target with optional minimum and maximum.
- **Auto mode** (streaming) computes a target bitrate from the same table.
- **Manual mode** is the old name for a variable target and stays compatible.

The planner caps H.264 at 4096 px wide, clamps bitrate to sane bounds and reports why
a fallback happened. `VideoEncoder` opens the planned encoder and falls back to
x264/x265 when NVENC refuses and the preference is Auto. The report from `--probe`
comes from actually opening encoders, not from a static GPU list.

Colour depth and format are part of the plan: 8-bit `yuv420p`, or 10-bit `p010le` on
NVENC and `yuv420p10le` on CPU. Hardware capabilities come from real encoder opens,
including a 3840x2160@120 NVENC HEVC probe and a 10-bit x265 probe; the UI and MCP
use those results instead of the GPU name. VA-API is probe-only: capability reports
mark it `usable_for_encoding: false`, and streaming validation never accepts it as a
hardware encoder, so only real NVENC and CPU x264/x265 choices pass. The scaler honours the chosen filter (nearest,
bilinear, bicubic, Lanczos). A user encoder preset overrides the quality-derived
preset only when it belongs to the active encoder. Custom options pass through a
small allow-list; rate control, pixel format and preset keys are never accepted from
user input.

Five built-in video presets (Small Files, Balanced, High Quality, 4K 60, 4K 120) are
pure data. Applying one copies its `VideoSettings`; user presets are copies stored in
the settings file. A built-in preset is never edited.

## 4a. Recording storage and library

Library actions resolve the file path again when they run, so a sort or refresh cannot
point a delete or rename at a different file. The active recording file is refused.

`MediaSession` builds the file name from the settings template (`{date}`, `{time}`,
`{codec}`, `{resolution}`, `{fps}`), removes path separators and adds a numeric suffix
when the name already exists. The recordings library scans MKV and MP4 files, reads
metadata with `probeMedia` (FFmpeg, read-only), decodes the first frame for a
thumbnail and exposes search and sorting. Playback opens the system video player;
rename and delete stay inside the recordings folder and delete always needs an
explicit confirmation.

`BitratePlanner::estimate` and `bytesForDuration` power the size estimator. Quality
and variable-bitrate results are estimates because the encoder chooses the real size;
the UI and MCP label them that way. The cleanup preference is stored but never acted
on automatically.

## 5. Output and crash safety

`MediaSession` runs one video thread and one audio thread per output. Video packets
are time-stamped in microseconds; the muxer rescales to the stream time base.

Recording uses Matroska with `live=1`, `flush_packets=1` and 500 ms clusters, so a
killed process still leaves readable data. A journal (`<video>.nebula.json`) records
state `recording` at start and `finished` on a clean stop. On the next start, any
journal still in `recording` is offered for repair: `Recovery` remuxes the file into
`<name> (recovered).mkv` with a proper index and marks the journal `recovered`.

Streaming opens an FLV muxer on the RTMP URL and forces H.264, which is what RTMP
carries.

## 6. Independence of recording and streaming

Both are `MediaSession` objects with their own `VideoSettings`, `AudioProfile` and
encoder. They share only the captured frame and their own audio buses. That is what
makes "record 4K 120 while streaming 1440p 60" one capture and two encoders instead of
two pipelines.

## 7. VR

`VrManager` detects WiVRn, OpenXR runtimes, OpenVR compatibility layers (xrizer,
OpenComposite, SteamVR), running VR applications and mirror windows. VR capture
records the game's **desktop mirror window** or a display through the existing
portal capture path, using the VR video profile when VR mode is active. WiVRn does not
create a desktop mirror window itself.

Direct eye-buffer capture needs either a documented OpenXR extension that exposes the
eye textures or a Vulkan layer that intercepts the swapchain, built and validated for
the specific runtime. `eyeBufferSupported` is hard false, the UI says so, and stereo
capture is unavailable. The mirror is not presented as equivalent.

## 7a. Gaming overlay

The overlay is a second `QQuickView` in the desktop application process, not a second
application. It loads `Overlay.qml` and gets the same `AppController` context property
as the main window, so every card and toolbar button calls the real engine.

| Part | Implementation |
|---|---|
| Window | `OverlayWindow` owns one `QQuickView`. On KDE Wayland, LayerShellQt makes it an overlay-layer surface anchored to all four edges of the selected screen, with no exclusive zone and exclusive keyboard interactivity while shown. |
| Fallback | A frameless `Qt::Tool` window with `WindowStaysOnTopHint`, sized to the screen. A compositor may place it below an exclusive fullscreen window. |
| Animation | The QML root fades 170 ms. The window is then unmapped, so it stops rendering and taking input. A single-shot timer drives the unmap. |
| Shortcuts | `GlobalShortcuts` wraps KGlobalAccel KF6 actions in the `nebula` component. Non-KDE sessions report unavailable. |
| Display discovery | `AppController` lists `QScreen` data plus its own identity fields, refreshes on screen signals, a 3 s timer that also re-reads the primary display, and a watch on `kwinoutputconfig.json`. KDE's primary comes from `kscreen-doctor -j` (falling back to Qt `primaryScreen()`); a primary change recreates the surface if `primary` is selected. |
| Display selection | The saved display id is matched by exact id, connector, unique serial, then unique manufacturer/model; a specific unavailable display fails instead of falling back. `primary` resolves to the current KDE primary. Updates use Qt6 screen APIs and never identify a display by resolution. |
| Moving while open | `OverlayWindow` hides the layer-shell surface, selects the new `QScreen`, updates the layer-shell output and available-area margins, resizes, and shows again. `applied_to_overlay` is true only after the show succeeds. |
| Preview and test | The Settings preview map draws tiles from the real display positions and selects by click. Test Overlay reuses the single overlay window in `testMode`, with a banner, disabled cards/toolbar and a Close path; it does not change the saved selection and never starts recording or streaming. |
| Hide from capture | A small KWin script, loaded through `org.kde.kwin.Scripting`, sets `excludeFromCapture` on the overlay surface (class `nebula`, empty caption). It is removed when the setting is off. |
| Screenshot | The latest `FramePtr` from `CaptureEngine` is converted with `frameToImage` and written as PNG. This adds no capture stream. |
| MCP | One authoritative engine (the GUI, or the first headless `nebula mcp`) hosts `EngineIpc` on `$XDG_RUNTIME_DIR/nebula-engine-<uid>.sock` (mode 0600, same-user `SO_PEERCRED`, versioned handshake). Additional `nebula mcp` processes are STDIO JSON-RPC bridges with independent per-session permissions. Overlay calls use `OverlayIpc` on `$XDG_RUNTIME_DIR/nebula-overlay-<uid>.sock`, or the in-process overlay when MCP is hosted by the GUI. Getters fall back to local settings with `desktop_app_running: false` when no GUI is listening. |

The overlay foreground scales as one piece when the logical screen is below 1280x720,
so fractional scaling (for example an 800x450 logical HDMI output at 2x) does not clip
the cards. Layer-shell margins use `availableGeometry()` so panels stay visible.

The display MCP tools (`list_displays`, `get_overlay_display`, `set_overlay_display`,
`get_display_information`, `get_display_status`, `test_overlay_display`,
`refresh_displays`) are thin calls into `AppController`; `overlay://displays` returns the
same data. The headless server reports `desktop_app_running: false` rather than pretending
to move a window.

This keeps one settings file, one recording engine, one streaming session and one
overlay even when the GUI and several MCP clients are open. A bridge closing does not
stop an engine-owned recording or stream. The engine socket is owned by the user
(mode 0600), checks the peer UID, and accepts only local connections. MCP permission
modes and trusted flags stay per session; sensitive actions additionally need host
approval (or a user-created, scoped, expiring Automated Testing Mode authorization).

The overlay is excluded from capture by KWin, so a recording shows the game and not the
menu. On other compositors the setting is refused rather than stored as if it worked.

## 7.1 Live streaming (Phase 4)

- **One capture, independent outputs.** A `MediaSession` in `Stream` mode shares the
  running `CaptureEngine` and `AudioEngine` with a recording session but owns its own
  `VideoEncoder`, audio encoder and `MediaMuxer`. Streaming video settings, encoder
  selection, bitrate and the streaming audio profile are stored separately from the
  recording profile; a live recording is never edited when stream settings change.
- **Destinations, not provider code.** `StreamSettings` holds a list of saved
  `StreamDestination` records (`id`, `name`, provider, server URL, key, HEVC opt-in).
  YouTube and Twitch are only server presets and bitrate limits; the engine always
  builds the RTMP(S) URL from the active destination. Legacy `provider/serverUrl/streamKey`
  fields stay synchronised with the active destination for older tools and profiles.
- **Muxer.** `MediaMuxer::openNetwork` opens an FLV over `rtmp://` or `rtmps://` with
  FFmpeg's TLS and RTMP stack, an 8 s read/write timeout and automatic protocol
  reconnects disabled. The stream key is appended to the URL path while query
  parameters stay intact. RTMP URLs are never logged: the log handler redacts all
  configured keys and `rtmp(s)://` strings before memory, disk or stderr output.
- **Statistics.** The session counts encoded frames, network drops (write failure or
  backpressure), encoder drops, encoder lag and capture drops separately, plus total,
  video and audio bitrate, upload estimate, write latency and network stability.
  Control, MCP and the UI expose the split instead of one mixed counter.
- **Rate control.** Streaming defaults to CBR. VBR is accepted where the destination
  limit allows its peak. Automatic mode is adaptive CBR: a pure `AdaptiveBitrate`
  controller watches write latency, network drops, stability and (when the encoder is
  at target) measured upload below target; changes are rate-limited, then the session
  is restarted with the new concrete target. GPU load alone never changes bitrate.
- **Reconnection.** `AppController` owns the stream state machine (Offline,
  Connecting, Live, Reconnecting, Error, Stopping). `StreamSupport::classifyError`
  labels failures as network, authentication, encoder, configuration or unknown;
  only network/unknown are retried, with exponential backoff, a configurable attempt
  limit and an explicit Reconnecting state. Invalid keys and encoder/configuration
  errors stop immediately with a clear error. `isStreaming()` is true only while a
  session is actually running.
- **Credentials.** Stream keys live in `SecretStore` via `secret-tool` keyed by a hash
  of the settings path and destination id, with an owner-only 0600 settings-file
  fallback when the keyring is unavailable (`NEBULA_DISABLE_KEYRING=1` also forces the
  fallback). Clearing or deleting a destination also clears its keyring entry. Keys
  are stripped from settings written to disk, profiles, exports, MCP results,
  resources, errors and logs; server URLs are reduced to origin in MCP output.
- **Overlay and UI.** The Streaming page edits destinations, video, bitrate, audio,
  presets, reconnection and preview; the same `AppController` methods back MCP and the
  overlay's `start_streaming`/`stop_streaming`/`toggle_streaming`/`get_streaming_status`
  IPC calls.

## 7.2 Independent recording and streaming (Phase 5)

- **Separate settings.** `recordingVideo`/`recordingAudio` and
  `streamingVideo`/`streamingAudio` remain independent in `AppSettings`; the Recording
  page edits only recording video, the Streaming page only streaming video, and the
  Audio page keeps two separate mixers. `builtInRecordingProfiles()`,
  `builtInStreamPresets()` and `builtInCombinedProfiles()` are plain data.
- **Shared capture, independent sessions.** `AppController::captureTarget()` computes
  the maximum width, height and FPS of the recording and streaming configurations. The
  capture starts once at that target and fans frames to both `MediaSession` objects.
  Each session scales to its own size, selects its own frame-rate subset by source PTS,
  encodes with its own codec/encoder/rate control and writes to its own muxer (MKV file
  or RTMP FLV). With no active output the capture is recycled when the target changes;
  adding an output above an already running capture produces an explicit configuration
  error instead of silently lowering quality.
- **Independent audio buses.** Both sessions attach to the Phase 3 `AudioEngine` with
  their own `AudioProfile`: separate include/exclude application rules, microphone and
  processing, volumes/mutes, tracks and codec settings. The shared microphone or app
  stream is routed independently into each bus.
- **Error isolation.** A recording session's encoder, storage, capture or low-disk
  failure ends only the recorder and records an entry in the separate recording error
  list; the streamer keeps running. A stream encoder failure, network loss or reconnect
  timer ends only the streamer. `MediaSession` checks free disk space once per second
  during recording and fails cleanly below 64 MB.
- **Resource monitoring and feasibility.** `SystemMonitor` exposes CPU, memory, GPU,
  VRAM and (through NVML) GPU encoder utilization. `output/OutputSupport` validates
  recording settings, maps recording failures to stable kinds and builds an
  `OutputAssessment` with pixel rates, estimated bitrate, free recording minutes,
  warnings, recommendations and limitations for the requested pair. It never changes
  settings automatically. `check_output_feasibility` evaluates proposed values on a
  copy of the settings.
- **MCP and overlay.** New tools cover combined start, separate status/statistics,
  resource and encoder status, recording errors, output profiles and diagnostics.
  Overlay IPC adds `start_recording`, `stop_recording`, `toggle_recording`,
  `get_recording_status` and `start_recording_and_streaming` alongside the streaming
  calls; the overlay UI exposes Start both, Stop recording only and Stop streaming
  only. The global shortcut `toggle_streaming` is independent from `toggle_recording`.

## 7.3 VR and WiVRn integration (Phase 6)

- **Detection.** `VrManager` reads OpenXR loader/runtime manifests without modifying
  them, queries the documented WiVRn D-Bus service `io.github.wivrn.Server` (never
  reads `KnownKeys` because it contains the pairing key), reads the OpenVR paths file
  to classify xrizer/OpenComposite/SteamVR, and scans `/proc` for processes loading
  OpenXR/OpenVR libraries. A KWin script reports window metadata through the session
  D-Bus service `io.github.nebula.VRWindowProbe`. Detection runs on the existing 2.5 s
  VR timer and on WiVRn property/service changes, not a busy loop.
- **State and recovery.** `VrManager` emits headset/session/application/window
  changes. `AppController` applies per-game VR profiles on app start, tracks mirror
  disappearance/reappearance, stops outputs on session end when `stopOnSessionEnd` is
  on, and retries capture with `autoRecoverCapture` when the source returns. Outputs
  are stopped/resumed through the existing recorder/streamer paths.
- **Capture and video.** Mode A reuses `CaptureEngine`/portal capture and the existing
  encoder with added `cropLeft/Top/Right/Bottom` and `aspectRatio` handling in
  `VideoEncoder` and source assessment in `AppController`. Direct (Mode B) and stereo
  (Mode C) are reported unsupported and rejected by tools and profiles. Upscaling is
  computed from source versus output dimensions and shown as a warning; headset refresh
  is never used as recording FPS.
- **Audio.** `AppController::effectiveAudioProfile()` applies VR flags to the existing
  `AudioProfile`: VR game application selection, extra headset microphone in
  `AudioProfile::extraMics`, and virtual WiVRn speaker as desktop sink. The existing
  mixer's application-over-sink check prevents double capture. Device changes resync
  routing and show warnings without restarting outputs.
- **Profiles and settings.** `VrSettings` stores independent mirror/video/audio/profile
  state and user `VrProfile`s; built-in VR profiles are code data. Desktop recording and
  streaming settings are untouched.
- **UI, overlay and MCP.** `Vr.qml` exposes status, sources/preview, video, audio,
  profiles, controls, performance, unsupported direct capture, diagnostics, WiVRn
  details and setup notes. The overlay VR strip calls the same controller actions and
  shows capture/recording/streaming state; the overlay stays a desktop surface excluded
  from capture by KWin and does not enter the headset. All VR tools/resources call the
  controller and share `vr://...` maps with the UI. See [PHASE6.md](PHASE6.md).

## 7.4 Unified profiles, performance management and benchmarks (Phase 7)

`src/config/Config.h/.cpp` owns the versioned `AppSettings` model (version 3).
Unified profiles, game assignments, optimization settings and benchmark reports
are ordinary settings in `settings.json`; legacy `profiles.json` continues to
back scenes and the legacy profile tools and is migrated once. Profile JSON uses
a keyless serializer, validates every field on import and rejects unsafe
recordings-folder paths. Activation merges destinations by id and preserves live
keys.

`src/app/AppControllerProfiles.cpp` generates built-ins from the hardware
capability probe, implements profile CRUD/import/export and default handling,
scans `/proc` plus the VR detector/PipeWire app ids for applications and games,
matches configurable rules (name/process/exe/app_id/regex), handles multiple
instances, auto-switching, pending switches while outputs are active, previous
profile restore, manual override, auto-start flags and section/all settings
reset. `src/monitor/Performance.h/.cpp` contains pure recommendation and
safe-optimization decisions. `src/app/AppControllerPerformance.cpp` gathers the
real snapshot, hardware capabilities, optimization application/verification and
runs benchmarks through the production `CaptureEngine`, `AudioEngine`,
`VideoEncoder`/`VideoEncoder` and recording/streaming `MediaSession` classes in a
temporary folder (simultaneous streaming is restricted to localhost RTMP).
Benchmark reports are stored in settings, capped at 30 and compared pairwise.

Main-thread timers added for Phase 7: the game scan timer (2.5 s, with 500 ms
scan throttling and forced scans on assignments/queries) and the optimization
timer (1 s, applying pending profile switches only when outputs are idle and
checking the safe-optimization cooldown). No new polling process or worker
thread was added. Overlay hide/fade timing was shortened to 90 ms and hidden
overlay elements are skipped by QML visibility bindings.

## 8. Threading

| Thread | Work |
|---|---|
| Main | QML, settings, D-Bus portal calls |
| PipeWire (video) | Buffer callbacks, copy into `VideoFrame` |
| Session video | Scale, encode, mux |
| PipeWire (audio, one per source) | Sample callbacks, mixing |
| PipeWire (audio monitor) | Device, source and application-stream discovery |
| Session audio | Pull from buses, AAC/Opus, mux |
| `pw-cat` monitor process | Optional microphone input monitoring playback |
| Monitor timer | CPU/memory/NVML once per second |
| Game/optimization timers | Application scan every 2.5 s (500 ms throttle), pending profile/auto-optimization check every 1 s |
| GUI main (overlay) | QML input, 90 ms show/hide fade timer, screenshot save, overlay IPC |

Muxer writes are serialized with one mutex per session. Settings are written from the
main thread with a debounce and an atomic rename.

## 9. Known future work

- DMA-BUF → NVENC zero-copy (needs CUDA interop headers)
- VAAPI and Intel Quick Sync encoders (probed today, no hardware to test)
- Direct OpenXR eye-buffer capture
- HDR capture and HDR colour metadata
- Instant Replay buffer and its overlay card
- XDG Portal `GlobalShortcuts` backend for non-KDE desktops
- Embedded library player with timeline scrubbing
- 4:2:2 and 4:4:4 colour formats

Phase 2 status and the verified test matrix are in [PHASE2.md](PHASE2.md). Phase 3
audio routing, tests and limitations are in [PHASE3.md](PHASE3.md). Phase 4 live
streaming, its local RTMP integration matrix and provider limitations are in
[PHASE4.md](PHASE4.md). Phase 5 independent outputs, the test matrix 1-22, sustained
results and limitations are in [PHASE5.md](PHASE5.md). Phase 6 VR/WiVRn design and\ntests are in [PHASE6.md](PHASE6.md). Phase 7 unified profiles, performance\nmanagement, benchmarks, settings recovery and final measurements are in\n[PHASE7.md](PHASE7.md).
