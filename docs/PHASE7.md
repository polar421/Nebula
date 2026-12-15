# Phase 7 — Profiles, performance optimization and final polish

This is the final implementation report for Phase 7. Nebula 1.0.0 extends the
working Phases 1–6 engines; it does not replace the capture, audio, encoding,
output, VR or overlay code. Every item below was built and checked in this
workspace. Measured results and untested items are listed separately so the
report does not claim more than was verified.

## 1. What was completed

- Unified recording, streaming, VR and combined profiles in one versioned
  settings model. Five built-ins, user profiles, categories, duplicate, rename,
  default profile, last-used dates, export/import and a dedicated Profile Manager
  page.
- Per-game/application detection (processes, `.exe`/game hints, VR applications
  and PipeWire audio applications), configurable matching rules (`name`,
  `process`, `exe`, `app_id`, `regex`), multiple-instance handling, automatic
  switching without interrupting active outputs, previous-profile restore,
  manual override, disable/enable and explicit auto-start flags.
- Performance manager with live CPU, GPU, VRAM, system memory, encoder, FPS,
  dropped frames, encoder lag, audio, disk and network measurements, actionable
  recommendations and optional safe auto-optimization (off by default).
- Extended hardware capability detection for GPU, CPU, memory, encoders,
  codecs, presets, formats, resolutions, frame rates and session-limit notes.
- Real benchmark system using the production capture, encoder, audio and output
  paths for encoder initialization, capture, recording output and simultaneous
  localhost-only RTMP recording + streaming, with stored reports and comparison.
- Central versioned settings (v3), migration of older settings, invalid-config
  backup/recovery, profile import validation, and reset of individual sections
  or all settings with confirmation.
- Overlay polish: faster hide/fade timing, element visibility controls, overlay
  scale, quick profile selector, performance indicator bar, screenshot controls
  and cleaner toolbar visibility bindings.
- Full MCP coverage for profiles, game detection, performance, optimization,
  benchmarks, diagnostics and resources, plus extra `duplicate_profile`,
  `set_default_profile`, `remove_profile_assignment`, `get_active_profile`,
  `run_simultaneous_benchmark`, `reset_settings_section` and
  `reset_all_settings`.

## 2. Unified profile model

Unified profiles are stored in `AppSettings` (`version: 3`) in
`~/.config/nebula/settings.json`; legacy `profiles.json` data is migrated once
through `legacy_profiles_migrated`. Legacy scenes and old profile tooling keep
their store and keep working.

Each profile stores only ordinary configuration:

| Type | Stored settings |
|---|---|
| Recording | resolution, FPS, codec, encoder preference/preset, rate-control mode, bitrate, quality, colour/10-bit, scaling/crop, audio profile and tracks, recordings folder, container/remux |
| Streaming | destination reference, streaming resolution/FPS/codec/encoder, bitrate mode/bitrate, network/reconnect options and automatic bitrate limits, streaming audio profile |
| VR | preferred runtime, capture source preference, mirror source label, VR video (resolution/FPS/codec/quality), VR audio recording/streaming flags, recording and streaming audio profiles |
| Combined | recording, streaming and audio sections in one profile |

Built-ins are regenerated from detected hardware (HEVC is used only when the
GPU or x265 supports it):

| Id | Name | Category | Summary |
|---|---|---|---|
| `gaming-4k` | Gaming 4K | Gaming | 4K 60 FPS recording, HEVC when available, high quality; streaming untouched |
| `vr-gaming` | VR Gaming | VR | WiVRn mirror preference, 4K 60 HEVC VR recording, VR game + microphone audio |
| `vr-streaming` | VR Streaming | VR | 4K 60 HEVC recording plus 1440p 60 H.264 CBR streaming with separate audio mixes |
| `small-file` | Small File Recording | Storage | 1080p 30, HEVC when available, quality-based small-file preset |
| `streaming` | Streaming | Streaming | 1080p 60 H.264 CBR, 6000 kbit/s, reconnect enabled, streaming audio mix |

User profiles can be created from current settings or copied from any existing
profile, edited, updated from current settings, duplicated, renamed, categorized,
set as default and deleted. Built-ins cannot be edited or deleted; deleting a
profile removes assignments that point to it and clears it as active/default.
Activating a profile records `last_used_at` (also kept in memory for built-ins).

### Stream-key and URL isolation

- Profiles never store a stream key or a stream URL. A custom RTMP URL can
  embed a key in its path, query or userinfo, so `profileStreamToJson()` writes
  only destination id, name, provider, `supports_hevc` and network options.
  `profileStreamFromJson()` ignores incoming URL fields, and `sanitize()` clears
  any URL left in older profile definitions in `settings.json`.
- On activation, stream destinations are merged by destination id. Existing live
  destinations keep their URLs and keys; a profile destination missing from the
  live settings is added without a key or URL. Known providers (YouTube/Twitch)
  receive their standard ingest URL; a custom destination must be configured
  again in live settings before streaming.
- Export returns a portable `nebula-profile` wrapper plus a compatibility
  `settings` snapshot for older clients. Both omit stream keys and every
  `server_url` field (including destinations). MCP export flags
  `secrets_omitted` and `key_ignored`.
- Import accepts a `nebula-profile` wrapper, a profile object or a legacy
  `AppSettings` object. Validation rejects invalid JSON, unknown profile types,
  invalid video sizes/FPS/bitrates, invalid audio quality, a conflicting
  built-in name and unsafe recordings folders. The folder allowlist accepts an
  empty value or an absolute path without `..` under the current user's home,
  `/run/media`, `/media`, `/mnt`, `/tmp` or `/var/tmp`; `/etc`, `/usr`, `/bin`,
  `/var/lib`, `/boot`, `/dev`, `/proc`, `/sys`, relative paths, `/` and `/home`
  or `/root` themselves are rejected. Legacy `AppSettings` imports pass through
  the same folder check and strip keys and URLs. Only ordinary settings are
  applied; nothing is executed and no unrelated file is touched.
- Importing over an existing user profile requires `overwrite`/`confirm` in
  MCP; the GUI has an explicit **Overwrite existing** toggle and otherwise
  reports the name conflict.

## 3. Per-game profiles

`AppControllerProfiles.cpp` scans `/proc` every 2.5 s (throttled and forced by
explicit refreshes), merges VR applications from the existing VR detector and
PipeWire audio application ids, marks games/VR apps using explicit flags and
configurable hints (Steam/Proton/Wine paths, `robloxplayer`, `steam_app_`,
`gamescope`, `.exe`), and deduplicates by PID. Test hook:
`NEBULA_TEST_VR_STATE_FILE` with a `running_apps` array supplies deterministic
application rows for automated tests.

Assignments match on `name`, `process`, `exe`, `app_id` or a validated `regex`.
Rules can have priorities, be enabled/disabled, and carry independent
`auto_start_recording` and `auto_start_streaming` flags (both default to false).
Assigning a profile to an application updates the existing rule for that
application instead of creating duplicates.

Switching behaviour:

- Automatic switching can be disabled. Disabling cancels any deferred game
  switch immediately. If an automatically selected profile is active, the
  previous profile (or default) is restored unless an output is active, in
  which case the restore is deferred and remembered explicitly as a restore.
- Multiple instances collapse to unique application names in the match
  signature. Closing one instance keeps the assignment and does not reset or
  stop auto-started outputs; closing the last instance restores the previous
  profile.
- Manual activation during a game records a manual-override signature, cancels
  any pending automatic switch or restore and is kept until the game closes.
  Closing the game then restores the profile that was active before the game.
- If recording or streaming is active and the target profile changes settings
  that need a fresh session (recording video/container/remux/recordings folder,
  streaming video/destination/URL, or VR video/runtime/capture settings), the
  switch is rejected for manual activation with a message naming what to stop
  first. Automatic switches are deferred to a pending profile and applied when
  outputs become idle. If the game closes while that switch is pending (or
  automatic switching is disabled), the pending switch is cancelled and the
  current profile is kept. A pending restore is applied once outputs are idle
  even while the recorder is still finalizing a file.
- Auto-start recording/streaming happens only when the assignment explicitly
  enables it. Outputs started this way are stopped when the game closes (also
  when the assigned profile was already active before the game launched) and
  completed recordings are finalized normally.
- The default profile is `gaming-4k`; the fresh install still starts as
  "Custom setup" until a profile is activated.

## 4. Profile Manager and quick selectors

`src/qml/Profiles.qml` is the dedicated Profile Manager page (navigation index
7): category/type filters, search, profile list with active/default/built-in
badges, create, edit metadata (**Save details** for name/category/note) and
update from current settings, activate, set default, duplicate, rename, delete
with confirmation, details (recording, streaming, VR summaries, assigned
applications, last used), assignment of the selected profile to a
running/detected game or manually entered application, assignment removal,
automatic switching switch, detected game/application lists, export JSON text
and validated import with an explicit overwrite toggle, and reset-all with
confirmation.

`TopBar.qml` has a compact profile selector on every page.
`Overlay.qml` has a quick profile selector in its top bar, and switching from
the overlay calls the same `App.applyUnifiedProfile()` controller path.
`Performance.qml` now shows the performance manager, recommendations,
auto-optimization controls/history, benchmark buttons/results/comparison and
hardware capability notes. `Settings.qml` includes overlay element checkboxes,
overlay scale and a reset-overlay-settings button.

The new QML was built and `qmllint`-checked. It was not visually inspected on a
live desktop in this phase; see section 12.

## 5. Performance manager and optimization

`src/monitor/Performance.h/.cpp` contains pure recommendation and
auto-optimization decisions; `src/app/AppControllerPerformance.cpp` collects
real measurements and applies changes.

Monitored metrics: CPU %, system memory used/total/%, GPU %/encoder %/VRAM/temp
when NVML or `nvidia-smi` is available, recording and streaming FPS, target FPS,
capture FPS/latency, dropped frames split by encoder/capture/network, encoder
lag, encode/write time, audio engine/runtime state and live queued track-buffer
frames/milliseconds for the recording and streaming buses (2 s ring capacity),
recording disk free space and write speed, streaming upload/target/stability,
and VR capture/runtime warnings.

Recommendation codes: `encoder_overloaded`, `gpu_pressure`, `system_memory`,
`cpu_pressure`, `disk_space`, `disk_write_slow`, `network_instability`,
`network_drops`, `stream_capture_drops`, `capture_frame_drops`,
`audio_problem`, `output_error`, `vr_performance` and streaming reconnect/error
cases. Recommendations never change anything by themselves.

Optional automatic optimization (`OptimizationSettings`, default **off**):

- `automatic`, `allow_bitrate_reduction` (default true), `allow_fps_reduction`
  (default false), `allow_resolution_reduction` (default false),
  `cooldown_seconds` (default 30, validated 5–600).
- Safe scope only: live streaming bitrate adaptation via the existing adaptive
  bitrate path; recording bitrate/FPS/resolution written to saved settings for
  the **next** start (an active recording is not interrupted or modified).
- Hardware/game/VR scope is never changed. Game graphics settings and the VR
  runtime/WiVRn/OpenXR settings are explicitly outside the allowed scope and
  listed in `never_changes`.
- Every applied change is re-read from saved settings or live streaming target
  to verify it took effect; the verification result, reason, before/after values
  and timestamp go into a bounded history (20 entries). A short random/cooldown
  guard stops repeated adjustments.
- Automatic optimization can be disabled at any time; history is exposed through
  `get_optimization_settings` and `analyze_performance`.

## 6. Hardware capability detection

`get_hardware_capabilities` reports GPU vendor/model/driver/VRAM/driver version
(where available), GPU memory source, CPU model/logical cores/flags,
`memory_total_mb`, encoder entries, codecs with formats/resolutions, presets,
frame rates, resolutions, quality presets, rate-control modes, session-limit
notes and honest explanatory notes.

Encoder support in this build:

| Encoder | Status |
|---|---|
| NVIDIA NVENC H.264/HEVC/10-bit/4K120 | Implemented and verified on RTX 3060 |
| Software x264/x265 | Implemented fallback; verified as fallback/software path |
| VAAPI | Capability probe only; not used by the encoding pipeline |
| AMD AMF | Not implemented; no AMD hardware available for testing |
| Intel QSV | Not implemented; no Intel GPU available for testing |

GPU telemetry (utilization, encoder load, VRAM, temperature) uses NVML with an
`nvidia-smi` fallback. AMD and Intel GPU telemetry is not implemented and is
reported as unavailable rather than guessed. Concurrent NVENC session limits are
not reliably exposed by the consumer driver, so `session_limits.detectable` is
false with a note recommending the simultaneous localhost benchmark.

Every capability-based error names the unsupported request and the supported
alternative (for example H.264 width above 4096 px, HEVC availability, 120 FPS
support or 10-bit format support).

## 7. Benchmarks

`AppController::runBenchmark()` supports:

- `encoder`: opens the real `VideoEncoder`, encodes a controlled test-pattern
  frame sequence and reports encoder, average FPS, output bytes and bitrate.
- `capture`: starts the real `CaptureEngine` test pattern and measures captured
  frames, average/minimum sampled FPS and drops.
- `output`: runs the real test pattern through `CaptureEngine` + silent
  `AudioEngine` + recording `MediaSession` (encoder, muxer, disk write) in a
  temporary folder, probes the result and removes the temporary folder.
- `simultaneous`: the same real recording path plus a second independent
  `MediaSession` streaming to a **localhost-only** `localhost`, `127.0.0.1` or
  `::1` RTMP(S) endpoint. Empty, non-RTMP or remote/public URLs are rejected
  before any connection or result is stored. Tests never publish a public
  livestream.

Reports contain configuration summary, encoder, average FPS, minimum FPS where
sampled, dropped frames, encoder lag, CPU/GPU/GPU encoder/VRAM, recording
bitrate, file size, duration, width/height/FPS/codec and errors. Results are
stored in settings (bounded to 30) and `get_benchmark_results` compares the two
latest runs with deltas and a summary. Every report carries a disclaimer that a
controlled test pattern is not guaranteed real-game/VR/network performance.
Options include duration (0.5–15 s), width/height/FPS, codec, encoder
preference, bitrate mode/bitrate, quality and label; simultaneous adds stream
dimensions/FPS/bitrate/key.

## 8. Reliability, settings and recovery

- Existing bounded recovery for recordings, streaming reconnection, WiVRn/VR
  session transitions and capture reconnection is retained. Recovery never
  overwrites user settings and completed recordings are preserved; interrupted
  recordings still use the crash journal/repair path.
- Settings are centralized in `settings.json` with validation and sanitization
  (`AppSettings::sanitize`) and versioned parsing. Version 2 files load as
  version 3 with defaults for new fields. Invalid JSON, non-object JSON or
  unreadable/invalid root content is backed up to `settings.json.invalid` and
  safe defaults are loaded; the warning is logged and returned in
  `SettingsStore::lastWarning`.
- Profile and settings sanitization strips keys, clamps limits, removes invalid
  assignments/regexes, resolves missing active/default references and caps
  benchmark history.
- Reset individual sections (`recording`, `recording_video`, `recording_audio`,
  `streaming`, `streaming_video`, `streaming_audio`, `audio`, `vr`, `overlay`,
  `optimization`, `general`, `profiles`) or all settings. Reset all requires
  confirmation and is refused while recording/streaming; it keeps streaming
  credentials and destination entries separate. MCP `reset_all_settings`
  requires explicit `confirm=true` even with `--trusted`.

## 9. Overlay polish

- Overlay hide timer reduced from 180 ms to 90 ms and QML fade duration from
  170 ms to 90 ms for faster open/close without adding continuous rendering.
- New `OverlaySettings` fields: `overlay_scale` (80–125%), and visibility flags
  for replay, recording, streaming, VR, performance indicators, quick actions,
  profile selector and screenshot controls. They are exposed in Settings, the
  overlay RPC, `set_overlay_settings` and `overlay://status`.
- Overlay shows a compact quick profile selector, a performance indicator bar
  (CPU/GPU/memory plus recording/streaming state) and hides toolbar/card groups
  according to the visibility flags. Hidden elements are not rendered.
- Hotkey, monitor, capture-exclusion and appearance settings remain compatible
  with the existing KDE Plasma Wayland implementation (LayerShellQt,
  KGlobalAccel, KWin capture exclusion); no new visual effects were added.
- Headless MCP test mode with `NEBULA_TEST_OVERLAY_IPC=1` now answers overlay
  requests directly instead of deadlocking against its own in-process socket.
  Normal headless MCP still reports the desktop app as unavailable for overlay
  window actions.

## 10. MCP integration

Tool catalogue: 202 unique tools after the P2 duplicate-registration cleanup; resource catalogue: 56 resources (including the two
server-owned `mcp://clients` and `mcp://actions`); 5 prompts.

Phase 7 tools:

- Profiles: `list_profiles`, `get_profile`, `create_profile`, `update_profile`,
  `duplicate_profile`, `delete_profile`, `activate_profile`, `export_profile`,
  `import_profile`, `set_default_profile`, `assign_profile_to_application`,
  `remove_profile_assignment`, `get_active_profile`.
- Game detection: `list_running_applications`, `list_detected_games`,
  `get_game_profile`, `set_game_profile`, `get_auto_profile_switching`,
  `set_auto_profile_switching`.
- Performance: `get_performance_status`, `get_hardware_capabilities`,
  `get_encoder_capabilities`, `get_gpu_statistics`, `get_cpu_statistics`,
  `get_memory_statistics`, `get_recording_performance`,
  `get_streaming_performance`, `get_vr_performance`,
  `get_performance_recommendations`, `analyze_performance`.
- Optimization and benchmarks: `get_optimization_settings`,
  `set_optimization_settings`, `run_encoder_benchmark`, `run_capture_benchmark`,
  `run_output_benchmark`, `run_simultaneous_benchmark`, `get_benchmark_results`.
- Diagnostics and reset: `get_application_diagnostics`, `get_recent_errors`,
  `get_component_status`, `get_dependency_status`, `get_runtime_information`,
  `reset_settings_section`, `reset_all_settings`.

Resources added: `profiles://list`, `profiles://active`,
`profiles://assignments`, `performance://status`,
`performance://capabilities`, `performance://recommendations`,
`performance://benchmarks`, `diagnostics://status`, `diagnostics://errors`.
Resources are generated from live controller state on every read.

## 11. Tests and verification

New automated tests:

- `tests/tst_phase7.cpp` (`phase7_unit`): invalid/non-object settings backup and
  safe defaults, successful load clears warnings, v2→v3 migration, profile
  round-trip and validation (type, video, recordings-folder allowlist for home,
  media mounts and temp paths vs. `/etc`, `/usr`, `/var/lib`, traversal and
  relative paths, URL fields absent from serialized profiles, combined profile
  without a `vr` block keeping VR disabled, injected keys stripped), sanitize
  profiles/assignments/regex/default references and URL/key clearing, benchmark
  history cap and round-trip, recommendation coverage for encoder, GPU, memory,
  CPU, disk, network, capture, audio, output errors and VR, and auto-optimization
  decision permissions/floors/no-op cases.
- `tests/phase7_integration.py` (`phase7_integration`): real binary through MCP
  with isolated config/state dirs and the documented game-state hook. Covers
  hardware honesty, performance/diagnostics tools and resources, all profile
  CRUD/category/default/duplicate/delete/rename/last-used, export/import key
  stripping and validation rejection, embedded-URL secret absence from exports,
  profile details and saved profile definitions, legacy import folder allowlist
  and URL stripping, combined-profile VR semantics, VR update-from-current
  mirror recording video, stream credential preservation across profile
  switches, active-output conflict and deferral, automatic game switching,
  multiple instances, manual override, disable/enable restore, cancellation of
  deferred switches when a game closes or auto-switching is disabled, auto-start
  recording and stop/finalize on game close, optimization settings validation,
  encoder/capture/output benchmarks, localhost simultaneous benchmark with a
  real FFmpeg RTMP listener, public URL rejection, report
  fields/disclaimer/comparison, all nine new MCP resources, overlay visibility
  and scale with reset, reset all with confirmation and credential preservation,
  and invalid settings recovery into `.invalid`.
- `tests/phase7_sustained.py` (`phase7_sustained`): 30-second 1080p60 NVENC
  recording with periodic samples of RSS/CPU/GPU/memory/FPS/dropped/lag,
  validity/duration probe, bounded memory growth and release after stop, no
  gradual FPS degradation, repeated start/stop cycles, and software-vs-hardware
  and reduced-load output benchmarks.

`tests/mcp_client.py` now requires the Phase 7 tool and resource names in
addition to the existing compatibility checks.

Regression coverage for the 30 Phase 7 requirement areas is distributed across
the existing and new tests:

| Requirement | Automated coverage |
|---|---|
| 1 Recording, 2 video settings, 3 presets, 4 library | `recorder`, `mcp`, `phase7_integration`, `phase7_sustained` |
| 5 PipeWire routing, 6 independent mixes, 7 multitrack | `audio`, `audio_routing`, `mcp` |
| 8 destinations, 9 connection recovery, 10 independent outputs, 11 simultaneous | `stream`, `stream_integration`, `output_integration` |
| 12 VR runtime/WiVRn detection, 13 WiVRn, 14 mirror capture, 15 VR audio | `vr`, `vr_integration` (simulated VR state/test pattern) |
| 16 overlay, 17 shortcuts | `output_integration`, `mcp`, `phase7_integration`; live desktop checks are in `docs/OVERLAY.md` |
| 18 profile create/edit, 19 switching, 20 game auto-selection | `phase7_unit`, `phase7_integration` |
| 21 performance monitoring, 22 encoder capabilities, 23 benchmarks | `phase7_unit`, `phase7_integration`, `phase7_sustained` |
| 24 MCP discovery, 25 recording, 26 streaming, 27 audio, 28 VR, 29 profiles, 30 performance | `mcp`, `output_integration`, `vr_integration`, `phase7_integration` |

Actual full-suite results are recorded in section 13 after the final run.

## 12. Measured performance and hardware compatibility

Measured on the reference machine (CachyOS/Arch rolling, KDE Plasma Wayland,
NVIDIA RTX 3060 12 GB, Intel i5-9600K, 16 GB RAM, PipeWire, Qt 6.12.1,
FFmpeg 9.1) with the automated tests above. These are test-pattern numbers, not
game FPS claims.

Sustained 30 s 1080p60 H.264 recording (NVENC, quality balanced, test pattern):

| Metric | Measured |
|---|---|
| Encoder in use | `h264_nvenc` |
| Average / late recording FPS | 59.8 / 59.8 FPS (no degradation) |
| Dropped frames / encoder lag | 0 / 0 |
| Process RSS at 4 s → 29 s | 543.6 MB → 544.3 MB (+0.6 MB) |
| RSS after stop | 210.6 MB (idle before start 162.5 MB) |
| CPU average during recording | 20.0% (whole-process sample) |
| GPU average during recording | 17.3% (NVML device utilization) |
| System memory average | 59.0% used |
| Two extra 2 s start/stop cycles | RSS 210.6 MB → 214.9 MB |
| Output probe | valid H.264 MKV, duration 29.0 s, ~0.94 MB |

Recording a static detailed test pattern chose a low bitrate in quality mode;
real gameplay will be higher. The large jump from idle to active RSS is the
allocated frame/capture buffers; it is bounded and mostly released on stop.

Optimization comparison from 1 s 1920×1080 output benchmarks:

| Configuration | Encoder | Average FPS | Dropped | CPU % | GPU % | GPU enc % | VRAM MB |
|---|---|---|---|---|---|---|---|
| Software CPU x264 1080p60 | `libx264` | 44.5 | 16 | 58.0 | 5 | 0 | 1754 |
| Hardware NVENC 1080p60 | `h264_nvenc` | 58.9 | 0 | 31.6 | 11 | 0 (snapshot) | 1754 |
| Hardware NVENC 1080p30 (reduced load) | `h264_nvenc` | 30.3 | 0 | 26.8 | 9 | 17 | 1754 |

Interpretation: hardware encoding held 59 FPS at 1080p60 while software x264 fell
to ~44 FPS with 16 dropped frames and used about 26 percentage points more CPU
on this machine; reducing to 1080p30 lowered CPU and GPU device load further.
GPU encoder utilization read 0 on the first two short snapshots and 17 on the
third; NVML encoder sampling is coarse for 1 s runs, so treat that column as
indicative only. VRAM readings are whole-GPU used memory, not per-process
allocation. Auto-optimization was verified through unit decisions/permissions
and settings validation; a live trigger requires real overload conditions.

Hardware/OS compatibility:

- **Verified:** NVIDIA RTX 3060 12 GB with NVENC H.264/HEVC/10-bit/4K120,
  CachyOS/Arch rolling, KDE Plasma Wayland, PipeWire, Qt 6.12.1, FFmpeg 9.1.
- **Built/planned but not hardware-verified:** AMD (VAAPI probe only, AMF not
  implemented, GPU telemetry unavailable) and Intel (VAAPI probe only, QSV not
  implemented, GPU telemetry unavailable). Software x264/x265 works on any CPU
  and is the fallback encoder.
- **Capture:** PipeWire portal desktop/window and PipeWire video nodes, plus the
  synthetic test pattern. A real portal picker click and real desktop capture
  were not exercised in this phase's automated runs.
- **VR:** VR code paths are verified with the documented state-file simulation
  and test pattern. A live WiVRn/OpenXR headset and real mirror window were not
  available in this session.

## 13. Final checks, known bugs and limitations

Final verification run in this workspace:

- Build: `cmake --build build -j6` succeeded (exit 0).
- Release build: `cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
  -DNEBULA_BUILD_TESTS=OFF -DNEBULA_INSTALL_LOCAL=OFF` and
  `cmake --build build-release -j6` succeeded; produced a 14 MB optimized
  `build-release/nebula` binary (the debug-info `build/nebula` is 132 MB).
- QML: `cd src/qml && qmllint -I . *.qml` completed with no diagnostics.
- External MCP client: `QT_QPA_PLATFORM=offscreen python3 tests/mcp_client.py --bin
  build/nebula` printed `ALL MCP TESTS PASSED` (exit 0), including the new required
  Phase 7 tool/resource names.
- CTest: `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -j1`
  passed **16/16** tests in 279.6 s: `planner`, `config`, `audio`, `output`, `vr`,
  `phase7_unit`, `recovery`, `stream`, `recorder`, `mcp`, `audio_routing`,
  `stream_integration`, `output_integration`, `vr_integration`,
  `phase7_integration`, `phase7_sustained`.
- `packaging/PKGBUILD` was updated to 1.0.0 and reviewed, but `makepkg` itself was
  not run in this environment.

Known limitations / incomplete features (not claimed as complete):

- No live headset, WiVRn server, real VR game, KDE portal picker click or real
  KWin mirror capture was available. VR recording is tested with simulated
  runtime/application/mirror state and the test pattern only.
- The Phase 7 profile manager and updated Performance/Settings/Overlay QML pages
  are built and linted but were not visually inspected in a live desktop
  session; visual layout, click-through and overlay rendering should be checked
  manually on a desktop.
- Auto-optimization was unit-tested and settings-validated but not observed
  recovering a real overloaded game/stream session. It never restarts or
  interrupts an active recording; recording changes apply at the next start.
- AMD AMF, Intel QSV and VAAPI encoding are not implemented (VAAPI probe only).
  AMD/Intel GPU telemetry is unavailable. NVENC hardware restrictions are
  reported from the existing capability probe.
- Session-limit detection for consumer NVENC is unavailable; the simultaneous
  benchmark is the supported check.
- Benchmarks use a controlled test pattern and synthetic/silent audio. They do
  not measure a real game, compositor, headset or public network and are not
  guaranteed real-world performance.
- High-polling or game-specific overlay behaviour and games with anti-cheat
  restrictions were not tested. The overlay remains a separate desktop surface
  on KDE Wayland, not an in-headset overlay.
- Refresh-rate/4K/120 Hz physical display testing and physical hotplug testing
  remain as documented in Phases 1–6; Phase 7 uses the same display code.
- Phase 7 did not add video encoding DMA-BUF zero-copy, instant replay,
  in-headset overlay, portal GlobalShortcuts, HDR or embedded playback.

Recommended future improvements:

- DMA-BUF → NVENC zero-copy and hardware encoders for AMD/Intel with real
  hardware validation.
- Real-time per-process GPU memory and NVENC session-limit telemetry where a
  stable API exists.
- Visual/manual UI pass and accessibility review of Profiles, Performance,
  Settings and Overlay pages; automated overlay screenshot comparison.
- Optional more aggressive recording optimization with explicit user approval
  and a pre-flight preview of the proposed next-start settings.
- Live VR headset/OpenXR validation and per-game profile packs shared by users.
