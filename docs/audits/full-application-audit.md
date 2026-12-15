# Nebula — Full Application-Wide Technical Audit

- **Audit date:** 2026-12-15
- **Application:** Nebula 1.0.0 (Linux recording/streaming application)
- **Workspace:** `local workspace` (not a Git checkout; no commit hash available)
- **Audited builds:** `build/nebula` (debug, 137,859,944 bytes) and `build-release/nebula` (release, 14,693,480 bytes)
- **Reference environment:** CachyOS/Arch rolling, kernel 7.3.6-1-cachyos-bore, KDE Plasma 6.8.3 (Wayland), NVIDIA RTX 3060 12 GB (driver 620.73.04), Intel i5-9600K, PipeWire 1.6.12, FFmpeg/libavcodec 63.24.100, Qt 6.12.1, CMake 4.5.1
- **Supporting audit files:** [MCP tool/resource/prompt inventory](mcp-inventory.md), [raw MCP catalog](mcp-catalog.json), [prioritized remediation plan](remediation-plan.md), [document consistency check](verify-audit-docs.py), [P2 remediation report](p2-remediation.md)

## P2 remediation status (2026-12-15)

The findings below are the original audit snapshot. P1 and P2 were implemented and verified afterwards; the historical matrix and issue text are kept for traceability.

| Finding / task | Status | Verification evidence |
|---|---|---|
| H-01 / P2-01 shared GUI/MCP engine | Resolved | One authoritative engine over mode-0600 per-user socket with peer UID check; second MCP/GUI attaches; per-session permissions; disconnect keeps recording; stale socket recovery. `tests/p2_integration.py`. |
| H-02 / L-03 prompt consent and arguments | Resolved | `prepare_streaming` is prepare-only and requires explicit user authorization; all prompt arguments are declared and validated; invalid args return `-32602`. `tests/p2_integration.py`. |
| M-01 / P2-03 schema validation and output schemas | Resolved | Central `Control::invoke` input validation rejects unknown/missing/wrong-type/non-integer/out-of-range args; 24 prioritized read tools declare `outputSchema` validated against real responses. `tests/tst_p2.cpp`, `tests/p2_integration.py`. |
| M-09 / P2-03 duplicate tools | Resolved | Exactly 202 unique tool names; duplicate streaming-audio registrations removed; inventory and catalog refreshed. |
| L-02 / P2-03 subscriptions | Resolved | Unknown resource URIs rejected; subscriptions capped; notifications targeted to subscribed URIs in the changed topic. `tests/p2_integration.py`. |
| M-08 / P2-04 permission defaults and approval | Resolved | Default config/installer use `controlled` with explicit `--full` opt-in; host approval for sensitive operations; denial leaves no change; `--trusted` cannot authorize public broadcasts or production recording changes; scoped expiring Automated Testing Mode. `tests/p2_integration.py`, `tests/mcp_client.py`, `tests/stream_integration.py`. |
| M-07 / P2-05 VA-API truthfulness | Resolved | VA-API reported probe-only (`usable_for_encoding:false`) and rejected as hardware validation. Synthetic capability tests in `tests/tst_stream.cpp` (13 passed). |
| H-03 / P1-01 deletion scope | Resolved and regression-tested | Delete accepts only recognized recordings inside the recordings folder; ordinary files/symlinks rejected; approved deletion removes one recording; directory changes approval-guarded. `tests/p2_integration.py`. |

Current MCP discovery: **202 unique tools** (105 read-only, 92 controlled, 5 full), **24 output schemas**, **56 resources**, **5 prompts**; default permission mode is `controlled`. See [P2 remediation report](p2-remediation.md) for exact commands and observed results.

## Audit scope and integrity statement

This audit inspected the complete repository: `src/` (C++/QML), `tests/`, `packaging/`, `CMakeLists.txt`, and all documentation in `docs/` and `README.md`. The build, QML lint, full CTest suite, focused reruns, MCP discovery/external-client test, capability probes, and performance benchmarks were run without modifying application code or system configuration.

No recordings were deleted, no user stream was published, no credentials were printed in this report, and all automated recording/streaming tests wrote only to temporary directories and a localhost FFmpeg RTMP listener. No application code was changed; the only files created are audit documentation in `docs/audits/`.

**Verification standard used in this report:** a feature is marked `VERIFIED` only when an automated test or measurement exercised its real implementation in this audit and the observed result matched the claim. Test aids used by the suite (test-pattern video capture, virtual PipeWire nodes, simulated VR state file, localhost RTMP listener, scripted/fake overlay IPC) are called out explicitly. Features that exist in source but were not exercised in their real target environment are `UNTESTED` or `PARTIALLY WORKING`, never `VERIFIED` by inspection alone.

---

## 1. Executive summary

Nebula is a substantial, real application, not a scaffold. The recording pipeline (MKV/Matroska muxing, NVENC and x264/x265 encoding, pause/resume, crash recovery, low-disk stop), independent output paths, VR support, audio mixing, profiles, overlay and MCP control are implemented and were exercised by tests and measurements in this audit.

### Feature verification counts (from Section 3 matrix)

**181 features inspected** across 10 matrix groups (prefixes R, V, A, S, I, VR, O, P, M, G) — **97 VERIFIED**, **47 PARTIALLY WORKING**, **2 BROKEN**, **13 NOT IMPLEMENTED**, **0 MOCKED**, **20 UNTESTED**, **2 NOT APPLICABLE**. Counts are derived directly from the 181 rows in the Section 3 matrix.

### Issue counts (confirmed)

| Severity | Count |
|---|---|
| Critical | 0 |
| High | 3 (H-01, H-02, H-03) |
| Medium | 9 (M-01 … M-09) |
| Low | 8 (L-01 … L-08) |
| **Total confirmed** | **20** |

Three suspected root causes / unproven risks are kept separate from the confirmed count in Sections 19–20. Missing features are tracked separately in Section 21 and are not counted as defects.

### Most important recommended fixes

1. **P1-01:** Restrict `delete_recording` to actual recording files and prevent a Controlled tool from repointing the delete root to arbitrary folders (H-03).
2. **P2-01:** Make MCP attach to one shared application engine (single-instance service/IPC or GUI-hosted server) so GUI and MCP see the same recorder, streamer, audio, overlay, and state (H-01).
3. **P2-02:** Change `prepare_streaming` to prepare and explicitly ask the user before going live; declare real prompt arguments (H-02, L-03).
4. **P2-03/04:** Add MCP argument-output schema validation, deduplicate the three duplicate tool registrations, validate subscriptions, and replace self-asserted full-permission confirmation with a safer default and host-level approval path (M-01, M-09, M-08, L-02).
5. **P2-05:** Align encoder capability/validation code with the encoders actually implemented (VA-API currently causes false hardware acceptance on AMD/Intel) (M-07).
6. **P3-01…04:** Remove blocking main-thread polling, fix the `AudioEngine::m_apps` data race and main-thread level decay, make profile restore deterministic, and read benchmark statistics after `stop()` (M-02…M-06).

---

## 2. Complete feature inventory

Repository size: **55,374 lines** across `src/` and `tests/` (`.cpp`, `.h`, `.qml`, `.py`); **32 QML files**; 16 CTest entries (9 Qt unit tests and 7 Python integration tests); top-level documentation under `docs/` is **3,268 lines** across 10 Markdown files, plus `README.md` at 544 lines (3,812 total). Python test scripts contain **619 `check(...)` call sites** (plus the helper definition; 620 regex matches), and Qt test sources contain about **739** assertion macro occurrences.

The inventory below summarizes what exists. Every row is verified individually in the Section 3 matrix.

### Implemented subsystems (real code paths found)

- **Recording:** `MediaSession` MKV muxer, test-pattern and PipeWire/portal capture paths, NVENC/x264/x265 video encode, pause/resume timestamps, low-disk stop, MKV journal crash recovery, rename/delete/list/probe, file-size estimation, `_partN.mkv` rotation code, cleanup preference, settings persistence.
- **Video/encoding:** `HardwareCaps` probing (NVENC 8/10-bit and 4K120, x264/x265, VA-API probe only), `BitratePlanner` bitrate/quality/pixel-format planning, `VideoEncoder` libavcodec setup, cropping/scaling/color-range/color-format fields, built-in and custom presets, streaming presets.
- **Audio/PipeWire:** PipeWire registry monitor, per-source capture streams, two independent mix profiles and mixers, multi-track (up to 3 configured tracks) routing, per-app inclusion/exclusion, volumes/mutes, `MicProcessor` (channel select, gain, noise suppression, gate, compressor), input monitoring through `pw-cat`, device loss warnings, persistence.
- **Streaming:** YouTube/Twitch/custom destinations, RTMP/RTMPS URL validation, TLS connection probe, stream-key secret handling, local FFmpeg-flavored RTMP muxing via FFmpeg libraries, CBR/VBR/quality/auto modes, adaptive bitrate support, reconnect logic, dropped-frame/network statistics, independent mixer and encoder.
- **Independent outputs:** shared capture with two separate `MediaSession` instances, separate video/audio settings, separate statistics, started/stopped independently (including combined API helpers), error isolation.
- **VR/WiVRn:** OpenXR manifest/loader detection, WiVRn service/D-Bus/proc diagnostics, OpenVR paths parsing with xrizer/OpenComposite/SteamVR detection, simulated/real state-file test hook, VR mirror/test-pattern capture pipeline, VR audio settings, VR profiles, capture assessment/upscaling warnings; direct OpenXR/stereo capture explicitly unsupported.
- **Overlay:** `OverlayWindow` second QQuickView, LayerShellQt integration on KDE Wayland, KWin capture-exclusion script, KGlobalAccel shortcuts (toggle overlay/recording/streaming/screenshot/replay), overlay IPC server, MCP overlay proxy/fallback, recording/streaming/VR status, profile selector, quick actions, display selection, screenshot action, appearance settings.
- **Profiles:** built-in and user combined/recording/streaming/VR profiles, CRUD, duplicate, import/export with stream-credential stripping, categories/notes/default profile, per-game assignments, game detection, automatic/deferred switching and restore, credentials preservation.
- **MCP:** STDIO JSON-RPC server, 205 tool entries (202 unique names; 3 duplicate registrations, M-09), 56 resources, 5 prompts, permissions (read-only/controlled/full), destructive confirmation and `--trusted`, redaction/sanitization, action log, resource subscriptions and notifications, logging level handling, client list.
- **General/Linux:** settings validation/backup/atomic save, logs, session keyring via `secret-tool`, NVML/nvidia-smi telemetry, CPU/memory/disk/network stats, benchmarks and optimization recommendations, CMake build/install, desktop entry, PKGBUILD, local MCP config installer.

### Features not implemented or only preference/placeholder

| Area | Actual state |
|---|---|
| Direct OpenXR eye-buffer and stereo capture | Not implemented; tools/sources report unsupported |
| AMD AMF, Intel QSV encoding; VA-API encode path | Not implemented; VA-API probe only, not wired into encoder |
| AMD/Intel GPU telemetry | Not implemented (NVML/nvidia-smi only) |
| HDR capture/metadata, 4:2:2/4:4:4 chroma | Not implemented |
| Zero-copy GPU/DMA-BUF capture-encode path | Not implemented |
| MCP Streamable HTTP / SSE transport and HTTP auth/origin | Not implemented; STDIO only |
| MCP output schemas | Not declared on any of the 205 tool entries |
| Instant Replay | UI card says not implemented; shortcut config exists and reports "not implemented" |
| System tray/background mode, `showTrayIcon` | No tray implementation; field is persisted only; closing the window exits |
| Desktop notifications (`org.freedesktop.Notifications`) | Not implemented |
| Automatic cleanup of old recordings | Preference only; nothing deletes automatically and there is no cleanup action in the tested surface |
| VR in-headset/OpenXR overlay | Not implemented; gaming overlay is a desktop overlay |
| GNOME/wlroots global shortcuts and overlay hiding | Not implemented; KDE KGlobalAccel/KWin only |
| Public YouTube/Twitch broadcast verification | Not performed (out of audit safety scope; provider RTMP setup points are presets only) |

---

## 3. Feature verification matrix

Status legend: **VERIFIED** — exercised successfully in this audit; **PARTIALLY WORKING** — some verified behavior plus limits; **BROKEN** — implemented but not working correctly; **NOT IMPLEMENTED** — no actual implementation; **MOCKED** — product backend simulated; **UNTESTED** — implementation exists but real behavior not verified; **NOT APPLICABLE** — intentionally unsupported/out of scope.

Test-aid note: unless stated otherwise, recording tests use Nebula's real test-pattern capture source, real FFmpeg encoders and muxers, real PipeWire virtual nodes, a real localhost RTMP server, and Python external MCP clients. Portal picker, physical game windows, KDE layer-shell surfaces and physical VR hardware were not exercised.

| ID | Feature | Status | Relevant source / functions | Tests performed / results | Known problems | Recommended action |
|---|---|---|---|---|---|---|
| R01 | Desktop/screen capture through XDG portal | UNTESTED | `src/capture/PortalScreencast.*`, `CaptureEngine::chooseKind` | Portal D-Bus code inspected; automated tests use test pattern, not real monitor selection | Real portal picker/restore token and PipeWire video frames not exercised | Live test with KDE portal; record and decode monitor capture |
| R02 | Application-window capture through portal | UNTESTED | `PortalScreencast`, `CaptureKind::Window` | Not exercised; only source selection logic | Real window picker not verified | Live portal window capture test |
| R03 | Game window recording | UNTESTED | `CaptureEngine`, profiles/game detection | Simulated game state only; no real game window captured | Real game capture via portal untested | Test with a real game on reference system |
| R04 | Capture source selection/switching (desktop, window, PipeWire, test, VR mirror) | PARTIALLY WORKING | `AppController::setSourceSettings`, `Control::activateScene`, `CaptureEngine` | `add_source`/`set_active_scene` test pattern verified; `get_capture_status` shows active source; PipeWire node selection/validation unit tests | Real portal/PipeWire-video/VR mirror switching unverified | Add live portal/node tests; cover scenes in GUI |
| R05 | Recording start/stop | VERIFIED | `AppController::startRecording/stopRecording`, `MediaSession` | `mcp`, `audio_routing` diagnostic, `output_integration`, `phase7_integration`; files exist and probe valid | None in tested paths | Keep regression coverage |
| R06 | Recording pause/resume | VERIFIED | `MediaSession::pause/resume`, `AppController::pauseRecording` | `mcp` test happy path verified; recovery/recorder unit tests | Paused duration excluded from stats (verified in test) | None |
| R07 | Resolution change applied to recording | VERIFIED | `VideoSettings`, `MediaSession`, `VideoEncoder` | `output_integration`, `tst_recorder` (1080p/1440p/4K); decoded files report expected dimensions | 4K120 only tested with HEVC NVENC capability | None |
| R08 | FPS change applied to recording | VERIFIED | `VideoEncoder`, `MediaSession` | `tst_recorder` rows 30/60/120 FPS; `phase7_sustained` 1080p60; output integration | None | None |
| R09 | H.264 recording | VERIFIED | `VideoEncoder` (`h264_nvenc`, `libx264`) | `mcp`, `phase7_sustained`, `audio_routing` diagnostic, `tst_recorder` | None | None |
| R10 | HEVC 8-bit recording | VERIFIED | `VideoEncoder` (`hevc_nvenc`, `libx265`) | `tst_recorder` 1440p60/4K60/4K120; `output_integration` HEVC recording | None | None |
| R11 | HEVC 10-bit recording | VERIFIED | `VideoEncoder`, `BitratePlanner::pixFmt` | `tst_recorder` `1080p60-hevc-10bit` passed on NVENC; `p010le` planner tests | Full-range/DSP metadata not inspected in output | Add decoded pixel-format/range check |
| R12 | NVENC hardware encoding | VERIFIED | `HardwareCaps`, `VideoEncoder` | Capability probe; NVENC H.264/HEVC/10-bit/4K120 tests; sustained 1080p60 0 drops | NVENC session-limit detection unavailable | Keep benchmarking concurrent sessions |
| R13 | x264/x265 software encoding | VERIFIED | `VideoEncoder`, `HardwareCaps` | `tst_recorder` software fallbacks; `phase7_sustained` x264 benchmark 41.7 FPS | Benchmark zero-frame race M-06 can affect short software benchmarks | Fix M-06 / P3-04 |
| R14 | Bitrate modes (CBR, VBR, Quality, Auto, Manual) | VERIFIED | `BitratePlanner`, `VideoEncoder`, `tst_planner` | Planner unit tests; `tst_recorder` quality/CBR/VBR cases; streaming validation/unit tests | Auto mode behavior under changing load not exhaustively measured | Add controlled network/CPU degradation test |
| R15 | Quality presets | VERIFIED | `QualityPreset`, `BitratePlanner` | Unit tests for bits-per-pixel and planner output; recording quality cases | Visual quality not scored | Optional VMAF comparison |
| R16 | Video/recording presets (built-in, custom create/apply/delete) | VERIFIED | `ControlTools` preset handlers, `Config` presets | `mcp` create/apply/delete; `tst_config` built-ins; phase 7 preset tests | None | None |
| R17 | Recording directory and filename template | VERIFIED | `AppController::recordingsDir`, filename builder, `set_recording_directory` | `mcp` set directory/estimate/list; `tst_config` filename template tests | Directory change has security impact H-03 | Restrict delete guard / P1-01 |
| R18 | Recording file handling: list, search, probe, rename, delete | VERIFIED | `RecordingModel`, `AppController::renameRecordingFile/deleteRecordingFile` | `mcp` list/rename/delete/active-delete rejection; `recorder` test | Delete scope is too broad (H-03) | P1-01 |
| R19 | MKV container support | VERIFIED | `MediaSession` matroska muxer | All integration recordings are MKV; ffprobe validates H.264/HEVC/AAC/Opus and multiple tracks | None | None |
| R20 | Crash recovery of interrupted recordings | VERIFIED | `Recovery` module, journal, `AppController::recoverAll` | `recovery` CTest passed (4.30 s); crash-writer test; phase 7 recovery checks | None | None |
| R21 | Recording size estimation | VERIFIED | `estimateRecordingSize`, `BitratePlanner` | `mcp` `estimate_recording_size` for constant bitrate and quality modes | Estimate is planner-based, not a measured post-encode size | None |
| R22 | Disk-space monitoring and low-disk stop | VERIFIED | `MediaSession` free-space check, `AppController` disk stats | `output_integration` test 17 forced low disk via test hook; recording stopped with `disk` error while streaming continued | Only tested via disk-free override, not physical full filesystem | Keep test hook and add optional real small-loopback test |
| R23 | Automatic file rotation by `maxFileSizeMb` | UNTESTED | `MediaSession::rotateIfNeeded/rotate` (`src/output/MediaSession.cpp:678-727`) | Planner unit test checks size cap only; no integration/unit test of `_partN.mkv` rotation found | Rotation path has no automated coverage; journal/part handoff unverified | Add recorder test producing >1 part and probing both files |
| R24 | Recording settings persistence | VERIFIED | `Config`, `AppSettings`, `AppController` save | `tst_config`, restart/persistence sections of `audio_routing` and `phase7_integration` standalone rerun | None | None |
| R25 | Automatic cleanup of old recordings | NOT IMPLEMENTED | `AppSettings::autoCleanup/cleanupKeepDays`, UI preference | Stored and displayed only; UI text explicitly says it never deletes | No cleanup action exists in tested API/UI; preference is inert | Implement explicit cleanup action or remove preference (P4-05) |
| V01 | Encoder detection/capability probing | VERIFIED | `HardwareCaps::detect`, `probe` | `phase7_sustained` caps log: NVENC H.264/HEVC/10-bit/4K120, x264, x265 true | VA-API reported despite not being usable (M-07) | P2-05 |
| V02 | Encoder configuration validation vs actual support | PARTIALLY WORKING | `StreamSupport::streamCodecAvailable`, `Control::validateVideo`, `HardwareCaps::hardwareAvailable` | NVENC/x264/x265 validation tests pass; source audit finds VA-API mismatch | `StreamSupport.cpp:34-36` treats VA-API as hardware while encoder only uses NVENC/CPU (M-07) | P2-05 |
| V03 | AMD hardware encoding (VA-API/AMF) | PARTIALLY WORKING | `HardwareCaps` probe, `VideoEncoder` | Probe code exists for `h264_vaapi`/`hevc_vaapi`; no encode path; no AMD hardware available | Probe-only; AMF absent; UI/validation can mislead | Wire VA-API encode or label probe-only consistently (P4-02) |
| V04 | Intel hardware encoding (VA-API/QSV) | PARTIALLY WORKING | `HardwareCaps`, `VideoEncoder` | Probe-only; no Intel GPU test | QSV absent; same validation mismatch | Same as V03 |
| V05 | 8-bit color formats | VERIFIED | `VideoEncoder::avPixelFormat`, `BitratePlanner` | Planner `yuv420p`; encoding tests decode H.264/HEVC 8-bit | None | None |
| V06 | 10-bit color formats | VERIFIED | `VideoEncoder`, planner `p010le`/`yuv420p10le` | 10-bit HEVC recording test passed via NVENC; planner tests | Actual decoded chroma/bit-depth metadata not checked | Add ffprobe pixel format assertion |
| V07 | Color range (limited/full) | PARTIALLY WORKING | `VideoEncoder.cpp:136,232,335` | Config/validation/planner paths inspected; no test asserts decoded full-vs-limited metadata | Range conversion wired but output not verified | Add encode + metadata test |
| V08 | Scaling to different output resolutions | VERIFIED | `VideoEncoder` swscale, shared capture | `output_integration` 1280x720 rec vs 640x360 stream decoded; 4K tests | None | None |
| V09 | Cropping and aspect ratio | PARTIALLY WORKING | `VideoEncoder` crop fields, VR source assessment | VR assessment tests check crop trimming; no test encodes a cropped recording and verifies pixel dimensions | Actual encoded crop not verified | Add crop recording test |
| V10 | Encoder presets (NVENC p1–p7, x264 presets) | PARTIALLY WORKING | `VideoEncoder` option setup, `Config` validation | Preset validation/config tests; values are passed to FFmpeg | No differential quality/latency test proving preset effect | Add low-level encode test or documented validation |
| V11 | HDR capture / HDR metadata | NOT IMPLEMENTED | — | Not present in source | — | Document/roadmap (P4) |
| V12 | 4:2:2 / 4:4:4 chroma | NOT IMPLEMENTED | — | Pixel formats are 4:2:0 8/10-bit | — | Document/roadmap |
| V13 | Zero-copy GPU capture/encode (DMA-BUF) | NOT IMPLEMENTED | — | Source frames are converted through CPU/swscale buffers | Extra GPU-to-CPU copies remain | Consider as performance backlog |
| A01 | PipeWire monitor/integration | VERIFIED | `AudioEngine::Monitor` (`src/audio/AudioEngine.cpp`) | `audio_routing` diagnostic rerun over real PipeWire with virtual nodes passed | Two full-suite runs failed on a meter timeout (M-04); data race M-03 | P3-02 |
| A02 | Application audio detection | VERIFIED | `AudioEngine::onNodes`, `AudioAppModel` | `audio_routing` diagnostic: apps Roblox, Discord, Browser detected as real PipeWire streams | Read/write race on `m_apps` M-03 | P3-02 |
| A03 | Output and microphone device detection | VERIFIED | `AudioEngine` monitor, `queryDefaults`, device list | Diagnostic test creates virtual sink/source and lists them; real defaults via `pactl` | `pactl` calls block event loop M-02 | P3-01 |
| A04 | Microphone selection per mix | VERIFIED | `AudioProfile::micNode`, `setMicrophone`, `reconcile` | Diagnostic test switches recording/streaming mics independently and opens capture channel | None | None |
| A05 | Desktop audio capture | VERIFIED | `AudioEngine::reconcile/mixFrames` | Diagnostic test records desktop-only virtual sink track and decodes tone | Real hardware speaker/monitor not tested separately | None |
| A06 | Per-application include-selected capture | VERIFIED | `AudioEngine::appIncludedInProfile`, mix profiles | Diagnostic decoded recordings: tracks contain only selected app tones | Meter timeout under full-suite load M-04 | P3-02 |
| A07 | Per-application exclusion | VERIFIED | `appIncludedInProfile`, exclusion lists | Diagnostic decoded recordings: excluded app absent/silent; streaming exclusion independent | Full-suite meter timeout (M-04) | P3-02 |
| A08 | Recording audio mixer | VERIFIED | `AudioEngine` bus 0, tracks | Diagnostic multitrack decoding, volume/gain tests | None in decoded results | None |
| A09 | Streaming audio mixer independent from recording | VERIFIED | `AudioEngine` bus 1, separate `AudioProfile` | `audio_routing` diagnostic and `output_integration` verify different apps/gains in separate mixes/tracks | Verify timing flake does not represent routing failure | P3-02 |
| A10 | Volume and mute controls per mix/app | VERIFIED | `AudioEngine::mixFrames`, `AudioProfile` fields | Diagnostic tests independent volumes/gains and mute; decoded level differences | One test failed on transient silence (M-04) | None |
| A11 | Audio processing (gain, channel select, noise suppression, gate, compressor) | VERIFIED | `MicProcessor::process`, `AudioEngine.cpp:988-995` | `tst_audio.cpp:401-480` unit tests for channel select, gain, gate, compressor, suppression; integration config independence | DSP audible quality not subjectively reviewed | Optional audio QA |
| A12 | Audio/video synchronization | VERIFIED | `MediaSession` timestamp logic, audio ring | `mcp` and `output_integration` span checks; diagnostic sync test passed | None observed | None |
| A13 | Multiple audio tracks | VERIFIED | `AudioProfile::tracks`, `MediaSession` audio streams | Diagnostic test 15: 3-track MKV, per-track tones, names, mute/disable; test 16 sync | None in diagnostic decode | None |
| A14 | Audio codecs (AAC/Opus) and sample/channel settings | VERIFIED | `MediaSession` audio encoder, `Config::validateAudioQuality` | Diagnostic tests decode AAC and Opus tracks and check 48 kHz stereo; unit validation | None | None |
| A15 | Microphone input monitoring (`pw-cat`) | UNTESTED | `AudioEngine` monitor timer, `pw-cat` process | No automated test drives `micMonitor` playback path; config persistence only | Subprocess monitoring path untested end-to-end | Add test or document manual verification |
| A16 | Audio device disconnection handling | VERIFIED | `AudioEngine` warnings, `AppController` ticks | Diagnostic tests 13/14: mic and output disconnect warnings, recording continues, alternate mic selected, warning clears | Test uses virtual PipeWire nodes | None |
| A17 | PipeWire daemon restart recovery | PARTIALLY WORKING | `AudioEngine::Monitor` core error callback, `PipeWireVideo`/`AudioSource` error callbacks | Source inspection: errors are logged/reported; no automatic full monitor reconnect loop found; no daemon-restart test | Capture streams fail/report; audio monitor reconnect unverified/absent | Add reconnect logic + restart test (P3-05) |
| A18 | Routing persistence across restart | VERIFIED | `AppSettings`, config serialization | Diagnostic test 17: track names, assignments, mic and routing persist across restart | None | None |
| S01 | YouTube/Twitch provider setup and RTMPS/RTMP URL defaults | VERIFIED | `StreamSupport::streamServers/isRtmpUrl`, `StreamSettings` | `stream_integration` validation of provider presets/defaults and HEVC rejection; no public publish attempted | Provider ingest policies beyond RTMP URL/key are not integrated | None |
| S02 | Custom RTMP URL | VERIFIED | `StreamSettings`, `MediaSession` stream muxer | `output_integration` publishes real video+audio to localhost RTMP and probes FLV | Public server unverified by audit rules | None |
| S03 | RTMPS/TLS connection probe | VERIFIED | `StreamSupport::testConnection` | `mcp`: RTMPS probe reports `tls: true`, handshake info, never sends key | Actual RTMPS publish not tested (S20) | Add local TLS RTMP test if needed |
| S04 | Stream destinations CRUD/active selection | VERIFIED | `ControlTools` destinations, `StreamSupport` | `mcp`/phase tests create, activate, inspect, delete with confirmation; keys stay out of responses | None | None |
| S05 | Stream key storage and non-disclosure | VERIFIED | `SecretStore`, `Config`, redaction helpers | `mcp` and `phase7_integration` assert keys/embedded URL secrets absent from tools, resources, profiles, exports, settings storage; keyring tests conditional on Secret Service | Keyring locked/unavailable fallback not fully verified in this environment | Keep secret tests |
| S06 | Stream connection testing without sending key | VERIFIED | `StreamSupport::testConnection`, MCP tool | `mcp` checks `key_sent: false`, reachability, TLS handshake | None | None |
| S07 | Streaming start/stop with real transmission | VERIFIED | `MediaSession` mode Stream, FFmpeg FLV/RTMP output | `output_integration`, `vr_integration` local publish; decoded FLV has real H.264/AAC; stats encoded frames > 0 | Public providers not tested | None |
| S08 | Streaming H.264 | VERIFIED | `VideoEncoder`, stream profile | Local FLV/tests decode H.264 at configured resolutions/FPS | None | None |
| S09 | Streaming HEVC to compatible custom destination | UNTESTED | `StreamSupport` HEVC path, `MediaSession` | Tests verify HEVC rejection on YouTube/Twitch; no local HEVC publish test found | HEVC FLV/RTMP publish path not exercised | Add local listener test |
| S10 | Streaming NVENC hardware encoding | VERIFIED | `HardwareCaps`, `VideoEncoder`, stream settings | `stream_integration` asserts auto chooses hardware and actual encoder reported; local streaming passes | AMD/Intel absent | P4-02 |
| S11 | Streaming software encoding | UNTESTED | `VideoEncoder` software path for stream | Encoding path shared with recording, but no explicit forced-software stream test found | Stream software path not independently verified | Add forced x264 stream test |
| S12 | Streaming bitrate/quality controls and validation | VERIFIED | `StreamSupport::validateStream`, `BitratePlanner`, presets | Unit stream tests; `stream_integration` preset apply/save/delete, CBR/quality validation | VA-API validation mismatch M-07 | P2-05 |
| S13 | Automatic/adaptive bitrate adjustment | VERIFIED | `AppController` stream tick/bitrate controller, `StreamSupport` | `stream_integration` adaptive bitrate/congestion tests passed | Behavior on real WAN unverified | None |
| S14 | Reconnection and network loss handling | VERIFIED | `AppController::scheduleStreamReconnect/startStreamingAttempt`, `StreamSupport::classifyError` | `stream_integration` reconnect/backoff/cancel tests passed; error kinds classified; user stop cancels reconnect | None | None |
| S15 | Network monitoring, stability, dropped-frame statistics | VERIFIED | `MediaSession::stats`, `AppController`, `get_stream_health` | `stream_integration` checks network/encoder/capture drop counters and stability; health offline works | None | None |
| S16 | Streaming audio routing in transmitted stream | VERIFIED | separate stream mixer, `MediaSession` audio | Local FLV decodes AAC audio matching stream mix; independent mix tests | None | None |
| S17 | Streaming failure isolation and error history | VERIFIED | `MediaSession` error signals, `AppController` error history | `output_integration` tests 14/15 encoder failures isolate outputs; disk full stops recording only | None | None |
| S18 | Streaming capability validation correctness | PARTIALLY WORKING | `StreamSupport.cpp:31-44`, `HardwareCaps` | NVIDIA validation passes; static audit finds false VA-API hardware | M-07 | P2-05 |
| S19 | Public YouTube/Twitch broadcast | UNTESTED | provider presets/RTMP | Deliberately not attempted | No provider-side end-to-end validation | Manual user test with real key |
| S20 | Public RTMPS publish | UNTESTED | RTMPS muxer path | TLS probe only; no actual RTMPS stream publish | RTMPS send path unverified | Add local TLS RTMP test |
| I01 | Simultaneous recording/streaming at different resolutions | VERIFIED | two `MediaSession` objects, shared capture, separate encoders | `output_integration` decodes 1280x720 recording + 640x360 stream simultaneously | None | None |
| I02 | Different frame rates simultaneously | VERIFIED | `MediaSession` encode loops | `output_integration` 30 FPS rec + 60 FPS stream; decoded metadata verified | None | None |
| I03 | Different codecs simultaneously | VERIFIED | separate `VideoSettings` | `output_integration` HEVC recording + H.264 streaming verified in decoded files | None | None |
| I04 | Different hardware/software encoders simultaneously | UNTESTED | `VideoEncoder` per session, separate `MediaSession` | Tests use hardware for both or shared Auto; no explicit mixed NVENC+x264 simultaneous test found | Mixed-encoder resource contention not verified | Add mixed-encoder localhost benchmark test |
| I05 | Different bitrate modes/quality simultaneously | VERIFIED | separate `VideoSettings` and planners | `output_integration` quality HEVC recording vs CBR H.264 stream; settings/decoded checks | None | None |
| I06 | Independent audio mixes simultaneously | VERIFIED | two mix profiles/buses | `audio_routing` diagnostic and `output_integration` decode different audio per output | Full-suite meter flake M-04 | P3-02 |
| I07 | Separate start/stop controls and combined start/stop | VERIFIED | `AppController` start/stop and combined methods, overlay IPC | `output_integration` test 18 via overlay IPC; MCP start/stop separate | Results depend on overlay test double (O16) | None |
| I08 | Recording failure does not stop streaming | VERIFIED | separate sessions, error handling | `output_integration` tests 14/17: recording encoder failure/low disk leaves stream live | None | None |
| I09 | Streaming failure does not stop recording | VERIFIED | separate sessions, reconnect/error handling | `output_integration` test 15 and stream failure tests; recording continues | None | None |
| I10 | Shared capture and independent statistics | VERIFIED | `CaptureEngine` shared by controller, per-session stats | `output_integration` checks shared capture readings, separate FPS/bitrate/drop info and `get_output_statistics` | `runBenchmark` reads stats before stop (M-06) | P3-04 |
| VR01 | OpenXR runtime detection | PARTIALLY WORKING | `VrManager` manifest/loader probing, `AppControllerVrStatus` | Real host filesystem/loader probes run; integration uses simulated state for transitions and verifies fields | Multiple live OpenXR runtimes not switched/tested | Live runtime test |
| VR02 | WiVRn installation/service/D-Bus/diagnostics | PARTIALLY WORKING | `VrManager` D-Bus/proc/log probes, `vrWivrnMap` | Real probes/diagnostics read; simulated tests validate state reporting | Live WiVRn service state transitions via D-Bus not exercised | Manual live test |
| VR03 | Headset connection/status detection | PARTIALLY WORKING | `VrManager`, simulated state hook | State-file tests verify headset connect/disconnect transitions and output behavior | No physical Quest 3S/headset tested | Live headset test |
| VR04 | VR application detection | PARTIALLY WORKING | `/proc` scan, `VrManager`, test state file | Simulated app start/stop tests pass; `/proc` scan logic exists | Real SteamVR/OpenXR game not launched | Live game test |
| VR05 | VR mirror detection/selection | PARTIALLY WORKING | `VrWindowProbe`, KWin/D-Bus window list, `list_vr_sources`, test state | Simulated windows selected/reappeared; missing mirror tests; assessment checks source resolution | Real KDE mirror window not probed/selected | Live test with WiVRn dashboard |
| VR06 | VR mirror recording | PARTIALLY WORKING | VR source path in `AppControllerVr*`, `CaptureEngine` | Simulated mirror selection + test-pattern capture recording passes; real mirror capture not tested | Actual WiVRn preview window capture unverified | Live end-to-end VR recording test |
| VR07 | VR audio detection/routing | PARTIALLY WORKING | VR audio settings, extra mics/virtual sink, audio mix profiles | VR audio settings/routing tests (simulated state + real audio configs); decoded routing in shared audio tests | Live headset/controller audio and WiVRn virtual nodes not exercised | Live VR audio test |
| VR08 | VR recording profiles | VERIFIED | `vr.builtinProfiles`, `set_vr_profile`, unified profile VR block | `vr_integration`/`phase7_integration` verify built-in VR presets and combined profile VR enable/disable behavior | Real encode of VR mirror profile still part of VR06 | Keep tests |
| VR09 | VR streaming (mirror/test-pattern path) | PARTIALLY WORKING | VR capture + streaming pipeline | Simulated VR + localhost/test-pattern output verified through shared pipeline | No real headset/mirror streaming | Live test |
| VR10 | Direct OpenXR eye-buffer capture | NOT IMPLEMENTED | `VrManager` reports unsupported | Tests assert unsupported/rejected with clear reason | Explicitly out of scope | Document; optional future Vulkan layer |
| VR11 | Stereo / separate-eye capture | NOT IMPLEMENTED | `VrManager` reports unsupported | Tests assert unsupported | Depends on direct capture | Document |
| VR12 | xrizer compatibility detection | PARTIALLY WORKING | OpenVR paths parsing (`VrManager.cpp:480-520`) | Source/tests cover detection fields and simulated configs | Real xrizer installation/runtime test not performed | Live verify on reference system |
| VR13 | OpenComposite compatibility detection | PARTIALLY WORKING | OpenVR paths parsing | Detection code and fields exist; same simulated tests | No real OpenComposite runtime test; no interaction beyond detection | Live verify |
| VR14 | VR in-headset overlay | NOT IMPLEMENTED | — | Not present; desktop overlay only | — | Document/roadmap |
| VR15 | Physical Quest 3S + WiVRn end-to-end capture | UNTESTED | VR pipeline | Not available in audit environment | Core goal unverified on real hardware | Priority live validation |
| O01 | Overlay open/close | PARTIALLY WORKING | `OverlayWindow`, `AppController::showOverlay/hideOverlay`, `Overlay.qml` | Offscreen/scripted IPC tests exercise state and controls; no real KDE window shown visually | Real layer-shell surface/open/close over game unverified | Live KDE overlay test |
| O02 | Configurable global hotkeys | PARTIALLY WORKING | `GlobalShortcuts` (KGlobalAccel), `AppController` actions | Shortcut config persistence and validation tests; KGlobalAccel compiled in and available on host | Live key press over fullscreen game not exercised | Manual/live test |
| O03 | Shortcut persistence | PARTIALLY WORKING | `AppSettings::overlay`, `Config` | `tst_output` persistence/independence test; MCP shortcut listing | Actual KGlobalAccel registration persistence across session untested | Live test |
| O04 | Shortcut conflict handling and validation | PARTIALLY WORKING | `GlobalShortcuts::conflictFor/validate`, `AppController::setOverlayShortcut` | Source validation exists; config tests cover distinct defaults; no automated conflict-rejection test found | Conflict UI/live registration not verified | Add unit test + live check |
| O05 | KDE Plasma Wayland layer-shell overlay above fullscreen games | UNTESTED | `OverlayWindow.cpp:63-135` LayerShellQt, `KWinCaptureRule` | Dependency detected and compiled (`NEBULA_HAVE_LAYERSHELLQT` inferred by CMake probe); no live compositor test | Fullscreen/exclusive behavior unverified | Live KDE test (P4-01) |
| O06 | Overlay appearance/rendering | PARTIALLY WORKING | `Overlay.qml` (830 lines), `OverlayWindow::grab` | QML lint clean; offscreen build; scripted IPC tests exercise actions, not visual rendering | Visual layout/scaling/animation not viewed in this audit | Capture visual screenshots/live review |
| O07 | Overlay positioning, display selection, multi-monitor | PARTIALLY WORKING | `overlayTargetScreen`, `selectScreen`, KScreen/primary detection | MCP display tests use real screen list in offscreen mode; selection was not verified on multiple physical monitors | Real multi-monitor/fractional scaling untested | Live multi-monitor test |
| O08 | Fullscreen game behavior | UNTESTED | LayerShell overlay, `KWinCaptureRule` | Not exercised against a real fullscreen game | Top-layer input/focus behavior unverified | Live game test |
| O09 | Recording controls in overlay | PARTIALLY WORKING | `Overlay.qml`, overlay IPC handlers | `output_integration` test 18 via fake overlay IPC starts/stops recording independently | Real GUI overlay click path untested | Live test |
| O10 | Streaming controls in overlay | PARTIALLY WORKING | `Overlay.qml`, overlay IPC handlers | Same scripted IPC test 18; independent stop/start; localhost stream decoded | Real GUI overlay click path untested | Live test |
| O11 | Screenshot control | UNTESTED | `AppController::takeScreenshot`, overlay button, shortcut | Config/settings tests only; no automated screenshot capture/decode test found | Portal/test-frame screenshot path unverified | Add integration test for test-pattern screenshot |
| O12 | Recordings library access from overlay | PARTIALLY WORKING | `Overlay.qml:660-711`, `Nav.page` + `raiseMainWindow` | QML wiring sets recordings page and raises main window; scripted/visual behavior not tested | Real overlay-to-main window navigation untested | Live test |
| O13 | Settings access from overlay | PARTIALLY WORKING | `Overlay.qml:660-711` | QML wiring sets settings page and raises main window; untested live | Real overlay-to-main window navigation untested | Live test |
| O14 | Recording/streaming/VR status indicators | PARTIALLY WORKING | `Overlay.qml` top/cards/VR strip; QML properties | QML lint; state properties exist; scripted tests check status via IPC; visually unverified | Real overlay rendering with VR/stream state not viewed | Visual + live test |
| O15 | Overlay exclusion from capture (KWin script) | PARTIALLY WORKING | `KWinCaptureRule::setEnabled/runKWinScript/cleanup` | Script generation/DBus code present; overlay tests do not run real KWin; cleanup called in destructor | Actual exclusion from portal capture and fullscreen overlay unverified | Live KDE capture-exclusion test |
| O16 | MCP overlay controls/proxy | PARTIALLY WORKING | `McpServer` overlay tools, `OverlayIpc`, `NEBULA_TEST_OVERLAY_IPC` | MCP test verifies fallback/offline errors and resources; output test uses fake overlay IPC for start/stop/status | Real GUI IPC socket path untested; headless MCP returns `overlay_unavailable` for GUI-only actions | Add test with real GUI offscreen IPC |
| O17 | Overlay performance overhead | UNTESTED | Overlay QML/rendering | No measurement performed; no overlay-specific benchmark found | Overhead unquantified | Measure in live overlay test |
| O18 | Instant replay control | NOT IMPLEMENTED | `Overlay.qml:181-242`, `toggleReplay` config, `GlobalShortcuts` | UI says unavailable; shortcut callback reports not implemented; tool/config rejects setting | Placeholder card and configurable empty shortcut remain | Implement or remove/dead-code cleanly (P4-06) |
| P01 | Profile creation | VERIFIED | `AppController::createProfile`, `ControlTools` profiles | `phase7_integration` standalone + unit tests; MCP create | None | None |
| P02 | Profile editing/rename/update from current | VERIFIED | `update_profile`, `updateProfile` | `phase7_integration` rename/category/note/from_current; unit validation | None | None |
| P03 | Profile deletion | VERIFIED | `delete_profile`, `deleteProfile` | Phase 7 tests delete custom, reject built-in with conflict, confirmation enforcement | None | None |
| P04 | Profile duplication | VERIFIED | `duplicateProfileById`, `duplicate_profile` | `phase7_integration:267-274` duplicates user profile and sets default | None | None |
| P05 | Profile import | VERIFIED | `import_profile` | Phase 7 tests valid/injected/legacy imports, traversal rejection, overwrite confirm, credential stripping | None | None |
| P06 | Profile export | VERIFIED | `export_profile` | Phase 7 asserts portable `nebula-profile` object and absence of keys/URL secrets | None | None |
| P07 | Recording profiles | VERIFIED | unified profile recording block, `applySettings` | Phase 7 applies 720p30 recording profile and preserves recording state | None | None |
| P08 | Streaming profiles | VERIFIED | unified profile streaming block | Phase 7 streaming profile activation keeps key/destination; streaming-only switches while recording | None | None |
| P09 | VR profiles | VERIFIED | unified profile VR block, builtin VR profiles | `vr_integration`/`phase7_integration` VR profile tests | Live VR runtime still unverified (VR15) | None |
| P10 | Combined profiles | VERIFIED | unified profiles type combined | Phase 7 combined profiles with/without VR block verified | None | None |
| P11 | Built-in/default profiles | VERIFIED | `builtinProfiles`, default profile | Phase 7 lists 5 built-ins and sets default profile | None | None |
| P12 | Profile persistence | VERIFIED | `UnifiedProfile` config serialization | Phase 7 restart/persistence tests; profile saved fields verified | None | None |
| P13 | Per-game profile assignments | VERIFIED | assignments/patterns, `assign_profile_to_application` | Phase 7 tests assign/detect simulated game and defer/restore rules; passing standalone and rerun | Needs real game exe/window test | Keep tests |
| P14 | Automatic game detection | PARTIALLY WORKING | `refreshRunningApplications`, `/proc` scanning, test state file | Simulated game detected by PID/state file; real `/proc` scan not checked against a real game | Real game binaries/window classes not exercised | Live game detection test |
| P15 | Automatic profile switching and restore | PARTIALLY WORKING | `AppControllerProfiles`, pending profile logic | Phase 7 standalone passed all 205 checks; full suite timed out on previous-profile restore (M-05) | Intermittent restore timeout under load | P3-03 |
| P16 | Profile switch preserves stream credentials/unrelated settings | VERIFIED | `Control::activateProfile`, credential copy rules | Phase 7 checks key/destination kept across profile switches; key ignored on import | None | None |
| M01 | MCP STDIO transport, initialize, client connection/disconnect | VERIFIED | `McpServer::start/readStdin/handleInitialize`, `main.cpp:147-180` | External client test (`mcp` CTest, 12.51 s) initializes and completes session; EOF quits; `packaging/install-mcp-config.sh` config matches Freebuff format | One STDIO client per process by design | None |
| M02 | MCP Streamable HTTP/SSE transport | NOT IMPLEMENTED | `McpServer` only QSocketNotifier STDIN | Not present; documented as STDIO-only | No HTTP auth/Origin because no listener; remote clients unsupported | Implement only if remote use is required (P4-04) |
| M03 | MCP protocol negotiation and JSON-RPC error handling | VERIFIED | `handleInitialize`, `processLine`, `sendError` | External test negotiates 2025-11-25/2025-06-18; parse/protocol/tool errors exercised (e.g., confirmation required, invalid args, missing resource) | Unsupported requested version falls back to server version (spec-acceptable; clients should handle) | Continue protocol tests |
| M04 | Tool registration and discovery | PARTIALLY WORKING | `ControlTools::tools()`, `McpServer::toolList` | Fresh discovery: 205 entries / 202 unique names, all objects, all input schemas `type: object`, `additionalProperties: false`; catalog saved | Three names (`set_stream_audio_source`, `set_stream_audio_volume`, `set_stream_audio_exclusions`) are each registered twice (the source and volume pairs differ slightly in description/schema text; the exclusions pair is identical) (M-09); 10 entries only name-listed in tests (M06) | Deduplicate and add uniqueness test (P2-03); add coverage (P5-04) |
| M05 | Tool handler presence / no unimplemented handler | VERIFIED | `ControlTools.cpp` (~4,665 lines), `Control::invoke` | Inventory cross-check found handlers for all 205 entries (202 unique names); no missing handler or explicit fake-success stub | Complexity in one monolith file | Refactor later (not required) |
| M06 | Tool runtime exercise beyond discovery | PARTIALLY WORKING | All tool handlers | Inventory: 194 entries referenced/invoked beyond discovery; 10 listed-only entries: `get_stream_encoder_capabilities`, `list_sources`, `remove_source`, `update_source`, `set_source_enabled`, `remove_profile_assignment`, `hide_overlay`, `set_global_shortcut`, `reset_global_shortcut`, `set_overlay_monitor`; `get_mcp_status` has no literal test ref | Listed-only tools are not fully exercised in error/state paths | P5-04 targeted tests |
| M07 | Resource registration and discovery | VERIFIED | `Control::resources()`, `McpServer::resourceList` | Fresh discovery: 56 resources; test reads key resources across recorder/video/audio/streaming/output/VR/overlay/mcp | None | None |
| M08 | Resource reads reflect current state and structured errors | VERIFIED | `Control::readResource`, `handleResourceRead` | `mcp`, `audio_routing`, `vr_integration` read resources and compare with tools; unknown URI returns -32002 | Subscription validation gap L-02 | P2-03 |
| M09 | Resource subscriptions and update notifications | PARTIALLY WORKING | `McpServer.cpp:63-75,243-255` | Tests subscribe to recorder/streaming/audio resources and receive `notifications/resources/updated` | Subscribe accepts any nonempty URI; every Control change notifies all subscribed URIs (L-02) | P2-03 |
| M10 | Prompt registration/list | VERIFIED | `Control::prompts()`, `prompts/list` | 5 prompts discovered; `prompts/get` tested in `mcp_client.py` and `vr_integration.py` | Argument schema gap L-03 | P2-02 |
| M11 | Prompt guidance quality and arguments | PARTIALLY WORKING | `Control::promptMessages` (`Control.cpp:2531-2630`) | Prompts reference real tools/steps; tested responses | `prepare_streaming` tells agent to start broadcast without asking (H-02); all prompts declare empty arguments while VR prompt reads `fps` (L-03); `optimize_recording` first line says "running Nebula recorder" although MCP is headless separate process | P2-02 |
| M12 | Structured tool error handling | VERIFIED | `Control::fail`, `McpServer::handleToolsCall` | Tests assert error codes (`confirmation_required`, `permission_denied`, `invalid_argument`, `conflict`, `not_found`, `overlay_unavailable`, etc.) and `isError: true` | Error messages in some tools generic; no schema-level errors (M01) | P2-03 |
| M13 | Input schema correctness and runtime validation | PARTIALLY WORKING | `ControlTools` schema builders, `McpServer` | All tool schemas generated as object/false additionalProperties; discovery validates names/types | No generic JSON-Schema validation in server; validation is per-handler and not uniform; some tools accept aliases/docs drift | P2-03 |
| M14 | Tool output schemas | NOT IMPLEMENTED | `McpServer::toolList` | All 205 entries lack `outputSchema` (0/205) | Clients cannot validate structured outputs upfront | Add schemas or document intentional omission (P2-03) |
| M15 | MCP permission modes | VERIFIED | `Control::setPermission`, `Control::invoke/allows`, `main.cpp` flags | `mcp` tests read-only refuses changes, full allows confirmed operations, trusted skips confirm; controlled default documented | Installed Freebuff config uses `full` (M-08) | P2-04 |
| M16 | Destructive action protection | PARTIALLY WORKING | `Control::needsConfirmation`, destructive tool flags, `ControlTools` handlers | Tests verify confirm=false rejected, confirm=true allowed, read-only blocked, trusted bypasses; active recording delete blocked | Confirm is a self-asserted argument; delete scope too broad (M-08, H-03) | P1-01, P2-04 |
| M17 | Secret redaction in tools, resources, profiles, logs | VERIFIED | `sanitizeText`, `redactArgs`, resource/profile scrubbers, `SecretStore` | Tests inject stream keys/embedded URL secrets and assert absence from settings resource, profiles, exports, diagnostics, action log; TLS probe never sends key | Action log file permission race/lifetime L-05 | P5-02 |
| M18 | MCP controls the running GUI application / shared state | BROKEN | `main.cpp:147-180` headless `AppController`; `OverlayIpc` proxy only | Architecture inspection + `.agents/mcp.json` launches `nebula mcp` as separate process; overlay-only IPC; docs warn not to run both simultaneously | GUI and MCP have separate recorder/streamer/capture/audio/state; two engines can conflict; MCP cannot control GUI recording directly (H-01) | P2-01 shared engine |
| M19 | MCP recording control end-to-end | VERIFIED | Recording tools, `AppController` | External client starts/pauses/resumes/stops real recording (test-pattern capture), lists/inspects/renames/deletes; phase7 records through MCP | Separate headless process limitation H-01 | P2-01 |
| M20 | MCP streaming control end-to-end | VERIFIED | Streaming tools, `AppController`, `MediaSession` | `stream_integration` passes external client tests with real localhost RTMP publish, reconnect, failures; `mcp` tests validation/connection/settings | Real provider/RTMPS publish untested; prompt consent H-02 | P2-02 |
| M21 | MCP audio inspection/routing | VERIFIED | Audio tools/resources, `AudioEngine` | `audio_routing` diagnostic rerun passed decoded routing; full-suite two flaky meter timeouts (M-04) | Timing flake outside MCP tool logic; data race M-03 | P3-02 |
| M22 | MCP VR status/control | PARTIALLY WORKING | VR tools/resources | `vr_integration` and `mcp` verify status, diagnostics, simulated mirror selection, unsupported direct capture, VR audio settings | Physical runtime/mirror untested; overlay proxy limitations | Live VR test |
| M23 | MCP overlay status/control | PARTIALLY WORKING | Overlay tools/resources, `OverlayIpc` | `mcp` checks status/settings/displays and offline `overlay_unavailable`; `output_integration` uses test overlay IPC for record/stream controls | Real GUI IPC socket path and KWindows not tested together | P4-01 |
| M24 | MCP profile management | VERIFIED | Profile tools, `AppControllerProfiles` | `phase7_integration` standalone passed create/update/duplicate/delete/import/export/activate/default/assign tests | Previous-profile restore flake affects auto switching (M-05) | P3-03 |
| M25 | MCP performance statistics, resources, diagnostics | VERIFIED | Resource/status tools, `AppControllerPerformance::performanceSnapshot`, diagnostics | `mcp`/`phase7` check stats/resources/output benchmark/diagnostics; tests validate fields and real encoder numbers | CPU metric is system-wide (L-08); benchmark race M-06 | P3-04, P5-03 |
| M26 | Freebuff client configuration compatibility | VERIFIED | `packaging/install-mcp-config.sh`, `.agents/mcp.json`, STDIO protocol | `.agents/mcp.json` uses `mcpServers.nebula` with `command`, `args: ["mcp","--permissions","full"]`, env `QT_QPA_PLATFORM=offscreen`; external Python client with same invocation passed | Full-permission default risk M-08; server separate from GUI H-01 | P2-01, P2-04 |
| M27 | MCP action log and client tracking | PARTIALLY WORKING | `McpServer::logAction`, `actionList`, `clientList` | Audit direct `resources/read` in an isolated temp env verified `mcp://actions` (`{actions,file}`; records a call) and `mcp://clients` (`{clients}`); no test reads either URI (resources/list only); redaction verified via M17 tests | File opened before chmod (L-05); no rotation across sessions; client list resets per process | P5-02, P5-04 |
| M28 | HTTP authentication / Origin validation / bind address | NOT APPLICABLE | No HTTP/SSE server exists | STDIO has no network listener | Becomes required if HTTP transport is added | Document; P4-04 includes auth/Origin |
| G01 | Main UI pages and controls wired | PARTIALLY WORKING | `src/qml/*.qml`, `AppController.h` | QML builds, qmllint clean; static check: 230 of 231 `App.*` references resolve; offscreen app runs through tests | One runtime-broken binding in Performance.qml (G04/L-01); visual layout/navigation not reviewed | P5-01, visual QA |
| G02 | Settings separation and persistence across pages | VERIFIED | `AppSettings` objects, `Config` v3, `tst_config` | Config unit tests + restart persistence tests verify recording/streaming/audio/VR/overlay/general separation and save/load | Dead fields `showTrayIcon`/cleanup preference L-04/P4-05 | Cleanup |
| G03 | UI layout, scaling, multi-size usability | UNTESTED | QML layout files | QML lint only; no screenshots or visual review performed per audit rules | Scaling/fractional DPI/multi-monitor unverified | Manual/visual QA |
| G04 | Performance page live recording lag hint | BROKEN | `src/qml/Performance.qml:265`, `AppController.h` | Static audit: `App.recordingEncoderLag` has no matching Q_PROPERTY or method in `AppController`; `PerformanceSnapshot` has the field but no QML exposure | Hint binds to undefined value while recording (QML warning/empty value) (L-01) | Expose property or use existing property |
| G05 | System tray/background mode | NOT IMPLEMENTED | `AppSettings::showTrayIcon` (Config only); `Main.qml:13` save+quit | Source search: no `QSystemTrayIcon`/StatusNotifier code; closing window saves and exits; docs mention tray (L-04) | No background operation after GUI close; setting dead; docs stale | Implement or remove/docs correct (P4-05) |
| G06 | Desktop notifications | NOT IMPLEMENTED | No `org.freedesktop.Notifications` integration | Only in-app `showMessage` toast + MCP `notifications/message` exist | Failures while app is minimized/unfocused can be missed | P4-05 |
| G07 | Clean shutdown during active output | PARTIALLY WORKING | `AppController::~AppController` (`AppController.cpp:340-354`) | Destructor stops recorder, streamer, capture, audio, cleans KWin script; recovery handles crash-kill | Normal GUI close while recording not directly integration-tested; MCP process ends on stdin close and stops its own engine | Add close-during-recording test |
| G08 | Minimized GUI state/availability | UNTESTED | Qt event loop, timers | Not tested with minimized window; MCP headless works independently | Timer/QML behavior while minimized unverified | Manual/minimized test |
| G09 | Application screenshot feature | UNTESTED | `AppController::takeScreenshot` | No automated screenshot test; only config fields and MCP shortcut list | Capture/save path not verified | Add test (P5-04) |
| G10 | System/resource monitoring | VERIFIED | `SystemMonitor`, `Core::cpuUsagePercent`, NVML/nvidia-smi, disk/network stats | `output_integration` test 21 resource fields plausible under live recording+streaming; `phase7_sustained` RSS/CPU/GPU/VRAM measurements | CPU is whole-system from `/proc/stat`, not process CPU (L-08); `pollSmi` blocks up to 900 ms (M-02); AMD/Intel GPU absent | P3-01, P5-03 |
| G11 | AMD/Intel GPU telemetry | NOT IMPLEMENTED | `SystemMonitor` NVML/nvidia-smi only | No vendor path; test environment NVIDIA only | — | P4-02 |
| G12 | Benchmarks (encoder, capture, output, simultaneous localhost) | PARTIALLY WORKING | `AppControllerPerformance::runBenchmark` | `phase7_integration` benchmarks passed in rerun; `phase7_sustained` fresh run passed; earlier audit run failed x264 output benchmark with zero frames | Stats read before `stop()` (M-06), async flush can report 0 frames | P3-04 |
| G13 | Optimization recommendations and apply flow | VERIFIED | `AppControllerPerformance` analysis/optimization, `phase7_unit` | `phase7_unit` passed; `mcp` optimization settings tools; sustained comparisons reported without changing user settings | Recommendations depend on system-wide CPU metric (L-08) | P5-03 |
| G14 | X11 session support | NOT APPLICABLE | Wayland portals/KGlobalAccel/LayerShell design | Not supported by design; no X11-only capture code found | Application targets Wayland/KDE; X11 users may lack capture/overlay/hotkeys | Document clearly |
| G15 | Reference host dependencies and integration baseline | PARTIALLY WORKING | Build deps, optional KF6/LayerShell/kscreen/wivrn/libsecret/secret-tool | CMake found KGlobalAccel/LayerShellQt; `wivrn-server`, `wivrn-dashboard`, `secret-tool`, `kscreen-doctor` installed; NVENC/PipeWire verified by tests | Real portal/overlay/WiVRn interactions unverified (O05, VR15) | P4-01 live validation |
| G16 | Other Linux distros/desktop environments (GNOME, wlroots) | UNTESTED | Portal-based capture, KDE-only shortcuts/overlay | Not tested; docs state KDE is primary | GNOME/wlroots shortcut/overlay behavior unsupported/unverified | Manual matrix testing |
| G17 | Debug and release builds | VERIFIED | `CMakeLists.txt`, `build/`, `build-release/` | Both build commands exit 0; binaries present; install binary `~/.local/bin/nebula` exists | Installed binary hash differs from `build/nebula` because CMake install rewrites RPATH (expected for install flow; not independently re-tested GUI) | Keep build checks |
| G18 | PKGBUILD/makepkg packaging | UNTESTED | `packaging/PKGBUILD`, CMake install | `makepkg` not run (no signing/clean chroot); docs note this | Package build unverified on Arch | Validate on target system |

---

## 4. Recording audit

**What works (verified).** `AppController` drives `CaptureEngine` + `MediaSession`. With the test-pattern source, recordings are real MKV files with H.264/HEVC video and AAC/Opus audio. Tests decode them with ffprobe/ffmpeg and verify dimensions, FPS, codecs, multiple audio tracks, durations, and pause/resume behavior. `output_integration` verifies independent recording and streaming pipelines and error isolation; `phase7_sustained` records 1080p60 for 30 seconds with 0 dropped frames and 0 encoder lag.

- Pause/resume is tested end-to-end (`mcp_client.py:615-619`); pause state is excluded from active duration.
- Crash recovery (`tst_recovery`, CTest `recovery` 4.30 s) uses the per-recording `.nebula.json` journal and `mux_mkv` recovery writer. No user recordings were touched; tests use temporary folders.
- Low disk: `MediaSession` checks free space against `lowSpaceWarning`/64 MB threshold; test 17 forced low disk through `NEBULA_TEST_DISK_FREE_FILE` and verified recording stops with error kind `disk` while streaming continued.
- File handling: list/search/sort/probe/rename/delete and active-recording deletion rejection are tested. `deleteRecordingFile` refuses files outside the current recordings directory and refuses the active file, but see H-03 for the scope weakness.

**Gaps and findings.**

- **Real desktop, window and game capture were not verified.** All automated recordings use `CaptureKind::TestPattern`. `PortalScreencast` implements the ScreenCast portal handshake (CreateSession/SelectSources/Start, restore tokens, PipeWire fd), but the real KDE picker and PipeWire video stream path need a live test. This is the largest unverified area of the core recording promise.
- **File rotation is untested.** `MediaSession::rotateIfNeeded/rotate` implements `_partN.mkv` rotation with journal updates (`MediaSession.cpp:678-727`), and the planner tests the size cap, but no test produces multiple parts or recovers a rotated journal (R23).
- **Benchmark finalization race (M-06).** `runBenchmark()` reads `recorder.stats()` and `streamer->stats()` *before* calling `stop()` (`AppControllerPerformance.cpp:1202-1207`), then computes `averageFps` from `rec.encodedFrames` captured before flush (`:1212`). During this audit, an earlier run of `phase7_sustained` failed its software x264 output benchmark with zero frames ("benchmark produced frames"); the fresh rerun passed. Software encoders with lookahead/queued frames are the most exposed. This is a real correctness bug in the benchmark, not just a test flake.
- **Security guardrail (H-03):** files inside the recordings folder that are not recordings can be deleted via MCP, and the recordings folder itself can be repointed to any writable path by a Controlled tool. See Section 18/19.
- **Untested cleanup preference:** `autoCleanup`/`cleanupKeepDays` are stored, clearly labeled "never deletes anything", and consumed nowhere. This is an intentionally incomplete feature (Section 21), not a regression.

---

## 5. Video and encoder audit

**Verified on the reference NVIDIA host.** `HardwareCaps` detects NVENC H.264, NVENC HEVC, HEVC 10-bit, HEVC 4K120, x264 and x265. `tst_recorder` encodes real files for 1080p60 H.264, 1440p60/4K60/4K120 HEVC, 10-bit HEVC, 720p30 CBR/VBR, and quality presets; ffprobe confirms codecs. `output_integration` verifies 1280x720 HEVC recording beside 640x360 H.264 streaming at different FPS, and `phase7_sustained` verifies a 30-second 1080p60 NVENC run. `BitratePlanner` is unit-tested for bitrate/quality/pixel format/width limits.

**Partially verified.**

- **Color range** is wired into `VideoEncoder` (`m_ctx->color_range`, `sws_scale` range parameters, frame range) but no test checks decoded full-vs-limited output (V07).
- **Cropping** is wired into the encoder and evaluated in VR source assessment tests, but no test encodes a cropped recording and verifies pixel dimensions (V09).
- **Encoder presets** (NVENC p1–p7, x264 presets) are accepted by config/validation and passed into FFmpeg options; no test demonstrates a quality/latency difference (V10).
- **10-bit** encoding passed a 10-bit HEVC NVENC test, but decoded bit depth/chroma metadata is not asserted (V06).
- **Input monitoring** is separate audio, see A15.

**Confirmed mismatch (M-07).** `StreamSupport::streamCodecAvailable()` (`src/stream/StreamSupport.cpp:31-45`) treats `caps.vaapiH264 || caps.vaapiHevc` as hardware availability for streaming validation. But `HardwareCaps::hardwareAvailable()` (`src/encode/HardwareCaps.h:27-30`) returns only NVENC, `VideoEncoder` only opens `h264_nvenc`/`hevc_nvenc`/`libx264`/`libx265`, and `HardwareCaps::summary()` still lists `VA-API H.264/HEVC` as detected encoders. On an AMD/Intel VA-API-only machine, a streaming "hardware" request can pass validation even though the encoder falls back to software/mislabels the actual encoder. The UI/API note says VA-API is probe-only, which contradicts `summary()` and stream validation. Fix in P2-05.

**Not implemented:** AMD AMF, Intel Quick Sync, VA-API encoding, HDR capture/metadata, 4:2:2/4:4:4 chroma, zero-copy GPU/DMA-BUF capture→encode. The app states several of these limits in docs and in `Performance.qml`, but `summary()`/validation still need alignment. GPU telemetry exists only for NVIDIA (NVML, falling back to `nvidia-smi`).

---

## 6. Audio and PipeWire audit

**Independent mixes are real and verified.** `AudioEngine` maintains separate `AudioProfile` snapshots for Recording (bus 0) and Streaming (bus 1), per-source PipeWire capture channels keyed by node and origin, and separate mixer outputs. The diagnostic rerun of `audio_integration.py` (87 PASS lines, "ALL PHASE 3 AUDIO INTEGRATION TESTS PASSED") decoded the resulting recordings and confirmed:

- one desktop track, per-application include/exclude modes, independent recording vs streaming volume/mute/gain, and app-specific decisions;
- the recording mix excludes Discord while the streaming mix includes it, and vice versa, with decoded tones matching;
- a 3-track MKV with per-app tracks, track titles, mute/disable flags, codec/sample-rate/channel checks, and audio/video sync (tests 15/16);
- AAC and Opus codec paths and config validation;
- real microphone selection per mix, independent processing settings, mic disconnect warning/recovery, and output/headset disconnect warning while recording continues (tests 13/14);
- persistence of tracks, names, assignments, microphone and routing across process restart (test 17).

`MicProcessor` implements channel selection, gain, adaptive noise suppression, gate and compressor; unit tests in `tests/tst_audio.cpp:401-480` assert the DSP behavior, and `AudioEngine::mixFrames` calls it separately per mix (`AudioEngine.cpp:988-995`).

**Confirmed issues.**

- **Data race (M-03):** `onNodes()` clears and fills `m_apps`, `m_sinks`, `m_sources` on the main thread without `m_channelsMutex` (`AudioEngine.cpp:695-707`), while the mixer thread reads `m_apps` in `mixFrames()` (`AudioEngine.cpp:958-963`) before acquiring `m_channelsMutex` only later at line 970. `reconcile()`/`mixFrames` also read app lists on the main thread while `onNodes` can mutate them. This is undefined behavior under active PipeWire node churn (app start/stop).
- **Level metering / test flake (M-04):** full CTest failed `audio_routing` at `FAIL timed out waiting for recording silence for Discord; last=False` (`tests/audio_integration.py:500`, 6 s timeout). A standalone diagnostic rerun passed all 87 checks. Bus levels decay in a 100 ms main-thread `QTimer` (`AudioEngine.cpp:160-163, 518-525`); if the main thread stalls (e.g., blocking `pactl` calls), meter values lag and the test's silence threshold is not reached in time. Routing results were correct in decoded files; the flake is real and the main-thread/meter design contributes.
- **Blocking main-thread polling (M-02):** `AudioEngine::refreshNow()` -> `queryDefaults()` runs two synchronous `pactl` calls with `waitForFinished(1200)` each (`AudioEngine.cpp:677-693`), and the main-thread timer calls it every 2.5 s (`AppController.cpp:287-288`). The `pw-cat` input-monitor path also calls `waitForStarted(400)`/`waitForFinished(200)` on the main thread (`AudioEngine.cpp:543-575`). Under a slow/hung `pactl`, this blocks the event loop for up to 2.4 s per refresh.
- **PipeWire daemon restart (A17):** stream errors are surfaced, but the monitor's core error handler only logs (`AudioEngine.cpp:449`); no full reconnect loop for the registry monitor was found. Device/app disconnect within a running PipeWire daemon is handled; a full PipeWire/wireplumber restart is untested and likely requires restarting capture/audio.
- **Untested monitoring (A15):** `micMonitor` playback through `pw-cat` has config tests but no end-to-end audio test.

---

## 7. Streaming audit

**Verified working transports and controls.** Streaming was verified against a real local FFmpeg RTMP listener (`tests/stream_integration.py`, `tests/output_integration.py`). The tests decode the received FLV and confirm real H.264 video and AAC audio, configured resolution/FPS, and advancing frames. `stream_integration` (CTest 23.30 s) covers RTMP destinations, URL validation, provider presets, connection probing without sending the key, start/stop, hardware encoder selection/status, statistics, adaptive bitrate, reconnect/backoff/cancellation, error classification, and failure isolation. RTMPS probe performs a TLS handshake and reports `key_sent: false` (`mcp_client.py:699-707`).

`get_stream_credentials`-class secrets are not exposed: tests inject keys and URLs with embedded secrets into settings/resources/profiles/exports/diagnostics and assert absence. The action log redacts stream keys, server URLs, tokens and passwords (`Control::sanitizeText`, `McpServer::redactArgs`).

**Not verified / limits.**

- **Public YouTube/Twitch broadcasts (S19)** were not attempted per audit rules; only provider presets, URL validation and policy rejection (e.g., HEVC rejected on YouTube/Twitch) were verified.
- **Public RTMPS publishing (S20)** was not verified; only validation and TLS connection probe were. No actual RTMPS muxing/transmit test exists.
- **HEVC streaming to a compatible custom destination (S09)** has code/validation but no actual local publish test found.
- **Forced software streaming (S11)** shares the encoder code and is benchmarked for recording, but no explicit stream test forces x264.
- **Validation mismatch (M-07)** applies to streaming hardware validation on VA-API machines.
- **MCP prompt safety (H-02)** directly affects streaming: the `prepare_streaming` prompt says to call `start_streaming` after checks without asking the user.
- **Separate engine (H-01):** MCP streaming runs in the headless MCP process; GUI and MCP do not share live stream state.

---

## 8. Independent output audit

Verified in `output_integration` (CTest 62.13 s) and `phase7_sustained`:

- Recording and streaming run simultaneously from one shared `CaptureEngine`, each with its own `MediaSession` and encoder.
- Different resolution (e.g., 1280x720 recording vs 640x360 stream), different FPS (30 vs 60), different codecs (HEVC recording vs H.264 streaming), and different bitrate modes (quality HEVC recording vs CBR H.264 streaming) were decoded and verified.
- Encoding and audio mixes are independent; a 3-track/multitrack recording and independent streaming audio were verified.
- `output_integration` test 14 forces a recording encoder failure (bad NVENC option) while streaming stays live; test 15 forces a streaming encoder failure while recording stays live; test 17 forces low disk, stopping recording only; both error histories classify the failure.
- Test 18 (via overlay IPC) verifies separate overlay start/stop controls keep the other output alive, and combined start/stop works.
- Separate statistics and feasibility/resource checks report per-output FPS, bitrate, drop counters and shared capture readings.

**Limits:** mixed hardware+software encoders in one simultaneous session (I04) were not explicitly tested; public network streaming was not tested; benchmark reporting has the M-06 ordering bug. No unwanted shared dependency between the output error paths was found in tests.

---

## 9. VR and WiVRn audit

**Implemented and partially verified.** `VrManager` performs real environment probing: OpenXR loader/manifest paths, active runtime selection (`XR_RUNTIME_JSON`, standard manifest locations), WiVRn D-Bus/service/log/proc inspection, OpenVR `openvrpaths.vrpath` parsing, detection of xrizer, OpenComposite and SteamVR, and `/proc` app scanning. VR sources, capture assessment (source resolution/upscaling/crop), VR audio settings, VR profiles and capture start/stop are exposed through MCP/resources. Tests use `NEBULA_TEST_VR_STATE_FILE` to simulate runtime, headset, game and mirror window state; FFT/VR integration tests pass for state transitions, mirror loss/reappearance, upscaling warnings, unsupported direct/stereo rejection, VR profile handling and VR audio settings.

**What is not verified.** All live hardware behavior on the reference machine remains unverified in this audit: physical Quest 3S/WiVRn session, real headset connect/disconnect, real VR game detection, real WiVRn preview/mirror window capture via KDE portal, real headset/controller audio routing, real VR streaming, xrizer/OpenComposite live runtimes. The code path uses the same tested test-pattern capture and audio/streaming engines, but the product claim "VR capture works" is **PARTIALLY WORKING/UNTESTED in real operation**, not proven by simulated state alone.

**Explicit limitations (not bugs).**

- **Direct OpenXR eye-buffer capture (Mode B) and stereo/separate-eye capture (Mode C) are not implemented.** `eyeBufferSupported` is false and tools reject those modes with clear explanations. Only desktop mirror window/display/test-pattern capture exists. `docs/PHASE6.md` and `docs/MCP.md` state this honestly; `docs/audits/full-application-audit.md` does not claim direct capture works.
- **VR in-headset overlay is not implemented.** The overlay is a desktop KDE Wayland overlay.
- **OpenComposite/xrizer:** detection and reporting only; Nebula never modifies runtime configuration.

---

## 10. Overlay audit

**Implemented:** `OverlayWindow` creates a second `QQuickView` loading `Overlay.qml` (830 lines). On KDE Wayland it uses LayerShellQt with overlay layer, anchors and keyboard-interactivity settings; otherwise it falls back to a frameless always-on-top window. `KWinCaptureRule` writes a KWin script to `/tmp`/runtime path, loads it via `org.kde.KWin /Scripting`, unloads/cleans it on disabled/destructor (tested only by code inspection and destructor path). `GlobalShortcuts` uses KGlobalAccel on KDE for toggle overlay/recording/streaming/screenshot/replay, supports validation, persistence and conflict detection. Overlay display selection uses KScreen primary/display data with Qt fallbacks.

**MCP/IPC:** `OverlayIpcServer` listens on a local socket in the GUI process; MCP overlay tools proxy to the GUI when `desktop_app_running` is true, else return fallback status and `overlay_unavailable` for actions. `output_integration` test 18 drives a fake overlay IPC endpoint (`NEBULA_TEST_OVERLAY_IPC=1`) to verify start/stop recording/streaming independently; `mcp_client.py` verifies status/displays/resources and offline errors. Actual GUI overlay socket end-to-end is not covered by a test.

**UI elements present in QML:** recording/streaming controls, profile selector, quick actions (Recordings opens library page + raises main window; Screenshot calls `takeScreenshot`; Settings opens settings page + raises main window), dim/opacity/scale settings, performance strip, VR status strip, instant replay card saying unavailable, keyboard Escape/hide.

**Not verified / findings.**

- Live LayerShell overlay above a fullscreen KDE game, keyboard focus/input grabbing, multi-monitor/fractional scaling, KWin capture exclusion, global hotkey presses over games and overlay rendering were **not exercised** in this audit (no screenshots or live KDE session). They are UNTESTED/PARTIALLY WORKING in the matrix. `docs/OVERLAY.md` references a tray that does not exist (L-04) and documents KDE-only limits (`GlobalShortcuts` portal not implemented; non-KDE hide-from-capture refused).
- No overlay performance overhead measurement exists (O17).
- `toggle_replay` shortcut/UI card is a placeholder that reports "Instant replay is not implemented yet." (O18).
- Settings.qml labels overlay enable "Keep the window ready in the background" while closing the main window exits the app (no tray) — L-04.

---

## 11. Profile management audit

**Verified.** `phase7_unit` and `phase7_integration` (standalone) cover:

- five built-in profiles, creation, editing/rename/category/note, update-from-current, duplicate, delete (built-in deletion rejected), default profile, categories and `last_used_at`;
- unified types recording, streaming, VR and combined; combined without a VR block does not enable VR; recording/streaming/VR profiles apply only their intended settings;
- import/export: portable `nebula-profile` object, overwrite/confirmation, traversal and unsafe legacy profile rejection (e.g., `recordings_dir` `/etc/nebula` rejected), stream keys and URLs stripped/ignored, embedded URL secrets absent from profile JSON, exports, compatibility snapshots and saved settings;
- credentials preservation: switching to/from streaming profiles keeps the live stream key and destination reference; switching away does not erase credentials;
- active-output protection: re-applying active profile leaves recording undisturbed; incompatible switch while recording returns an explanatory conflict without interrupting recording; streaming-only profile switch while recording applies streaming settings safely;
- game assignment: simulated running game detected; automatic switch is deferred while recording is active; deferred game profile applies after recording stops; running `/proc`/state-file detection is implemented.

**Failure observed (M-05).** In the full CTest run, `phase7_integration` failed after 16.10 s at `tests/phase7_integration.py:336-337`: `FAIL timed out waiting for previous profile restore after game closes; last=False` (10 s timeout). A standalone rerun passed all 205 checks (`ALL PHASE 7 INTEGRATION TESTS PASSED`). The game close -> previous profile restore sequence is timing-sensitive under full-suite load; root cause is suspected in the interaction between pending automatic restore and recorder/profile state updates. Automatic restore reliability is therefore PARTIALLY WORKING until P3-03 fixes it deterministically.

---

## 12. Complete MCP audit

Full per-tool inventory (name, description, permission/annotations, input schema, handler/registration line, extracted output structure, validation evidence, internal functions called, error codes, test references; 205 entries / 202 unique names), all 56 resources, and all 5 prompts are in [mcp-inventory.md](mcp-inventory.md). Raw discovery responses are in [mcp-catalog.json](mcp-catalog.json). This section summarizes architecture, protocol, security, and the audit result.

### 12.1 Server, transport and lifecycle

- **Transport:** STDIO only via `QSocketNotifier` on `STDIN_FILENO`; JSON-RPC messages are newline-delimited (`McpServer::readStdin`, `processLine`). One client connection per process. EOF on stdin calls `stop()` and quits (`src/mcp/McpServer.cpp:114-134`). No HTTP/SSE server exists; therefore no HTTP bind, Origin validation, or HTTP authentication is implemented. This is appropriate for a local STDIO server but means remote/Bridge HTTP clients cannot connect.
- **Initialization:** supports protocol `2025-11-25` with fallback versions including `2025-06-18`; registers tools/resources/prompts/completion/logging capabilities (`capabilities` map; `listChanged: false` for tools/resources/prompts). External client handshake succeeds. Notifications (`notifications/initialized`, `notifications/cancelled`) are handled.
- **Server lifecycle:** `nebula mcp` creates a **new** `AppController` in headless mode, then `Control`, then `McpServer` (`src/main.cpp:147-180`). The GUI creates its own `AppController` (`src/main.cpp:185+`). Both read/write the same settings files, recordings directory and PipeWire devices, but they are separate engines. Overlay tools try `OverlayIpc` when the GUI is running; all other tools operate on the MCP process's own state. This is **H-01** and the single largest MCP architectural gap.
- **State synchronization:** within one MCP process, `Control` calls `AppController` directly, so tools/resources share live state. `Control::changed` schedules notifications; all subscribed URIs receive `notifications/resources/updated` after any change (`McpServer.cpp:63-75`). `mcp://actions`/`mcp://clients` are read through `handleResourceRead`, and application messages emit `notifications/message` with sanitized text and level filtering.
- **Error handling:** tool failures return `isError: true` with `structuredContent.error = {code, message}` and a text summary; unknown tools/methods/resources return JSON-RPC errors (`-32601`, `-32602`, `-32002`). Tests assert codes such as `permission_denied`, `confirmation_required`, `invalid_argument`, `conflict`, `not_found`, `not_writable`, `unavailable`, `overlay_unavailable`. Parse errors return `-32700`.
- **Auth/permissions:** no network auth (STDIO). Permission modes `read-only`, `controlled` (default flag), `full`; `--trusted` skips confirmation. `Control::invoke` enforces minimum permission and `needsConfirmation()` for tools flagged destructive. `packaging/install-mcp-config.sh` installs the Freebuff config with `--permissions full` (no `--trusted`). Read-only mode was tested to refuse changes; full mode allows changes; destructive tools require `confirm=true` unless trusted. Weaknesses: `confirm` is self-asserted by the caller (M-08); `delete_recording` can reach non-recording files after repointing the folder (H-03).

### 12.2 Tools

- **Counts:** 205 tool entries in `tools/list`, but only **202 unique names**: 105 ReadOnly, 95 Controlled, 5 Full entries. `set_stream_audio_source`, `set_stream_audio_volume` and `set_stream_audio_exclusions` are each registered twice (`ControlTools.cpp:419-437` and `:508-526`) with slightly different descriptions/schema text in the source and volume pairs while the exclusions pair is identical; both entries of each pair share one handler branch (confirmed issue M-09). All input schemas generated by `ControlTools` are `type: object` with `additionalProperties: false` and per-property types/enums/descriptions/required lists. Output schemas: **0/205 entries**.
- **Placeholder/no-op check:** all 205 entries resolve to handlers (the 3 duplicate pairs share one handler each); no tool returns a hard-coded fake success. Several tools are store/metadata tools rather than engine operations (e.g., scenes/sources, video presets, scene enable flags), but `set_active_scene` does feed `setSourceSettings()` and was verified to switch capture to a test-pattern source and record it (`tests/mcp_client.py:585-590`). `add_source`/`remove_source`/`update_source`/`set_source_enabled` store scene records in the Control store; `list_sources`/`list_scenes` combine store scenes with the active scene name. That is real persisted behavior, though the GUI has no scene editor.
- **Coverage:** inventory cross-reference (205 entries; 202 unique names) found 194 entries referenced/invoked beyond discovery and 10 only listed/name-checked (`get_stream_encoder_capabilities`, `list_sources`, `remove_source`, `update_source`, `set_source_enabled`, `remove_profile_assignment`, `hide_overlay`, `set_global_shortcut`, `reset_global_shortcut`, `set_overlay_monitor`); `get_mcp_status` has no literal test reference. Handlers exist for all. This is a test coverage gap (L-07/P5-04), not missing implementation.
- **Input validation:** each handler parses and validates its own arguments; the server does not run a generic JSON Schema validator before dispatch. Constraint checks (ranges, enums, required args, cross-field consistency) are unevenly centralized and some tools return generic `invalid_argument`. Outputs are structured `structuredContent` plus JSON text, but without declared output schemas clients cannot rely on schema validation.
- **Duplicate tool names (M-09):** `tools/list` returns three names twice; deduplication and a unique-name list test are in P2-03. The inventory retains all 205 entries and shows both registration lines for each duplicate.
- **End-to-end coverage verified:** connect/discover, status/settings read/write, recording control (start/pause/resume/stop, actual file), streaming control (real localhost RTMP publish, validation, connection failure), audio devices/routing (diagnostic rerun), VR simulated control, overlay status/fallback and fake-IPC controls, profile CRUD/import/export/switch, performance stats/benchmarks/diagnostics, read-only enforcement, trusted mode, redaction, resource notifications, prompts retrieval.

### 12.3 Resources (56)

All 56 resources are JSON (`application/json`), generated from live state via `Control::readResource`. Categories include `recorder://*`, `video://*`, `audio://*`, `streaming://*`, `output://*`, `vr://*`, `wivrn://*`, `overlay://*`, `mcp://*`. Tests read representative sets across these categories and compare tool vs resource status (`mcp_client.py:263-375`, `499-501`, `578-583`, `audio_integration.py:893`, `vr_integration.py`); **no test reads `mcp://status`, `mcp://clients` or `mcp://actions` directly** (those URIs are only listed/served; `get_mcp_status` reads `mcp://status` internally). To close that gap, this audit used the external client with isolated temp XDG dirs and called `resources/read` on all three: `mcp://status` returned keys `{client, client_version, permissions, resources, tools, trusted}`; `mcp://clients` returned `{clients}` (1 connected client); `mcp://actions` returned `{actions, file}` (1 recorded action after `get_app_status`, all fields redacted as applicable); unknown `mcp://bogus` returned `-32002`. `mcp://clients` and `mcp://actions` are served by `McpServer` directly and `mcp://clients` resets per process. Resource reads work in the headless MCP process regardless of GUI window state (the GUI and MCP processes are independent, H-01). Subscription behavior is functional but over-broad and accepts nonexistent URIs (L-02). Some resources redact secrets/tokens/URLs; tests assert no key leaks.

### 12.4 Prompts (5)

`optimize_recording`, `prepare_vr_recording`, `prepare_streaming`, `diagnose_audio`, `performance_check` (`Control.cpp:2531-2630`). They are grounded in real Nebula tool names and workflows, not generic essays. However:

- All declare `arguments: []` (`Control.cpp:2538`) while `prepare_vr_recording` reads `args.value("fps")` (`:2587`) and completion advertises `fps`/`profile`; clients cannot discover the argument (L-03).
- `prepare_streaming` tells the agent: "If everything is ready, call start_streaming, then poll get_stream_status until it is live" (`Control.cpp:2597-2598`) without asking user consent — **H-02**; rename intent vs behavior mismatch.
- `optimize_recording` says "You are controlling the running Nebula recorder through MCP" (`Control.cpp:2559-2560`), which is not true for a separate headless engine (H-01).
- `diagnose_audio`/`prepare_vr_recording`/`performance_check` provide useful ordered steps referencing actual tools and safety cautions (e.g., ask before changing while recording, never claim headset connected if not, direct capture unsupported).

### 12.5 End-to-end and Freebuff compatibility

The configured `.agents/mcp.json` entry uses the standard Freebuff/Claude-style `mcpServers` map:

```json
"nebula": {
  "command": "~/.local/bin/nebula",
  "args": ["mcp", "--permissions", "full"],
  "env": {"QT_QPA_PLATFORM": "offscreen"}
}
```

The binary exists and is executable. The external Python MCP client (`tests/mcp_client.py`) launches `build/nebula` with the same `["mcp", "--permissions", "full"]` arguments and offscreen environment and passes initialization, discovery, tool calls, resources, prompts, notifications, permission checks and trusted-mode checks. `packaging/install-mcp-config.sh` writes that format atomically with 0600 permissions and backs up an existing config. No public streaming or destructive user-data operation was performed during MCP audits; all destructive tests used temporary files/directories.

---

## 13. Linux compatibility audit

### Reference environment checks (verified)

- **OS/kernel:** CachyOS/Arch rolling, kernel 7.3.6-1-cachyos-bore; app builds and runs offscreen/STDIO and integrates with real PipeWire, NVML/NVENC, FFmpeg and Qt.
- **KDE Plasma Wayland:** `XDG_SESSION_TYPE=wayland`, `XDG_CURRENT_DESKTOP=KDE`; CMake found `KF6GlobalAccel` and `LayerShellQt`, so the KDE-specific shortcut and layer-shell code is compiled in. KWin/Qt/KGlobalAccel/LayerShell runtime behavior was **not** exercised live in a visible session.
- **NVIDIA RTX 3060 12 GB driver 620.73.04:** NVENC H.264/HEVC, 10-bit HEVC, 4K120 HEVC and NVML telemetry verified. NVENC session limits are not detectable, as documented.
- **PipeWire 1.6.12:** real monitor and stream capture verified with virtual nodes created via `pw-cli`/PipeWire in the test harness. Hardware audio devices, Bluetooth, suspended devices and PipeWire daemon restart were not exercised.
- **WiVRn/OpenXR:** `wivrn-server`, `wivrn-dashboard`, `secret-tool`, `kscreen-doctor` present; detection/probe code runs, simulated transitions pass. No physical Quest 3S, WiVRn session or VR game was tested.
- **Screen capture portal:** `org.freedesktop.portal.Desktop` interface is used; real KDE screen sharing picker was not opened. `get_dependency_status` checks portal registration and KDE/Wayland presence; `curl`/D-Bus portal selection flow is untested in this audit.
- **Global shortcuts:** KGlobalAccel code compiled and available; live key registration/presses over fullscreen games untested. No desktop-portal `GlobalShortcuts` backend is implemented; non-KDE desktops (GNOME/wlroots) have no working global shortcut backend and no overlay capture hiding. `docs/OVERLAY.md`/`docs/DEPENDENCIES.md` document this.
- **Layer-shell:** LayerShellQt found and compiled; live fullscreen overlay untested.
- **Desktop notifications:** no freedesktop notification integration (G06).
- **Application permissions:** no root runs required; Stream keys optionally use Secret Service via `secret-tool`; keyring tests are conditional (not fully exercised if secret service locked/unavailable). No setuid or privileged helper. Optional KDE tools are invoked by path (`kscreen-doctor`, `nvidia-smi`, `pactl`, `pw-cat`, `pw-cli`?) with presence checks; absence leads to fallbacks.
- **Installation/dependencies:** CMake debug and release builds pass; `qt6-base`, `qt6-declarative`, `qt6-svg`, `ffmpeg`, `pipewire`, `xdg-desktop-portal` runtime dependencies and optional KDE/libsecret/NVML deps are as documented. `packaging/PKGBUILD` was not built via `makepkg`; CMake install script and desktop entry exist.

### Portability findings

- **X11-only functionality:** none found in code. The application intentionally targets Wayland (portals, KGlobalAccel, LayerShell). X11 sessions are not supported and not verified.
- **Non-KDE desktops:** screen capture via XDG portal may work if a portal backend is installed, but overlay hiding (KWin script), KGlobalAccel shortcuts and LayerShell require KDE Wayland in this implementation. Other desktops are UNTESTED and documented as limited; `get_dependency_status` notes KDE integration.
- **Blocking external commands:** `pactl`, `nvidia-smi`, `kscreen-doctor`, `secret-tool`, `pw-cat`, `pw-cli` are invoked synchronously in several paths. Timeout handling exists, but main-thread waits can stall the UI (M-02).
- **Telemetry portability:** NVML/`nvidia-smi` only; AMD/Intel GPU stats unavailable. Encoder path NVENC/CPU only.
- **Reference-install caveat:** `~/.local/bin/nebula` exists; its hash differs from `build/nebula` because `cmake --install` rewrites RPATH on copy. The installed binary was not separately re-exercised; tests used the build binary and the external MCP test binary from CTest. MCP config points at the installed path, so a rebuild requires reinstall to refresh it.

---

## 14. Architecture audit

**Core design found.** `AppController` is the application facade (settings, recording/streaming state machines, capture, audio, VR, profiles, overlay, performance, MCP/Control bridge). `Control` and `ControlTools` implement MCP tool/resource/prompt dispatch and validation on top of the same `AppController` API. `MediaSession` is a reusable encode/mux engine used by both recording and streaming. `AudioEngine` owns the PipeWire monitor, capture channels and two independent mixers. `CaptureEngine` owns one shared capture source for both outputs. `OverlayWindow`/`GlobalShortcuts`/`KWinCaptureRule`/`OverlayIpc` own the GUI overlay. QML pages use `AppController` Q_PROPERTYs/invokables via `App.*` context property.

**Strengths.** Single implementation of recording/streaming engines; audio mixers are genuinely separate; no circular dependency between `MediaSession` and UI; MCP tests exercise the same controller code as GUI actions; config validation and backup are centralized; destructor cleanly stops outputs and removes KWin script; no external service/database is required.

**Problems observed.**

1. **Dual-process application core (H-01).** `main.cpp` instantiates a fresh `AppController` for every process: GUI or headless MCP. There is no single-instance lock, engine socket, or IPC for recording/streaming/settings/audio; only overlay actions proxy to the GUI via `OverlayIpc`. Consequences: GUI opened while MCP records does not show the recording; both engines can independently open capture/audio, write setting files, and create recordings; MCP overlay status reports `desktop_app_running` and only overlay calls cross the boundary. Documentation warns users not to run both at once, which is a workaround, not a shared core.
2. **MCP monolith.** `src/control/ControlTools.cpp` is ~4,665 lines with ~205 tool entries (202 unique names), schema builders, argument parsing and validation in one function/file. This is maintainability debt and contributes to uneven schema validation (M-01); it does not by itself break behavior.
3. **Threading/data race (M-03).** `AudioEngine::m_apps`/node lists are mutated by `onNodes` on the main thread while `mixFrames` reads them on the audio mixer thread without a common lock. `AudioBus` level decay runs on a main-thread timer while push/read happen on audio threads (`AudioBus` itself uses internal mutex for ring, atomic level; decay is timing-sensitive).
4. **Blocking and polling on main thread (M-02).** Audio refresh timer 2.5 s -> synchronous `pactl` ×2(max 2.4 s); game/application scan timer 2.5 s walks `/proc`; SystemMonitor `pollSmi` runs `nvidia-smi` with 900 ms wait; VrManager probes use synchronous waits; pw-cat monitor uses waitForStarted/Finished. Under heavy load/tool hangs this causes UI stalls and timer jitter and plausibly contributes to M-04/M-05.
5. **Performance metric semantics (L-08).** `cpuUsagePercent()` reads system-wide `/proc/stat`, but `docs/PHASE7.md:410` describes it as "whole-process sample". Benchmarks/feasibility recommendations based on `cpu_percent` can be affected by unrelated system load (the audit idle baseline was 46.0% system CPU).
6. **Lifecycle/shutdown.** `~AppController` stops recorder/streamer/capture/audio and cleans KWin script (`AppController.cpp:340-354`); closing the GUI triggers save and process exit because there is no tray/background mode. This is safe for clean close, but the UI text and docs about "background" are misleading (L-04), and mid-recording GUI close is not directly tested.
7. **Duplicated/stale settings:** `showTrayIcon` and `autoCleanup/cleanupKeepDays` are persisted but not consumed as runtime behavior (tray nonexistent; cleanup preference intentionally inert and labeled). No dead code removal was done in this audit.
8. **Extensibility:** recording/streaming reuse `MediaSession`; profiles already abstract unified settings; MCP is generated around `Control`. A shared engine service/IPC layer (P2-01) is the main architectural prerequisite for true GUI+MCP coexistence and future multi-client/HTTP work.

---

## 15. Performance measurements

All measurements are from fresh audit runs on 2026-12-15 on the reference machine. Conditions: CachyOS/KDE Wayland session, test-pattern 1920x1080 capture/encode, NVENC H.264 unless noted, temporary localhost benchmark/recording directories, no game running. The machine was also running audit/test processes; therefore **CPU and GPU percentages are whole-system metrics**, not isolated per-process measurements, and are only comparable within this run.

### Sustained recording (`phase7_sustained`, standalone rerun)

- Test duration: 30 s recording at 1920x1080 @ 60 FPS, H.264 NVENC (`h264_nvenc`), quality mode, test pattern, temporary file.
- Video: `rec_fps` 59.0–59.4, dropped frames 0, encoder lag 0; early/late FPS 59.2/59.2 (no degradation); 1080p60 bitrate on static test pattern 613–683 kbit/s (content-dependent; not representative of game bitrate).
- Memory (process RSS): start recording 543.4 MB (peak 544.3 MB), end 544.3 MB (**+0.9–1.0 MB growth over 30 s**); after stop 210.4 MB; repeated start/stop cycles 210.4 → 216.5 MB. Initial idle headless MCP process RSS was 166.2 MB. The 543 MB recording RSS includes test-pattern/FFmpeg/encode buffers plus initial pipeline allocations; post-stop RSS settles around 210 MB.
- CPU: system-wide samples 30.4–53.8% (average 39.7%); GPU overall utilization 16–40% (average 32.2%); system memory ~64.5–65.5%. Wooden test-pattern content limits GPU encoder load, so GPU encoder utilization is not a worst-case game load.
- Resource verdict: bounded memory, no FPS degradation, no drops/lag over 30 s. No evidence of a leak in this run; longer soak (>minutes) and real game/portal frames remain unmeasured.

### Encoder benchmark comparison (`phase7_sustained`, 1 s output benchmarks, 1080p60)

| Configuration | Encoder | Average FPS | Dropped | System CPU % | GPU % | GPU enc % | VRAM MB | File bytes |
|---|---|---|---|---|---|---|---|---|
| Software 1080p60 | `libx264` | 41.75 | 15 | 86.8 | 11 | 0 | 1927 | 126,061 |
| Hardware 1080p60 | `h264_nvenc` | 59.85 | 0 | 42.1 | 22 | 0 | 1927 | 1,300,304 |
| Hardware 1080p30 | `h264_nvenc` | 30.48 | 0 | 37.4 | 10 | 16 | 1916 | 525,298 |

The 1-second NVENC benchmark reports `gpu_encoder_percent=0` while sustained sampling saw GPU 16–40%; short-window NVML encoder sampling is noisy, so encoder utilization numbers should be treated as approximate. Software x264 used substantially more system CPU for lower FPS and dropped frames on this host.

### Other performance observations

- **Idle GUI/overlay/VR performance was not measured.** The idle headless baseline (166.2 MB RSS, 46.0% system CPU, 15% GPU, memory 64.2%) reflects an initialized offscreen MCP process during a busy audit session; system CPU/GPU are not Nebula-attributable.
- **Simultaneous recording + streaming:** the localhost simultaneous benchmark lives in `tests/phase7_integration.py:509-524` (not `phase7_sustained`, which runs single-output benchmarks only); it asserts `ok`, `average_fps > 5` and FLV output > 1000 bytes for a 1.5 s 640x360@30 run but does not print the report values. A fresh audit invocation of `run_simultaneous_benchmark` on 2026-12-15 (test-pattern 640x360 @ 30 FPS, H.264 `h264_nvenc`, recording CBR 2000 kbit/s + streaming CBR 1500 kbit/s to a temporary localhost RTMP listener; no public stream) returned: duration 1.565 s, average 35.14 FPS (minimum 29.56), 0 dropped frames, 0 encoder lag, system CPU 27.3%, GPU 28%, GPU encoder 8%, VRAM 1805 MB, recording 2003 kbit/s, file 375,539 bytes; the local listener received 334,775 FLV bytes; wall time 3.55 s. This is a short 360p30 test pattern run, not a 1080p60 game/VR load; no separate long simultaneous resource trace or overlay/VR overhead measurement was produced in this audit. Tests confirm both outputs stay live and error isolation works; full-suite `output_integration` passed in 62.13 s.
- **Disk/audio/network overhead:** resource API reports real disk free/write and network/bitrate stats (`output_integration` test 21 verified plausible values and live capture readings); no isolated disk-write throughput or audio DSP CPU benchmark was performed.
- **Polling/blocking overhead:** recurring main-thread synchronous `pactl` (2×1.2 s timeout every 2.5 s), `nvidia-smi` fallback (900 ms timeout), `/proc` scans every 2.5 s, and `pw-cat` waits are documented in M-02/P3-01; their worst-case stalls can affect timers, meters, overlay responsiveness and benchmark timing.
- **Performance data correctness:** CPU metric is system-wide (L-08); benchmark stats are read before `stop()` (M-06), so short-window `file_size_bytes`/`average_fps` can under-report encoded frames.

---

## 16. Reliability audit

| Failure scenario | What happens / evidence | Status |
|---|---|---|
| Recording encoder initialization failure | Validated by `output_integration` test 14 with bad NVENC option: recording stops with encoder error/history; streaming continues live. | Verified (isolated failure) |
| Streaming encoder initialization failure | Test 15: streaming stops with encoder error and does not reconnect; recording continues. | Verified |
| Streaming server unreachable / disconnect | `stream_integration`: connection errors classified; auto-reconnect/backoff/cancel tested; `mcp` confirms no-server start reports error. | Verified (localhost; public untested) |
| Low disk during simultaneous outputs | Test 17 forced low disk: recording stops with `disk` error, streaming continues; error history distinguishes outputs. | Verified (override hook) |
| Microphone disconnection | Diagnostic test 13: warning mentions disconnected mic; recording continues; selecting another mic clears warning. | Verified (virtual PipeWire mic) |
| Output audio device disconnect | Diagnostic test 14: warning raised; recording continues. | Verified (virtual device) |
| Capture source disappearing | Capture/VR mirror loss tests in `vr_integration` use simulated state: mirror reported unavailable, refresh/reappearance handled; real portal/window loss untested. | Partially verified |
| VR headset disconnect / session end / WiVRn shutdown | Simulated through `NEBULA_TEST_VR_STATE_FILE` in `vr_integration` passed (state transitions/output handling); physical session untested. | Partially verified (simulated) |
| PipeWire daemon restart | Monitor core error is logged; stream errors propagate; no full monitor reconnect loop found; not tested. | Suspected gap / untested (A17/P3-05) |
| Invalid encoder configuration | `tst_config`, `tst_planner`, stream/output validation reject invalid values with explanations. | Verified |
| GUI close during recording | `~AppController` stops recorder/streamer/capture/audio and cleans KWin script; crash recovery test covers kill; normal GUI close while recording not directly tested. | Partially verified |
| MCP client disconnect | EOF on stdin stops MCP server/process; `mcp` client close works. Separate GUI process unaffected. | Verified |
| Two engines/GUI+MCP simultaneously | Not prevented; both can start capture/recording and write settings; docs warn not to do this. | Confirmed architecture issue H-01 |
| Application crash/recovery | `recovery` CTest passed: crash writer leaves recoverable journal, recovery produces valid file. | Verified |
| Error reporting to user | In-app toast and MCP notifications exist; no desktop notifications/tray, so failures can be missed when the GUI is minimized/unfocused. | Gap (G06) |
| Profile auto-restore after game closes | Full CTest timed out (10 s) under load; standalone passed. | Intermittent (M-05/P3-03) |

---

## 17. Testing results

### 17.1 Commands and raw results

1. **Debug build:** `cmake --build build -j6` → exit 0, "no work to do"; binary 137.9 MB.
2. **Release build:** `cmake --build build-release -j6` → exit 0, binary 14.7 MB.
3. **QML lint:** `cd src/qml && qmllint -I . *.qml` → exit 0, zero output.
4. **Full CTest:** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -j1` → **14/16 passed, 255.06 s**, exit 8.
   - Passed: `planner` 0.17 s, `config` 0.16 s, `audio` 0.14 s, `output` 0.14 s, `vr` 0.73 s, `phase7_unit` 0.15 s, `recovery` 4.30 s, `stream` 0.44 s, `recorder` 27.24 s, `mcp` 12.51 s, `stream_integration` 23.30 s, `output_integration` 62.13 s, `vr_integration` 44.22 s, `phase7_sustained` 44.08 s.
   - Failed: `audio_routing` 19.15 s — `FAIL timed out waiting for recording silence for Discord; last=False` (tests/audio_integration.py:500, 6 s timeout); `phase7_integration` 16.10 s — `FAIL timed out waiting for previous profile restore after game closes; last=False` (tests/phase7_integration.py:336-337, 10 s timeout).
5. **Focused reruns:**
   - `phase7_integration` standalone → exit 0, 205 PASS lines, `ALL PHASE 7 INTEGRATION TESTS PASSED`.
   - `audio_integration.py` diagnostic run → `ALL PHASE 3 AUDIO INTEGRATION TESTS PASSED` (87 PASS lines), including decoded recordings/multitrack/mic/output disconnect tests.
   - `phase7_sustained` standalone and in full suite → exit 0, 44.08 s, sustained 30 s NVENC, benchmarks produced frames.
6. **MCP discovery and catalog:** saved `docs/audits/mcp-catalog.json` and full `docs/audits/mcp-inventory.md`: 205 tool entries / 202 unique names (3 duplicate names, M-09), 56 resources, 5 prompts, 0/205 outputSchema, 194 entries referenced/invoked beyond discovery, 10 listed-only, no missing handlers. Direct isolated-env reads of `mcp://status`, `mcp://clients` and `mcp://actions` returned valid JSON with the expected top-level keys; unknown `mcp://bogus` returned `-32002`.
7. **Static QML audit:** 231 `App.*` references checked against `AppController.h`; 230 resolve; `App.recordingEncoderLag` at `src/qml/Performance.qml:265` is undefined (no Q_PROPERTY/method; only a C++ `PerformanceSnapshot` field). `qmllint` does not catch untyped context-property names.
8. **Environment/dependency checks:** CMake optional components (KGlobalAccel, LayerShellQt), installed executables (`wivrn-server`, `wivrn-dashboard`, `secret-tool`, `kscreen-doctor`), GPU/PipeWire/FFmpeg/Qt versions, and binaries were verified as recorded in Section 13.

### 17.2 Test quality and coverage assessment

- **Real integration tests dominate the verification value.** Python tests launch the actual binary in MCP mode, create real PipeWire virtual nodes and virtual apps, record real MKV/FLV files, decode them to verify audio routing and encoded video/audio, run a localhost RTMP server, inject real encoder failures, and verify recovery. These are meaningful integration tests, not trivial pass-throughs.
- **Mocks/test aids used appropriately, but scope is limited:** video capture is test pattern except a few code-path checks; portal picker, game window, KDE overlay visuals/KWin script, real global hotkeys, physical VR/headset, public providers, and hardware audio devices are not covered. `output_integration` overlay start/stop controls use a fake IPC server (`NEBULA_TEST_OVERLAY_IPC=1`), not the real GUI overlay.
- **Timing-sensitive tests:** `audio_routing` relies on live metering thresholds and 6 s timeouts; `phase7_integration` uses polling/timeouts for pending restore; full-suite load exposes flakes. Both passed standalone, so they are intermittent, but a green test suite is not currently reproducible (14/16 in this run). These tests should be made event/time independent rather than loosened blindly.
- **MCP test coverage:** strongly checks security redaction and many tools, but 10 tools are only listed and `get_mcp_status` has no literal test ref; no Schema-validation tests; no HTTP tests (not implemented); no cross-process GUI+MCP state test.
- **No coverage measurement tool was configured/run;** coverage percentages are unknown. Static counts: 619 Python `check(...)` call sites (620 regex matches including the helper definition) and ~739 Qt assertion macro occurrences across 16 tests. Some listed-only checks are shallow name-existence assertions (e.g., `REQUIRED_TOOLS` sets) and do not verify behavior for those tools.
- **Passing tests can mask defects:** `phase7_sustained` passed on rerun despite the benchmark pre-stop stat race (M-06), because encoders sometimes flush enough quickly; `audio_routing` passes when the main thread is not stalled. `vr_integration` passes using simulated state, which proves logic but not live VR capture. `mcp` test `add_source`/`set_active_scene` verifies one real source switch, but many scene CRUD tools are listed-only.
- **Documentation vs results:** `docs/PHASE7.md:465-470` claims 16/16 tests passed in 279.6 s; this audit's fresh full run was 14/16 due to intermittent failures, and the sustained x264 benchmark had one earlier zero-frame failure. That claim is stale/overstated for current runs (L-08).

### 17.3 UI page-by-page and settings-section audit (static only; visual review not performed)

**No page was visually opened, clicked through, screenshotted, or tested at different window sizes/scaling factors in this audit.** The GUI was not launched for visual review in the headless environment; this limitation is not a rule prohibition. Static checks performed: `qmllint` on all 32 QML files (clean), resolution of 231 `App.*` references against `AppController.h` (230 resolve; `App.recordingEncoderLag` at `Performance.qml:265` does not — L-01), source review of page/settings QML, and grep for UI primitives. **All visual layout, clipping, scaling/fractional-scale, hover/focus/keyboard, animation, tooltip and loading-state items below are UNTESTED at runtime.**

| Page / QML file | Static content and wiring found in source | Static observations / confirmed issues | Visual, layout and interaction |
|---|---|---|---|
| Home (`Home.qml`, sidebar index 0) | Live session/preview area, recent recordings, Recording, Streaming and System summary cards; buttons call `App` actions; recovery banner when `App.recoveryCount > 0`. | Preview/empty-state branches exist; no `ToolTip` or `BusyIndicator` in QML; visual fit unknown. | UNTESTED |
| Streaming (`Streaming.qml`, sidebar index 1) | Separate live control, destinations (copy states keys never shown/sent to MCP), stream video, independent stream audio mixer, stream preview, streaming presets, live status, reconnection/options, recent errors. | Recording vs streaming separation is explicit in labels; preview/error states and disabled logic not visually verified; no tooltip/loading indicator primitives. | UNTESTED |
| Audio (`Audio.qml`, sidebar index 2) | Recording/streaming section switch (`page.section === 2` for streaming); devices, input/output, mic processing, desktop audio, application bus/routing/audio, audio quality, audio tracks; copy states separate mixes. | Dense multi-section page; engine routing is verified via tests, UI click wiring only static; no tooltip/loading indicator primitives. | UNTESTED |
| Recording (`Video.qml`, sidebar index 3, titled Recording) | Recording-only resolution/FPS, encoding, rate control, recording presets, colour/timing, size estimator, summary, hardware limits; subtitle says streaming has its own page. | On AMD/Intel hardware-limits/capability text can overstate VA-API usability (M-07); no tooltip/loading indicator primitives. | UNTESTED |
| Shared Sources (`Sources.qml`, sidebar index 4) | Shared-capture banner, capture cards (Entire desktop, Application window, VR mirror, Test pattern), custom PipeWire video node field, current capture, how-capture-works guidance. | Portal picker/window/VR-mirror real capture is not exercised by tests; copy about highest requested size/FPS matches architecture; no tooltip/loading indicator primitives. | UNTESTED |
| VR (`Vr.qml`, sidebar index 5) | VR status, capture source, VR video settings, VR audio, VR profiles, VR performance, Direct headset capture card, diagnostics, WiVRn details. | Only simulated VR state tests exist; live headset/mirror/audio states unverified; direct OpenXR eye-buffer capture is not implemented (Section 9/21); visual layout untested. | UNTESTED |
| Performance (`Performance.qml`, sidebar index 6) | Separate recording/streaming output status, resource usage, encoder information, recommendations/optimization, benchmarks. | **Confirmed static binding defect:** `src/qml/Performance.qml:265` reads undefined `App.recordingEncoderLag` (L-01), which logs a QML binding error/blank lag hint while recording. | UNTESTED |
| Profiles (`Profiles.qml`, sidebar index 7) | Unified profile list/editor, built-in/user profiles, create/edit/duplicate/delete, import/export, per-game assignments and automatic-switch controls. | CLI/profile flows are verified by phase7 tests; automatic restore can time out under load (M-05); UI dialogs/persistence interactions not visually verified. | UNTESTED |
| Recordings (`Library.qml`, sidebar index 8) | Title/subtitle use `App.recordingsDir`; open folder/refresh/recovery repair, search/sort, storage summary, item cards and delete confirmation wired to `App`. | No built-in playback/trim editor found (Section 21); MCP delete-scope issue H-03 is not a GUI control finding; thumbnail/list rendering and empty/error states untested. | UNTESTED |
| Settings (`Settings.qml`, sidebar index 9) | Sections titled Output, Overlay & Hotkeys (hotkey fields with inline error text via `App.setOverlayShortcut`/`resetOverlayShortcut`, overlay enable/display controls), Hardware, Performance, About, Log. | Misleading “Keep the window ready in the background” wording and dead tray setting (L-04); auto-cleanup preference exists without cleanup action (Section 21); no tooltip/loading indicator primitives. | UNTESTED |
| Overlay window (`Overlay.qml`; loaded by `OverlayWindow.cpp:56`, not a sidebar page) | Separate overlay surface with opacity/dim handling, Escape hide, status cards and quick actions (recording/streaming/screenshot controls, Instant Replay placeholder). | Instant Replay card says “The replay buffer is not implemented yet.” (P4-06); real KDE layer-shell, KWin capture exclusion, global hotkeys, multi-monitor/fullscreen behavior and overhead were not visually verified. | UNTESTED |
| Global chrome and shared QML (`Main.qml`, `TopBar.qml`, `Sidebar.qml`, `StatusBar.qml`, `Nav.qml`, shared `N*.qml`) | Sidebar Loader maps 10 pages to QML components; top bar shows recording/streaming capture state and profile picker/actions; `Main.qml:13` calls `App.saveNow()` on close; minimum window 1180x720. | No `ToolTip` or `BusyIndicator` type is used in any of the 32 `src/qml/*.qml` files (icon-only controls lack tooltips; async transitions have no spinner); no tray/background mode (L-04); visual navigation/status indicators untested. | UNTESTED |

**UI audit conclusion:** static wiring is mostly present and recording vs streaming separation is clearly labelled in source, but no visual/usability sign-off is possible from this headless run. Confirmed UI defects are L-01 (broken Performance binding) and L-04 (misleading overlay/background wording and dead tray setting); missing tooltips/loading indicators are static UX observations for P5-05. Pages/controls requiring visual verification: every row above, plus fractional scaling, window sizes, multi-monitor and fullscreen overlay.

---

## 18. Security findings

### Positives verified

- **Stream key/URL secret protection:** keys are never returned by MCP tools/resources/diagnostics/status; profile exports/imports strip keys and URLs; tests inject distinct sentinel secrets (keys and URL-embedded secrets) and verify absence in JSON responses, settings resources, saved profile sections, and exported profile data. `test_stream_connection` reports `key_sent: false`, including RTMPS TLS probe. `McpServer::redactArgs` masks `stream_key`, `server_url`, `token`, `password`, `secret`, `authorization` in action log; `Control::sanitizeText` redacts keys and RTMP/RTMPS URLs in messages/resources. FFmpeg log level is set quiet in MCP mode to avoid leaking keys to stderr (`main.cpp:150-152`).
- **Paths:** `resolveRecordingPath` canonicalizes and requires a file strictly inside the recordings directory; `deleteRecordingFile` refuses active recording and symlink/canonical escapes (`Control.cpp:1983-2002`, `AppController.cpp:1141-1170`).
- **No arbitrary command execution tool:** tool inventory contains no shell/exec tool; external commands invoked by app code are fixed binaries/arguments (`pactl`, `pw-cat`, `nvidia-smi`, `kscreen-doctor`, `secret-tool`, FFmpeg libraries). Custom FFmpeg encoder options are passed to AVOptions, not a shell.
- **Local STDIO only:** no network listener, HTTP auth/Origin/bind risks because no HTTP transport exists. Permissions enforced (`read-only` blocks writes), destructive tools require `full` + `confirm=true` (or `--trusted`), active recording deletion blocked.
- **Keyring:** optional Secret Service (`secret-tool`) integration exists with tests conditional on keyring availability; no hard-coded credentials found in repo.

### Confirmed findings

- **H-03 — `delete_recording` reaches non-recording files and folder can be repointed (High; data loss risk, requires full permission + confirm).** Details in Section 19.
- **M-08 — self-asserted confirmation and full-permission default (Medium).** `needsConfirmation()` simply checks `args.confirm` boolean; the installed `.agents/mcp.json` uses `--permissions full`. Any agent/client that can issue tool calls can include `confirm: true` on the same request, so the "confirmation" is not a human-in-the-loop check. `--trusted` only removes the need for that argument, so its additional protection is small. A local MCP client is trusted at the transport level, but prompt-injected or misbehaving client automation can use full permission to change stream keys/destinations, switch recording folders, and delete files without an explicit user gate.
- **MCP action log hygiene (L-05):** action JSONL file is opened/created with default umask and `chmod 0600` applied after open (`McpServer.cpp:524-529`); append-only log grows without rotation across MCP sessions (in-memory list capped at 100, file not). Redaction is applied to logged args.
- **MCP input/line handling (L-06):** `readStdin()` appends to `m_buffer` without size limit until newline; a local client that writes an unbounded line can grow memory indefinitely.
- **MCP schemas/subscriptions (M-01/L-02):** no generic schema validation; subscriptions accept arbitrary URIs and fan out notifications to all subscribed URIs on any change, letting a client trigger noisy notifications and masking which resource changed. No output schemas.

### Threat-model assessment

There is no network-exposed MCP transport, privileged daemon, credential echo in normal responses, or shell tool. The main security risk is MCP client misuse/prompt injection through a full-permission local channel, amplified by the broad delete scope (H-03) and self-asserted confirm (M-08). Full-permission mode is explicitly documented as powerful, but the tool boundary should still only delete recordings, not arbitrary files.

---

## 19. Critical and high-priority issues

**No Critical-severity issues were confirmed.** No crash, recording corruption, silent user-data loss in tested paths, or unauthenticated security hole was reproduced. Three High issues follow. Suspected issues are separated at the end of Section 20.

### H-01 — MCP runs a separate headless engine instead of controlling the running application

- **Severity:** High
- **Description:** `nebula mcp` constructs a new `AppController`/`Control`/`McpServer` in a headless process (`src/main.cpp:147-180`), while the GUI launches a separate `AppController` (`src/main.cpp:185+`). There is no single-instance engine, IPC for recording/streaming/audio/settings, or shared state. Only overlay requests attempt to reach a running GUI via a local overlay socket (`OverlayIpc`). Therefore MCP cannot observe or control a recording/streaming session that was started in the GUI, and launching both allows two independent engines to open capture/audio, write settings, start recordings, and compete for devices.
- **Evidence:** `main.cpp:147-180` vs `:185+`; `AppController.cpp:436` starts `OverlayIpc` only for the GUI overlay; `docs/MCP.md` warns not to run both at once; `prompts` text says "You are controlling the running Nebula recorder" (`Control.cpp:2559-2560`); `tests/mcp_client.py:363-367` expects `overlay_unavailable` for GUI actions when the headless process has no GUI; MCP test starts its own engine and records independently.
- **Affected files:** `src/main.cpp`, `src/mcp/McpServer.cpp`, `src/control/Control.cpp`, `src/control/ControlTools.cpp`, `src/overlay/OverlayIpc.*`, `src/app/AppController.cpp`, `docs/MCP.md`.
- **Reproduction:** 1) Launch `nebula` GUI normally. 2) Connect a second process `nebula mcp --permissions full` via STDIO. 3) Call `get_app_status` and `get_recording_status`: they report the MCP process's idle state, not GUI activity. 4) Start recording via GUI and via MCP: two separate recorders can be created; GUI does not show the MCP recording. 5) Change video settings via MCP: GUI does not live-update; the two processes can overwrite settings on save.
- **Expected:** One application core/state; MCP attaches to the running instance (or GUI hosts MCP), sees live recording/streaming/audio/overlay state, and prevents competing engines.
- **Actual:** Separate processes with independent engines and only overlay IPC proxy/fallback.
- **Recommended fix:** Introduce a single-instance engine architecture (preferred: headless/local engine service or GUI-hosted IPC server with typed command/event protocol; CLI MCP becomes a client or the GUI runs MCP STDIO bridge with overlay/control in-process). Add a per-user lock to prevent duplicate engines and concurrent recording/audio ownership; make settings changes authoritative via the engine. Keep headless mode available for tests/automation when no GUI is running, but attach when an instance exists. This is P2-01.

### H-02 — `prepare_streaming` MCP prompt instructs the agent to go live without explicit user consent

- **Severity:** High
- **Description:** The prompt named "Prepare streaming" describes checks and then says "If everything is ready, call start_streaming, then poll get_stream_status until it is live" (`src/control/Control.cpp:2588-2598`). An agent following a prep/intent prompt can begin transmitting to a configured destination without a separate consent step, risking an unintended public broadcast. The external `mcp` test only checks prompt retrieval (`tests/mcp_client.py:291`), not the flow.
- **Evidence:** `Control.cpp:2588-2598`, especially line 2597; no "ask the user" step before start (contrast `diagnose_audio` and VR prompt explicit cautions); installed config uses `--permissions full`; `start_streaming` is allowed under controlled/full and only stream-key settings require confirm.
- **Affected files:** `src/control/Control.cpp` (`promptMessages`), `docs/MCP.md` prompt documentation, `tests/mcp_client.py`.
- **Reproduction:** Call MCP `prompts/get` name `prepare_streaming` with empty arguments and follow the returned steps with a configured destination; step 5 tells the agent to start the stream. (Audit did not execute a public broadcast.)
- **Expected:** Preparation prompt checks settings/connection and then asks the user to confirm before going live; defaults to not starting.
- **Actual:** Prompt explicitly instructs to call `start_streaming`.
- **Recommended fix:** Reword step 5 to "Report readiness and ask the user for explicit confirmation before calling start_streaming"; optionally require a confirmation/consent flag on the tool path for prompts or add a dedicated `confirm_before_publish` gate. Add a prompt test asserting no automatic start instruction. This is P2-02.

### H-03 — `delete_recording` can delete non-recording files after changing the recordings folder

- **Severity:** High (data-loss risk within explicitly granted full permission + `confirm: true`)
- **Description:** `set_recording_directory` requires only Controlled permission and accepts any writable directory (`ControlTools.cpp:307-315, 1300-1333`), creating it if needed. `delete_recording` (Full, confirm) resolves a path relative to the current recordings directory and checks only that the canonical target is a regular file strictly below it (`Control.cpp:1983-2002`); it does not require the file to be a recording/media file or listed by `RecordingModel`. `deleteRecordingFile` similarly only checks directory containment and active-recording status (`AppController.cpp:1141-1170`). With `--permissions full` (the Freebuff config installed by `packaging/install-mcp-config.sh`) and `confirm: true`, an agent or prompt injection can point `recordingsDir` at any writable folder containing user documents and delete a named file via `delete_recording`, despite the tool's name and intent.
- **Evidence:** `ControlTools.cpp:1300-1333` (directory validation is writability only), `ControlTools.cpp:1407-1415` (delete calls `resolveRecordingPath`/`deleteRecordingFile`), `Control.cpp:1983-2002` (only containment check), `AppController.cpp:1141-1170` (no extension/recording check), `packaging/install-mcp-config.sh` (full permission), tests `mcp_client.py:665-667` only test an in-folder recording file.
- **Affected files:** `src/control/ControlTools.cpp`, `src/control/Control.cpp`, `src/app/AppController.cpp`, `packaging/install-mcp-config.sh`, `docs/MCP.md`.
- **Reproduction (run only in a disposable temp directory):** 1) Start MCP with `--permissions full`. 2) Call `set_recording_directory` with `directory` set to a temp folder containing `notes.txt`. 3) Call `delete_recording` with `path: "notes.txt"`, `confirm: true`. 4) The file is deleted and the tool returns `{"deleted": true, ...}`. (Do not run against real user folders.)
- **Expected:** `delete_recording` deletes only files that are actual recordings inside the recordings folder (e.g., known media extensions and/or entries accepted by the recording scanner/model), refuses non-media files, and changing the recordings directory does not allow arbitrary file deletion.
- **Actual:** Any regular file inside the current recordings directory can be deleted, and the directory can be repointed by a lower-privilege (Controlled) tool without full confirmation.
- **Recommended fix:** (a) In `deleteRecordingFile`, require the target to match known recording extensions/container metadata or `RecordingModel` recognition; reject everything else. (b) Make changing `recordingsDir` require Full+confirm (or a dedicated confirmation) and/or restrict deletion to files recognized at the time they are scanned as recordings; do not enumerate arbitrary folders as recordings. (c) Add tests that a non-media file inside the folder and after repointing cannot be deleted. This is P1-01.

---

## 20. Medium and low-priority issues

### Medium issues (confirmed)

#### M-01 — MCP has no output schemas and no generic input-schema enforcement

- **Severity:** Medium
- **Description:** All 205 tool entries omit `outputSchema` (catalog count 0/205), returning unstructured `structuredContent` plus text. `McpServer::handleToolsCall` passes raw `arguments` to `Control::invoke` (`McpServer.cpp:393-400`) without validating them against the declared `inputSchema`; validation relies on each handler. Some handlers accept aliases/ignore unknown keys. Clients cannot validate outputs or reliably reject malformed input before dispatch, and behavior is inconsistent across the large tool set.
- **Evidence:** `docs/audits/mcp-catalog.json`; `McpServer.cpp:210-218, 390-420`; `ControlTools.cpp` schema builders and per-handler parsing; no schema-validation helper found in `Control.cpp`/`McpServer.cpp`.
- **Affected files:** `src/mcp/McpServer.cpp`, `src/control/Control.cpp`, `src/control/ControlTools.cpp`.
- **Reproduction:** Fetch `tools/list`; inspect any tool (e.g., `get_app_status`, `set_video_settings`): no `outputSchema`. Send a tool call with an unknown extra property and a wrong-typed optional field: result varies by handler rather than being rejected uniformly by schema. (Verify against specific handler before changing.)
- **Expected:** Server-side validation of `arguments` against `inputSchema` (required/type/enum/range/additionalProperties), and declared `outputSchema` for tools with structured results (or documented structured output contract).
- **Actual:** Only per-handler ad hoc validation; zero output schemas.
- **Recommended fix:** Centralize schema validation (using a small JSON-Schema validator or generated validators) before dispatch; generate/publish output schemas for high-value tools first, or at minimum add a schema-validation test harness and document structured output shape. Add tests for invalid types/missing required/unknown args. P2-03.

#### M-02 — Blocking subprocess and filesystem polling on the main thread

- **Severity:** Medium
- **Description:** Several recurring UI-thread operations block on external processes or `/proc` scans: `AudioEngine::queryDefaults()` runs two synchronous `pactl` calls with 1200 ms timeout each on start/refresh (`AudioEngine.cpp:677-693`); `AppController` calls `refreshNow()` every 2.5 s on the main thread (`AppController.cpp:287-288`); `AudioEngine` input monitoring calls `waitForStarted(400)` and `waitForFinished(200)` on the main thread (`:543-575`); `SystemMonitor::pollSmi` blocks up to 900 ms per `nvidia-smi` call (`SystemMonitor.cpp`); VR probing uses synchronous process waits; `refreshRunningApplications` scans `/proc` every 2.5 s (`AppController.cpp:266-267`, `AppControllerProfiles.cpp`); display refresh also runs every 3 s. Usually fast, but hung/slow tools freeze the Qt event loop and timers, degrade meter updates and overlay responsiveness, and can trigger test timeouts.
- **Evidence:** code references above; M-04/M-05 timing failures occurred during full-suite load; `mcp`/sustained idle CPU 46% system-wide with audit load.
- **Affected files:** `src/audio/AudioEngine.cpp`, `src/app/AppController.cpp`, `src/app/AppControllerProfiles.cpp`, `src/monitor/SystemMonitor.cpp`, `src/vr/VrManager.cpp`, `src/app/AppControllerPerformance.cpp`.
- **Reproduction:** Start recording/audio in a session where `pactl` is slow (wrap PATH with a delaying `pactl` in a test env) and observe UI/timer latency and level decay lag. Do not modify system binaries; use a temporary test PATH.
- **Expected:** Non-blocking async polling/caching with cancellable timeouts; UI event loop remains responsive under slow helpers.
- **Actual:** Synchronous waits up to seconds on the main thread.
- **Recommended fix:** Replace `pactl` with PipeWire native queries or a background worker/QProcess async callback; move `/proc` game scanning and VR/nvidia-smi probes to worker threads; cache results and coalesce refreshes; reduce timers. P3-01.

#### M-03 — AudioEngine data race on application/node lists between UI and mixer threads

- **Severity:** Medium
- **Description:** `onNodes()` mutates `m_apps`, `m_sinks`, `m_sources` on the main thread (`AudioEngine.cpp:695-707`) with no lock; `mixFrames()` on the mixer thread reads `m_apps` at `AudioEngine.cpp:958-963` without holding `m_channelsMutex` (the lock is acquired later at line 970); `reconcile()` and the monitor timer also read/update these lists on the main thread. Concurrent PipeWire node/app changes while mixing cause data races on Qt containers (`QVector`/`QList`), which can crash or produce corrupted routing.
- **Evidence:** `AudioEngine.cpp:695-707, 920-970, 821-828`; mutex acquisition points listed above.
- **Affected files:** `src/audio/AudioEngine.cpp`, `src/audio/AudioEngine.h`.
- **Reproduction:** Stress app/node creation/removal (start/stop multiple PipeWire tone streams) while recording; run under ThreadSanitizer for detection (not run in this audit).
- **Expected:** Atomic snapshot or mutex-protected access to node/app lists; no data races.
- **Actual:** Unsynchronized concurrent read/write.
- **Recommended fix:** Guard node/app lists with a dedicated mutex and take a snapshot at the start of `mixFrames`/`reconcile`, or move list ownership to an immutable snapshot pointer (atomic shared_ptr) published by the main thread. Avoid holding the lock around PipeWire calls. P3-02.

#### M-04 — Live audio-level metering/routing verification intermittently times out

- **Severity:** Medium
- **Description:** Full CTest `audio_routing` failed with `FAIL timed out waiting for recording silence for Discord; last=False` (`audio_integration.py:500`, 6 s timeout); previous runs showed similar silence/streaming meter timeouts. A diagnostic rerun passed all 87 checks, and decoded recordings confirm routing correctness. `AudioBus::decayLevel()` multiplies the level by 0.55 every 100 ms in a main-thread `QTimer` (`AudioEngine.cpp:160-163, 518-525`); main-thread stalls (M-02) delay decay, leaving residual meter levels after a source stops. Peak/rms level update timing is therefore wall-clock/main-thread dependent.
- **Evidence:** full CTest log `/tmp/audit-ctest.log`; diagnostic log `/tmp/audio-diag.log` (`ALL PHASE 3 AUDIO INTEGRATION TESTS PASSED`, 87 PASS); `AudioEngine.cpp:160-163, 518-525`; `tests/audio_integration.py:491-502`.
- **Affected files:** `src/audio/AudioEngine.cpp`, `src/audio/AudioBus` (in header), `tests/audio_integration.py`.
- **Reproduction:** Run the audio routing integration test under CPU/load or with a slowed main thread; meter decay slows and silence waits time out, while decoded recordings remain correctly routed.
- **Expected:** Meter levels decay in the audio thread/with sample time and tests verify actual mix state deterministically.
- **Actual:** Intermittent meter timeout under load; test suite not reliably green (14/16).
- **Recommended fix:** Compute meter decay/time windows in the audio mixer thread (per block/sample count) and publish atomic values with timestamps; ensure meter update scheduling is independent of main-thread timers; keep decoded-audio assertions as the routing source of truth and make gate/silence waits event-driven or tolerant of decay. P3-02.

#### M-05 — Previous-profile automatic restore intermittently misses its timeout

- **Severity:** Medium
- **Description:** Full CTest `phase7_integration` failed after 16.10 s at `FAIL timed out waiting for previous profile restore after game closes; last=False` (`tests/phase7_integration.py:336-337`, 10 s timeout). A standalone rerun passed all 205 checks. The sequence (deferred game profile applied after stop -> game closes -> restore previous profile) depends on pending profile restore logic interacting with recorder finalization/event ordering under load; root cause is suspected, confirmed symptom.
- **Evidence:** `/tmp/audit-ctest.log` tail; `/tmp/audit-phase7-rerun.log` (`ALL PHASE 7 INTEGRATION TESTS PASSED`, 205 PASS); `tests/phase7_integration.py:299-338`; pending restore logic in `src/app/AppControllerProfiles.cpp`.
- **Affected files:** `src/app/AppControllerProfiles.cpp`, `src/app/AppController.cpp`, `tests/phase7_integration.py`.
- **Reproduction:** Run `phase7_integration` from full CTest (or under load); after the deferred profile applies and game state clears, `get_active_profile` sometimes does not return to the previous profile within 10 s. Standalone usually passes.
- **Expected:** Deterministic restore once the game closes, independent of event-loop load, within the documented timing.
- **Actual:** Intermittent timeout.
- **Recommended fix:** Replace timer/poll-dependent restore with an explicit event-driven state machine: when the game stops or recorder reaches fully stopped, apply pending profile synchronously in one transition and emit a profile-changed event; instrument state transitions and have the test wait on event/state with safe timeout. See P3-03.

#### M-06 — Benchmark reads encoder stats before stopping/flushing recorder and streamer

- **Severity:** Medium
- **Description:** `AppController::runBenchmark()` captures `recorder.stats()` and `streamer->stats()` at `AppControllerPerformance.cpp:1203-1204`, then calls `recorder.stop()`/`streamer->stop()` at `:1205-1207`, and computes `averageFps` from the pre-stop `rec.encodedFrames` at `:1212`. Frames buffered in encoder lookahead/flush (especially software x264) are not counted; the benchmark may report 0 frames/low FPS or probe an incomplete file. During this audit, one earlier `phase7_sustained` run failed its software x264 output benchmark with zero frames ("benchmark produced frames"); the fresh rerun passed, consistent with a race.
- **Evidence:** `AppControllerPerformance.cpp:1202-1231`; `/tmp/audit-sustained.log` fresh pass (`software_1080p60` 41.75 FPS); earlier failure during audit session at the same check; `tests/phase7_sustained.py:175-195`.
- **Affected files:** `src/app/AppControllerPerformance.cpp`, `tests/phase7_sustained.py`.
- **Reproduction:** Run `run_output_benchmark` with `encoder=software`, `seconds=1` repeatedly; with x264 lookahead/queued frames, `encodedFrames` read before `stop()` can be 0 and the file tiny/empty; the test fails "benchmark produced frames".
- **Expected:** Stop/flush both outputs first, then read final stats and probe the completed file; or include flushed frames and wait for finalization before computing FPS/size.
- **Actual:** Stats captured before stop; transient zero-frame failure possible.
- **Recommended fix:** Save `outputPath()` before stop, call `stop()` (which flushes muxer), then read final `MediaSession::Stats` and file size/probe; or add a `finalize()`/`statsAfterStop` accessor. Ensure temporary benchmark directory cleanup and path handling remain correct. Add a repeated short x264 benchmark test. P3-04.

#### M-07 — VA-API is treated as hardware encoding availability by streaming validation but not implemented in the encoder

- **Severity:** Medium
- **Description:** `StreamSupport::streamCodecAvailable()` sets `hw = caps.nvencH264 || caps.vaapiH264` (and HEVC equivalent) so a `Hardware` streaming preference passes validation when only VA-API is probed. `HardwareCaps::hardwareAvailable()` returns only NVENC, `VideoEncoder` opens only NVENC/x264/x265, and `HardwareCaps::summary()` lists VA-API codecs as detected. On AMD/Intel machines, the UI/API can report hardware available/accept hardware request while actual encoding is software or fails, contradicting notes that VA-API is probe-only.
- **Evidence:** `src/stream/StreamSupport.cpp:31-45`; `src/encode/HardwareCaps.h:27-44`; `src/encode/HardwareCaps.cpp:86-87,124-143`; `src/encode/VideoEncoder.cpp:76-80`; `AppControllerPerformance.cpp:395,412` notes say VA-API is probe-only; `docs/DEPENDENCIES.md`/`PHASE7.md` same.
- **Affected files:** `src/stream/StreamSupport.cpp`, `src/encode/HardwareCaps.cpp/.h`, `src/encode/VideoEncoder.cpp`, UI/API capability summary, `AppControllerPerformance.cpp`.
- **Reproduction (on AMD/Intel VA-API host, or unit test with fake `HardwareCaps{vaapiH264=true,nvencH264=false,x264=true}`):** set streaming codec H.264, encoder `hardware`; `validateStream` accepts `hardware=true` while `VideoEncoder`/`HardwareCaps::hardwareAvailable` selects x264 or errors; capability summary lists VA-API alongside working encoders.
- **Expected:** One source of truth for usable encoders; VA-API reported as "probed, not used" and never counted as hardware encode availability until wired.
- **Actual:** Inconsistent availability and validation.
- **Recommended fix:** Make `streamCodecAvailable` use `caps.hardwareAvailable(codec)` (or a shared `usableHardwareEncoders()` helper); present VA-API only as probe-only diagnostics, not in `summary()`/`selected_for_*`; add unit tests with synthetic caps for AMD/Intel. P2-05.

#### M-08 — Destructive MCP confirmation is self-asserted and installed config grants full permission

- **Severity:** Medium
- **Description:** `Control::needsConfirmation()` returns false if `confirm` is truthy (`Control.cpp:206-211`); nothing verifies that a human approved. `packaging/install-mcp-config.sh` installs `args: ["mcp", "--permissions", "full"]`, so an agent/client can call destructive or credential-changing tools by adding `confirm: true` itself. `--trusted` is therefore only a marginal bypass. Combined with H-03 this increases data-loss risk from prompt injection or buggy automation. The permission design is documented and predictable; this is a hardening gap, not an unauthenticated exploit.
- **Evidence:** `Control.cpp:206-211`; `ControlTools.cpp:307-315, 331-335, 1444-1456`; `packaging/install-mcp-config.sh`; `mcp_client.py:715-730` read-only/trusted tests; `docs/MCP.md` permission docs.
- **Affected files:** `src/control/Control.cpp`, `src/control/ControlTools.cpp`, `packaging/install-mcp-config.sh`, `docs/MCP.md`, `.agents/mcp.json`.
- **Reproduction:** With the installed config, call `delete_recording` or `set_stream_settings` with a new key and `confirm: true`; the call succeeds without any out-of-band approval. Read-only mode refuses; controlled refuses full actions.
- **Expected:** Least-privilege default for Freebuff config or an out-of-band/host confirmation mediation for destructive/full actions; confirm flag alone should not be the only human-intent proof.
- **Actual:** Full permission + caller-supplied confirm flag.
- **Recommended fix:** Default the generated config to `--permissions controlled` (users opt into full explicitly), or add a confirmation provider/host UI/`NEBULA_MCP_CONFIRM` token mechanism for destructive operations; at minimum log/display explicit confirmation events; keep `--trusted` for local automation. P2-04.

#### M-09 — Three MCP tools are registered twice in tools/list

- **Severity:** Medium
- **Description:** Live MCP discovery returned 205 tool entries but only 202 unique names. `set_stream_audio_source`, `set_stream_audio_volume` and `set_stream_audio_exclusions` are each registered twice (`ControlTools.cpp:419-437` and `:508-526`). Both registrations in each pair share the same handler branch (`:2970-3100`) and permission. The `set_stream_audio_source` and `set_stream_audio_volume` pairs differ slightly in description/schema text (for example `enabled` is described as “Enable or disable the source.” in the first `set_stream_audio_source` entry and “Enable or exclude the source in the stream.” in the second); the `set_stream_audio_exclusions` pair has identical text. `Control::invoke` resolves a call by the first matching tool name (`ControlTools.cpp:4632-4641`), so both entries execute the same handler. Clients and tool pickers see duplicate names (with conflicting descriptions/schemas for two of the three pairs); schema-aware clients cannot tell which declaration is authoritative.
- **Evidence:** `docs/audits/mcp-catalog.json` and `docs/audits/mcp-inventory.md` (205 entries / 202 unique names; rows for the three tools show `reg:419,508`, `reg:428,517`, `reg:434,523`); `ControlTools.cpp:419-437, 508-526, 4632-4641`; inventory contract/coverage notes. Fresh external MCP client discovery reproduced the duplicates. `tests/mcp_client.py` does not assert unique tool names.
- **Affected files:** `src/control/ControlTools.cpp`, `tests/mcp_client.py`, `docs/MCP.md`, `docs/audits/mcp-inventory.md`.
- **Reproduction:** Start `nebula mcp --permissions full`, call `tools/list`, and group names: 205 entries, 202 unique names; the three names appear twice; the source and volume pairs show slightly differing description/schema text.
- **Expected:** 202 unique tool registrations, each name listed once with one consistent description, schema and handler; tests assert name uniqueness.
- **Actual:** 205 entries with three duplicated names (two pairs with slightly inconsistent schema wording); one handler serves both entries in each pair.
- **Recommended fix:** Delete one duplicate registration block from each pair (keep the clearer streaming-mix-only wording, for example `:508-526`, and remove `:419-437`), verify the retained schema and description are consistent, add a regression test that `tools/list` names are unique and match the expected count, and update inventory counts/docs. P2-03.

### Low issues (confirmed)

#### L-01 — Performance page binds to undefined `App.recordingEncoderLag`

- **Severity:** Low
- **Description:** `src/qml/Performance.qml:265` builds the recording hint with `App.recordingEncoderLag`. `AppController.h` exposes `recordingDropped` but no `recordingEncoderLag` Q_PROPERTY or getter; `recordingEncoderLag` exists only as a C++ `PerformanceSnapshot` field (`AppControllerPerformance.cpp:480`). While recording, QML logs a binding error/empty lag value instead of the intended number.
- **Evidence:** `src/qml/Performance.qml:265`; `src/app/AppController.h:58-70`; `AppControllerPerformance.cpp:480,575-581`; grep for `recordingEncoderLag` finds no AppController property. `qmllint` passes because `App` is a context property resolved at runtime.
- **Affected files:** `src/qml/Performance.qml`, `src/app/AppController.h`, `src/app/AppController.cpp`, `src/app/AppControllerPerformance.cpp`.
- **Reproduction:** Launch the GUI and start recording/test-pattern recording; open Performance page; observe QML "Unable to assign [undefined]..." / missing lag hint. (Not visually run in this audit; static property check confirms missing symbol.)
- **Expected:** Hint shows actual encoder lag frames or omits the field cleanly.
- **Actual:** Undefined property reference.
- **Recommended fix:** Expose a `Q_PROPERTY(int recordingEncoderLag READ ... NOTIFY statsChanged)` updated with stats, or derive from the existing PerformanceSnapshot/recording stats property; add a QML static check or runtime smoke test reporting unknown `App.*` symbols. P5-01.

#### L-02 — MCP resource subscriptions accept arbitrary URIs and notify all subscriptions on every change

- **Severity:** Low
- **Description:** `resources/subscribe`/`unsubscribe` validate only that `uri` is nonempty (`McpServer.cpp:243-255`); nonexistent URIs are accepted. On any `Control::changed`, a 150 ms timer emits `notifications/resources/updated` for every URI in `m_subscriptions` (`McpServer.cpp:63-75`), not only the resources whose data changed. Clients get false-positive notifications and can register unbounded junk URIs.
- **Evidence:** `McpServer.cpp:63-75, 243-255`; tests subscribe to a few resources and expect at least one notification (`mcp_client.py:592,658`; `audio_integration.py:385-386,622`; `stream_integration.py:214,404`).
- **Affected files:** `src/mcp/McpServer.cpp`, `src/control/Control.cpp`.
- **Reproduction:** Subscribe to `bogus://nothing`; request returns success; change any setting; receive `notifications/resources/updated` for the bogus URI.
- **Expected:** Reject unknown URIs; notify only subscribed resources affected by a change.
- **Actual:** Arbitrary subscription accepted; all subscriptions notified on each change.
- **Recommended fix:** Validate against the 56 known resources (+ internal URIs), return -32602/not-found otherwise; tag changed resource groups in `Control::changed` or compare serialized resource snapshots; cap subscription count. P2-03.

#### L-03 — MCP prompts declare empty arguments while VR prompt uses `fps`; args not validated

- **Severity:** Low
- **Description:** `Control::prompts()` sets `x.arguments = QJsonArray()` for all prompts (`Control.cpp:2538`), but `prepare_vr_recording` reads `args.value("fps")` (`:2587`) and completion logic offers `fps`/`profile` argument values. Clients see no declared prompt arguments and cannot pass them through schema-aware UIs; arbitrary args are accepted without validation.
- **Evidence:** `Control.cpp:2531-2553, 2580-2587`; completion handling in `McpServer.cpp:270-290`; prompt tests call empty arguments (`mcp_client.py:291`, `vr_integration.py:1004`).
- **Affected files:** `src/control/Control.cpp`, `src/mcp/McpServer.cpp`, `docs/MCP.md`.
- **Reproduction:** Call `prompts/list`; observe `arguments: []` for `prepare_vr_recording`; call `prompts/get` with `arguments: {"fps": 90}`—it is accepted despite not being declared; clients using schema won't prompt for `fps`.
- **Expected:** Prompt argument schemas match consumed arguments and are validated.
- **Actual:** Empty argument declarations; implicit arg use.
- **Recommended fix:** Declare `fps` (integer, with description/range) for `prepare_vr_recording` and any other consumed arguments; validate and reject unknown/malformed args; keep completion declarations consistent. P2-02.

#### L-04 — Dead `showTrayIcon`, stale tray documentation, and misleading background wording

- **Severity:** Low
- **Description:** `AppSettings::showTrayIcon` exists in Config (`Config.h:463`, serialization `Config.cpp:1669/1837`, profile default copy `AppControllerProfiles.cpp:1936`) but no tray icon code exists anywhere (`QSystemTrayIcon`/StatusNotifier absent). `Main.qml:13` only calls `App.saveNow()` on close and the process exits, so there is no background mode after closing. Yet `docs/OVERLAY.md:130,361` refers to opening the overlay via "the tray", and `Settings.qml:139-141` labels the overlay switch "Enable the overlay / Keep the window ready in the background", which can imply background persistence that does not exist. `overlayEnabled` controls the overlay, not a background engine.
- **Evidence:** grep results for `showTrayIcon` (Config/ControllerProfiles only); no tray code in `src/`; `src/qml/Main.qml:13`; `src/qml/Settings.qml:139-145`; `docs/OVERLAY.md:130,361`; `docs/PHASE2.md/ARCHITECTURE.md` cleanup preference notes.
- **Affected files:** `src/config/Config.h/.cpp`, `src/app/AppControllerProfiles.cpp`, `src/qml/Settings.qml`, `src/qml/Main.qml`, `docs/OVERLAY.md`.
- **Reproduction:** Read/grep repository; toggle the setting, close the window—app exits, no tray icon appears; `show_tray_icon` setting has no runtime consumer.
- **Expected:** Either a tray/background implementation matching docs/UI, or no unused setting and accurate wording/docs.
- **Actual:** Dead setting; docs claim nonexistent tray; ambiguous label.
- **Recommended fix:** Decide tray/background scope (P4-05); if not implemented now, remove `showTrayIcon` persistence via migration or mark deprecated, correct docs to remove tray references, relabel Settings row to something like "Enable gaming overlay" / describe what it actually does. P5-03.

#### L-05 — MCP action log opens before chmod and grows without bound across sessions

- **Severity:** Low
- **Description:** `logAction()` does `QDir().mkpath(stateDir())`, opens `mcp-actions.jsonl` in append mode, then calls `f.setPermissions(ReadOwner|WriteOwner)` (`McpServer.cpp:524-529`). The file exists briefly with the process umask before restrictive permissions, and a pre-existing symlink/permissions issue is not checked. In-memory `m_actions` is capped at 100, but the file is append-only forever (no rotation/size bound), so long-lived repeated sessions grow unboundedly and may retain historical tool metadata (values redacted, but timestamps/names persist).
- **Evidence:** `McpServer.cpp:520-529`; `McpServer::actionList` memory cap only.
- **Affected files:** `src/mcp/McpServer.cpp`.
- **Reproduction:** Start MCP, call tools, inspect `mcp-actions.jsonl`; restart many times, file grows; in a race or symlink scenario, create file before chmod. (No sensitive value leak found because redaction is applied before logging.)
- **Expected:** File created/validated with 0600 atomically (open with mode/O_EXCL or QSaveFile-friendly path), state directory restricted, log rotation/size cap.
- **Actual:** Open then chmod; unbounded append.
- **Recommended fix:** Ensure state dir 0700, open log with `QFile::DontFollowOption`/0600 flags (or verify existing regular file owner/mode), rotate/truncate at a bounded size/count, keep redaction. P5-02.

#### L-06 — MCP STDIO line buffer has no maximum size

- **Severity:** Low
- **Description:** `McpServer::readStdin()` appends read chunks to `m_buffer` and only splits on newlines (`McpServer.cpp:114-134`), with no upper bound. A local client that emits a large stream without a newline can consume memory without limit; a single huge valid request also is processed synchronously.
- **Evidence:** `McpServer.cpp:114-134`.
- **Affected files:** `src/mcp/McpServer.cpp`.
- **Reproduction:** Connect to `nebula mcp` stdin and write multi-MB without newline; process RSS grows with buffer. (Not run in audit to avoid exhausting memory.)
- **Expected:** Maximum message/line size with JSON-RPC error and buffer reset/connection handling; local denial-of-service guard.
- **Actual:** Unbounded buffer growth until newline/EOF.
- **Recommended fix:** Cap line/buffer size (e.g., a few MB), discard/error on overflow with `-32600`/`-32700`, keep partial-line handling safe. P5-02.

#### L-07 — MCP test coverage leaves 10 tools listed-only and several resources/schemas shallowly tested

- **Severity:** Low
- **Description:** Static inventory mapping: 10 tools appear only in `REQUIRED_TOOLS` name sets and are not invoked with behavior/error assertions (`get_stream_encoder_capabilities`, `list_sources`, `remove_source`, `update_source`, `set_source_enabled`, `remove_profile_assignment`, `hide_overlay`, `set_global_shortcut`, `reset_global_shortcut`, `set_overlay_monitor`); `get_mcp_status` has no literal test reference. Some tests only assert lists/non-error shapes (e.g., VR prompt/readiness) without verifying actual state changes. No schema-conformance test suite exists. This weakens the MCP verification claim for those tools.
- **Evidence:** `docs/audits/mcp-inventory.md` coverage summary; `tests/mcp_client.py` tool lists; `tests/*.py` grep results; inventory source/handler cross-check found no missing handlers.
- **Affected files:** `tests/mcp_client.py`, `tests/output_integration.py`, `tests/phase7_integration.py`, `src/control/ControlTools.cpp`.
- **Reproduction:** Search tests for each name; only list membership found; no call exercising behavior.
- **Expected:** Each tool has at least one success and representative error test with state verification.
- **Actual:** 10 tools name-checked only; schema behavior untested.
- **Recommended fix:** Add focused tests (including real/fake overlay IPC for hide/monitor/shortcut tools and scene CRUD state checks) and a JSON-Schema conformance test. P5-04.

#### L-08 — CPU metric is system-wide but documented as whole-process; docs contain stale test/feature claims

- **Severity:** Low
- **Description:** `cpuUsagePercent()` computes system-wide CPU usage from `/proc/stat` (`src/core/Core.cpp:279-306`), and `PerformanceSnapshot`/benchmarks/status use it directly. `docs/PHASE7.md:410` describes CPU average as "(whole-process sample)", which is inaccurate; captures during recording and benchmark CPU deltas reflect unrelated system load too (this audit's idle baseline was 46.0% system CPU during concurrent work). Also `docs/PHASE7.md:465-470` claims a prior 16/16 test pass, while this audit's full run was 14/16 with intermittent failures; `docs/OVERLAY.md` references a tray that does not exist (L-04).
- **Evidence:** `Core.cpp:279-306`; `AppControllerPerformance.cpp:454,1239`; `docs/PHASE7.md:410,465-470`; `docs/OVERLAY.md:130,361`; `/tmp/audit-ctest.log`.
- **Affected files:** `src/core/Core.cpp`, `src/app/AppControllerPerformance.cpp`, `src/monitor/SystemMonitor.*`, `docs/PHASE7.md`, `docs/OVERLAY.md`, UI labels.
- **Reproduction:** Compare `/proc/stat` calculation with per-process `/proc/<pid>/stat`; run benchmark while another CPU load runs and observe `cpu_percent` rise with unrelated load; inspect cited docs lines.
- **Expected:** Metrics labeled accurately (system vs process CPU); optionally expose both; docs reflect current reproducible test status and implemented features.
- **Actual:** Misleading "whole-process" doc/label; stale claims.
- **Recommended fix:** Add a per-process CPU metric (or rename field/label to `system_cpu_percent` in MCP/UI/docs) and use the right metric for feasibility/benchmark comparisons; update Phase 7/overlay docs when remediation is allowed (audit docs only in this task). P5-03.

### Suspected issues (not confirmed; root causes need instrumentation)

| ID | Suspected issue | Evidence | Why not confirmed / next check |
|---|---|---|---|
| S-01 | Audio silence-meter timeout (M-04) is caused primarily by main-thread stalls delaying `QTimer` decay rather than an audio routing defect | Decoded recordings pass; test failure only under full-suite load; `AudioBus::decayLevel` runs on 100 ms main-thread timer; blocking `pactl` in main thread (M-02) | No event-loop latency instrumentation during failure; root cause may also include PipeWire link latency or test harness timing. Add timestamps/latency trace and rerun stress under load. |
| S-02 | Previous-profile restore timeout (M-05) is caused by a race between pending profile restore and recorder stop finalization | Only fails in full suite; standalone passes; timeout occurs after game state changes following a deferred profile application and manual stop | No state-transition logs captured at failure; could be game-state polling/FS watcher delay or profile-store write ordering. Add state trace and deterministic test. |
| S-03 | Main-thread blocking polls (M-02) contribute to UI stutter, dropped timers, overlay key latency, and test flakes | Code inspection shows synchronous waits up to 900 ms/1.2 s/2.4 s and `/proc` scans on main thread; tests show timing flakes under load | No interactive UI latency or stall measurement was possible headless; needs profiling under artificial slow helper/PATH test. |

---

## 21. Missing features and incomplete functionality

These are planned/implied capabilities that are not implemented or only stubbed. They are not counted in the confirmed issue totals unless separately noted.

1. **Real desktop/window/game capture validation and end-to-end automation** — portal code exists, but no real SSRC stream capture test; test pattern dominates automated coverage.
2. **Live KDE overlay integration** — LayerShell surface above fullscreen games, KWin capture exclusion, real global hotkeys, visual/fractional-scale/multi-monitor verification, and overlay performance overhead are not implemented as verified features/tests (code exists for most).
3. **Physical WiVRn/Quest 3S VR pipeline** — runtime/mirror/headset/audio/game integration only simulated in tests; direct OpenXR eye-buffer and stereo capture are explicitly not implemented.
4. **AMD/Intel hardware encoding and telemetry** — VA-API is probe-only (and inconsistently validated, M-07); AMD AMF and Intel QSV are absent; GPU telemetry is NVML/nvidia-smi only.
5. **MCP HTTP/Streamable HTTP transport** — STDIO only; no HTTP auth/Origin handling (not applicable until implemented).
6. **MCP output schemas and generic input schema validation** — 0/205 tool entries declare `outputSchema`; schema enforcement is ad hoc; duplicate tool registrations remain (M-09).
7. **Single shared engine between GUI and MCP** — currently two processes; MCP cannot control a running GUI recording/streaming/audio session (H-01).
8. **Background/tray mode and desktop notifications** — no system tray despite `showTrayIcon` and overlay docs; closing GUI exits; no freedesktop notifications for output failures.
9. **Instant Replay** — overlay card explicitly says not implemented; placeholder config/shortcut exists.
10. **Automatic recording cleanup** — `autoCleanup`/`cleanupKeepDays` preference stored only; no cleanup action.
11. **HDR capture/metadata, 4:2:2/4:4:4 chroma, zero-copy GPU/DMA-BUF pipeline** — not implemented.
12. **RTMPS publish and HEVC/software streaming tests** — validation/TLS probe exists; no actual RTMPS or HEVC local publish test and no forced software streaming test.
13. **Public provider integration** — YouTube/Twitch are RTMP URL/key presets; no OAuth/title/privacy/analytics API integration, and no public publish was verified.
14. **Rotation and mixed-encoder simultaneous testing** — rotation code exists but untested; NVENC+x264 simultaneous session not explicitly tested.
15. **In-app playback/editing** — recordings are listed, probed, opened externally; no built-in player/trimmer was found (not explicitly required, noted for completeness).
16. **Other DE/distro support** — KDE Wayland-specific overlay/hotkeys/capture hiding; GNOME/wlroots untested and no portal GlobalShortcuts backend.

---

## 22. Recommended fixes

The ordered implementation plan, with dependencies and testing requirements, is in [remediation-plan.md](remediation-plan.md). Summary:

- **Priority 1 — Critical/data-loss:** P1-01 restrict `delete_recording` to actual recordings and harden folder repointing (H-03).
- **Priority 2 — Major functionality/security:** P2-01 shared engine for GUI+MCP (H-01); P2-02 streaming prompt consent + prompt args (H-02, L-03); P2-03 MCP schema validation/output schemas/subscription validation and duplicate tool registry cleanup (M-01, M-09, L-02); P2-04 safer MCP permission defaults/approval path (M-08); P2-05 align VA-API capability/validation (M-07).
- **Priority 3 — Performance/reliability:** P3-01 remove main-thread blocking polling (M-02); P3-02 fix AudioEngine data race and move level decay to audio thread (M-03, M-04); P3-03 deterministic profile restore (M-05); P3-04 benchmark stop-before-stats (M-06); P3-05 PipeWire daemon reconnect/recovery plus test (A17).
- **Priority 4 — Incomplete features / live validation:** P4-01 live portal/KDE overlay/global-hotkey/performance-overhead validation tests; P4-02 AMD/Intel encoding+telemetry or narrower truthful capability reporting; P4-03 VR live hardware validation and decide direct-capture roadmap; P4-04 Streamable HTTP MCP if remote clients are required; P4-05 tray/background/desktop notifications or remove dead setting/docs; P4-06 Instant Replay implementation or remove placeholder config/UI; P4-07 rotation + mixed-encoder + HEVC/RTMPS/software streaming tests; P4-08 HDR/chroma/zero-copy backlog decision.
- **Priority 5 — Polish:** P5-01 fix Performance.qml binding and add App-symbol/QML smoke checks (L-01); P5-02 MCP log permissions/rotation and stdin cap (L-05, L-06); P5-03 correct CPU metric labeling/docs stale claims (L-04, L-08); P5-04 close MCP coverage gaps and add screenshot test (L-07, G09); P5-05 UI polish, tooltips/loading states, labels and scaling/accessibility QA based on Section 17.3 (static UI gap list).

---

## 23. Remaining limitations

- **Headless audit environment and no visual review:** The GUI was not launched for visual inspection or screenshots; UI/QML conclusions are from QML lint, static App-symbol checking, offscreen tests, and source review (Section 17.3 page-by-page static audit). Overlay appearance, scaling, multi-monitor layout, and fullscreen behavior are unverified.
- **Desktop/window/game capture untested:** No real KDE ScreenCast portal picker or monitor/window/game frames were captured; the pipeline after capture is proven with test pattern only.
- **Real VR hardware absent/unexerciseable:** Quest 3S, WiVRn session, OpenXR runtime switching, real VR game/window and mirror capture, headset audio, xrizer/OpenComposite live configs were not exercised; tests used `NEBULA_TEST_VR_STATE_FILE` and real config/audio pieces where possible.
- **No public streaming:** Per audit rules, no YouTube/Twitch/custom public stream was published; only localhost RTMP and validation/TLS probes were tested. RTMPS publish, HEVC stream, and forced-software stream remain untested.
- **Only NVIDIA hardware verified:** AMD/Intel encoding/telemetry, VA-API behavior, and other GPUs could not be tested.
- **No X11/GNOME/wlroots testing:** Only KDE Wayland package presence and compile-time dependencies were verified; other desktops are unsupported/unverified for shortcuts/overlay.
- **Keyring Secrets:** Secret Service availability/integration was tested conditionally by existing tests; locked/unavailable keyring behavior was not exhaustively exercised in this environment.
- **Long-duration soak testing:** Sustained test was 30 s; multi-hour leak, thermal, NVENC session limit, and simultaneous game capture+stream soak behavior remain unmeasured. No overlay or VR overhead measurement was possible.
- **CPU/GPU metrics are system-wide on a busy machine:** Benchmark comparisons are indicative (same run, same conditions), not isolated per-process attribution; idle baseline was taken during audit/test activity.
- **Test suite currently not deterministically green:** Two tests are timing-sensitive under full-suite load (M-04, M-05) and passed standalone; the software x264 benchmark failure earlier in the audit reflects M-06. A green full suite should not be claimed until P3-02/P3-03/P3-04 land.
- **Documentation drift:** `docs/PHASE7.md` claims 16/16 and "whole-process" CPU; `docs/OVERLAY.md` references tray; these were not modified because this task is documentation-only audit and only audit docs may be changed.
- **Application installation drift:** `~/.local/bin/nebula` differs from `build/nebula` due to CMake install RPATH; MCP config points at the installed binary, so testing `build/nebula` does not guarantee the installed copy matches until reinstalled.
- **No remediation started:** Per instructions, fixes are documented in the remediation plan only; no application code, configuration, or user data was changed.
