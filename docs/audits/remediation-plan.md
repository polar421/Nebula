# Nebula — Prioritized Remediation Plan

- **Companion report:** [Full application-wide audit](full-application-audit.md)
- **Date:** 2026-12-15
- **Status:** P1 and P2 implemented and verified on 2026-12-15. See [P2 remediation report](p2-remediation.md) for evidence, tests and remaining limits. P3-P5 are not started.

## Implementation status

| Task | Status | Evidence |
|---|---|---|
| P1-01 | Implemented and regression-tested | Recording-only validation, confirmed/approved directory changes, rejection of ordinary files and symlinks; see `docs/audits/p2-remediation.md` and `tests/p2_integration.py`. |
| P2-01 | Implemented and verified | Shared engine socket/GUI hosting/MCP bridge; `tests/p2_integration.py` (attach, state sync, independent permissions, disconnect, GUI-hosted engine, stale socket recovery). |
| P2-02 | Implemented and verified | `prepare_streaming` is prepare-only with explicit consent; prompt arguments declared/validated with `-32602`; `tests/p2_integration.py`. |
| P2-03 | Implemented and verified | Central input validation, 24 output schemas checked against live responses, 202 unique tools, targeted subscription validation; `tests/tst_p2.cpp`, `tests/p2_integration.py`. |
| P2-04 | Implemented and verified | Controlled default/installer opt-in, approval bridge, trusted/test scoping, public broadcast refusal; `tests/p2_integration.py`, `tests/mcp_client.py`, `tests/stream_integration.py`. |
| P2-05 | Implemented and verified | VA-API is probe-only and rejected by validation; synthetic capability tests in `tests/tst_stream.cpp` (13 tests passing). |
- **Ordering rule:** complete priorities in order unless a dependency allows parallel work; every task requires its listed tests to pass, and the full suite should become deterministically green before release.

---

## Priority 1 — Critical fixes

Problems that risk security, data loss, recording corruption, or application crashes.

### P1-01 — Restrict recording deletion to real recordings and harden directory changes

- **Priority:** Priority 1 (data-loss risk); addresses audit H-03.
- **Description:** `delete_recording` currently deletes any regular file below the configured recordings folder after `confirm: true`, and `set_recording_directory` (Controlled) can repoint the folder to any writable directory. With the installed `--permissions full` configuration, a misbehaving MCP client or prompt-injected agent can delete non-recording user files after repointing the folder. Fix the tool boundary and directory-change permission so deletion can only affect recognized recording files.
- **Affected components:** `src/app/AppController.cpp` (`deleteRecordingFile`, `renameRecordingFile`), `src/control/Control.cpp` (`resolveRecordingPath`), `src/control/ControlTools.cpp` (`set_recording_directory`, `delete_recording`), `src/app/RecordingModel`/recording scanner helpers, `packaging/install-mcp-config.sh`, `docs/MCP.md`.
- **Dependencies:** None. Review P2-04 (permission defaults) alongside it, but the delete-scope fix must not wait for P2-04.
- **Suggested implementation:**
  1. In `deleteRecordingFile`, before removal, verify the canonical target is a known recording: require a supported container extension (e.g., `.mkv`, `.mp4`, or whatever the library/scanner recognizes consistently) and/or probe it with the recording scanner/media probe; reject non-media files, symlinks, directories, journals, and files not recognized as recordings. Keep the existing active-recording, canonical-path and containment checks. Consider requiring that the target is discoverable through the recordings library (or media-probe-valid) rather than only extension-checked.
  2. Apply the same recording-only constraint to `rename_recording` so non-media files cannot be renamed away/overwritten through the recordings tool.
  3. Require `Full` permission and (unless `--trusted`) confirmation for `set_recording_directory` when the directory changes, OR prohibit deleting files solely because the delete root was changed in the same session/folder in a way that can be weaponized. At minimum, ensure a Controlled-level caller cannot widen the arbitrary-file deletion surface. Update schema/docs/permission descriptions accordingly.
  4. Do not auto-delete/rewrite user data. Existing recordings remain untouched.
- **Testing requirements:**
  - Add MCP integration tests in `tests/mcp_client.py` (or a new focused test) using disposable temp directories: (a) deleting a valid recording still works with full+confirm; (b) deleting a non-media file inside the recordings folder returns an error and leaves the file intact; (c) deleting a recording inside a subdirectory works only if allowed; (d) repointing the folder as controlled permission is rejected or re-confirmed as designed; (e) active recording deletion is still rejected; (f) symlink/canonical escape attempts are rejected.
  - Ensure the existing `mcp` test passes and the full CTest suite remains green.
  - Test permission/confirm behavior in read-only, controlled, full, and trusted modes.

---

## Priority 2 — Major functionality

Broken recording, streaming, audio, VR, MCP, or overlay functionality, and MCP safety/consent/contract gaps.

### P2-01 — Share one application engine between GUI and MCP

- **Priority:** Priority 2 (major MCP/architecture failure); addresses audit H-01.
- **Description:** `nebula mcp` currently launches an independent `AppController`/engine process from the GUI. MCP cannot observe/control live GUI recording, streaming, audio routing, or settings; both processes can start competing engines and overwrite state. Make the MCP control surface target the same application core/state, with a single-instance owner.
- **Affected components:** `src/main.cpp`, `src/mcp/McpServer.*`, `src/control/Control.*`, `src/overlay/OverlayIpc.*` (extend or replace with a general control IPC), `src/app/AppController.*`, `docs/MCP.md`, `docs/ARCHITECTURE.md`, packaging/install config, tests.
- **Dependencies:** Design decision needed on ownership model. No dependency on other tasks, though it affects P2-02/P3-03 test harnesses. Coordinate with P2-03 (transport/schema) so IPC messages stay schema-defined.
- **Suggested implementation:**
  - Preferred: a single-instance local engine service per user. The GUI and `nebula mcp` are both clients; the engine owns AppController/recording/streaming/capture/audio/overlay; settings changes and state events flow through a typed local socket (peer credentials checked, user-only permissions). GUI launches/attaches to the engine (or embeds it if first instance); MCP attaches to the same engine so live state is shared.
  - Alternative lower-risk design: GUI hosts the engine and a local control server; `nebula mcp` acts as an MCP STDIO bridge forwarding tool/resource calls to the running instance. If no GUI is running, either auto-start a headless engine service or clearly report that the GUI instance is not running (keep explicit `--standalone-allow`/test mode for headless tests only).
  - Enforce a per-user lock/owner so two engines cannot concurrently record/capture/use settings. Make settings saves authoritative in the engine owner and broadcast changes to clients.
  - Route overlay commands in-process when MCP and overlay share the engine; keep overlay IPC if clients remain separate.
  - Preserve headless automation used by tests through an explicit isolated test mode that uses temporary state paths and no shared user session.
- **Testing requirements:**
  - New integration test starts the GUI/engine offscreen (or engine service) and a separate MCP client process; verifies MCP `get_app_status`/`get_recording_status` reflects GUI-started recording, MCP start appears in GUI state, settings changes propagate without file race, overlay tools reach the live overlay, and stopping GUI does not leave orphan duplicate engines.
  - Lock test: second engine attempt fails or attaches; no simultaneous capture/recording.
  - All existing `mcp`, `phase7_integration`, `output_integration`, `audio_routing` tests must pass using the supported headless test mode; no test should rely on concurrent independent user-session engines.
  - Update `docs/MCP.md` to remove "do not run both at once" limitation.

### P2-02 — Fix `prepare_streaming` consent and declare/validate MCP prompt arguments

- **Priority:** Priority 2 (safety/major MCP prompt flaw); addresses audit H-02 and L-03.
- **Description:** The `prepare_streaming` prompt tells models to call `start_streaming` automatically if checks pass, risking unintended broadcast. All MCP prompts declare empty argument arrays even though `prepare_vr_recording` consumes `fps` (and completion advertises arguments).
- **Affected components:** `src/control/Control.cpp` (`prompts`, `promptMessages`), `src/mcp/McpServer.cpp` (prompt validation/completion), `docs/MCP.md`, prompt tests.
- **Dependencies:** Works independently; can be done before or with P2-01. If P2-04 adds confirmation policy, align `start_streaming` guidance with it.
- **Suggested implementation:**
  1. Reword `prepare_streaming` step 5 to stop before going live: report readiness, summarize checks, and explicitly ask the user for confirmation before any `start_streaming` call. Remove "call start_streaming" from the preparation prompt. Also adjust the prompt description/title if needed to reflect prepare-only intent.
  2. Declare prompt arguments properly: at least `fps` for `prepare_vr_recording` (integer, range matching video validation), any other consumed args (`profile` if consumed), with required flags as appropriate; update completion metadata to match.
  3. Validate prompt arguments in `handlePromptGet`/`promptMessages`: reject unknown/malformed args with `-32602` or structured errors, clamp/validate ranges, and ignore/deny undeclared args.
  4. Update `optimize_recording` wording ("running Nebula recorder") once P2-01 determines whether MCP attaches to the GUI; avoid false claims before then (e.g., "Nebula recorder controlled through MCP").
  5. Add an explicit safety note in all prompts that starting a public broadcast requires explicit user confirmation.
- **Testing requirements:**
  - Prompt tests assert `prompts/list` exposes `fps` argument schema for `prepare_vr_recording`; `prompts/get` with valid/invalid args behaves correctly; no prompt text instructs an unconditional `start_streaming`.
  - Update `tests/mcp_client.py` and `tests/vr_integration.py` prompt checks; verify end-to-end prompt retrieval still passes.
  - If P2-04 confirmation gating is added for streaming, test that path too.

### P2-03 — Add MCP schema validation, output schemas, subscription validation, and deduplicate tool registrations

- **Priority:** Priority 2 (MCP contract compliance); addresses audit M-01, M-09 and L-02.
- **Description:** None of the 205 tool entries declare `outputSchema`; the server does not validate `arguments` against declared input schemas generically; resource subscriptions accept arbitrary URIs and broadcast all subscriptions on any change; `tools/list` contains 205 entries but only 202 unique names because `set_stream_audio_source`, `set_stream_audio_volume` and `set_stream_audio_exclusions` are each registered twice (the source and volume pairs carry slightly different description/schema text; the exclusions pair is identical) (`ControlTools.cpp:419-437` and `:508-526`, M-09).
- **Affected components:** `src/mcp/McpServer.cpp`, `src/control/Control.cpp`, `src/control/ControlTools.cpp` (schema builders), `docs/audits/mcp-inventory.md`/regeneration script (if any), `docs/MCP.md`, tests.
- **Dependencies:** Coordinate with P2-01 so validation lives in the shared control/dispatch layer; coordinate with P2-02 for prompt arg validation. Can start before P2-01 for STDIO behavior, but avoid duplicating validation across processes.
- **Suggested implementation:**
  1. Add a small, dependency-free JSON-Schema-subset validator (type, required, enum, additionalProperties=false, numeric bounds where encoded) used by `McpServer`/`Control::invoke` before dispatch; return structured `invalid_argument`/`-32602` error naming offending field. Preserve per-handler semantic validation and alias compatibility; define how aliases (`mute`/`muted`, `name`/`id`) are declared or normalized.
  2. Generate or author `outputSchema` for tools with structured outputs (start with high-use groups: status, settings, recording, streaming, audio, profiles, diagnostics, resources/tools; then remaining tools). If full coverage is too large for one change, add schemas incrementally and keep a documented list; the target is every tool returning `structuredContent` having a matching schema. Validate test fixtures against schemas.
  3. Harden subscriptions: accept only known resource URIs (including `mcp://actions`/`mcp://clients` and the 56 advertised resources), reject unknown URIs with JSON-RPC invalid-params/not-found; track which resources actually changed (group/version counters in Control) and emit `notifications/resources/updated` only for affected subscribed URIs. Cap subscriptions per client if practical.
  4. Remove one duplicate registration block from each of the three duplicate pairs (`set_stream_audio_source`, `set_stream_audio_volume`, `set_stream_audio_exclusions`), keep one consistent streaming-mix-only schema/description, and make `tools/list` return 202 unique names. Add a startup/unit/integration assertion that tool names are unique and match the expected count.
  5. Keep `listChanged` capability accurate if dynamic lists are added; otherwise document static list behavior.
  6. Update MCP inventory generation and docs for output schemas and the 202-name registry.
- **Testing requirements:**
  - Unit/integration tests for schema validator: missing required, wrong type, unknown field, out-of-range integer, valid aliases.
  - Tool tests assert each declared `outputSchema` exists and representative results validate against it; automated sweep validates all tool responses gathered from existing integration tests/catalog where feasible.
  - Subscription tests: unknown URI rejected; subscribing to two resources and changing one produces only the relevant update(s); unsubscribe stops notifications.
  - Tool registry test: `tools/list` names are unique, count is 202, and each name returns exactly one schema/description; duplicate-name regression test fails if two `add(...)` entries share a name.
  - All existing `mcp` and integration tests pass; update `docs/audits/mcp-inventory.md` regenerated coverage and 205-entry/202-unique-name counts.

### P2-04 — Safer MCP permission defaults and human-in-the-loop destructive approval

- **Priority:** Priority 2 (security hardening); addresses audit M-08.
- **Description:** `confirm=true` is self-asserted by the same MCP client, and the installer's Freebuff config grants `--permissions full`, so destructive/credential-changing actions have no out-of-band human approval. While full permission is documented as powerful, the default intended for Freebuff puts delete/key changes one tool argument away.
- **Affected components:** `packaging/install-mcp-config.sh`, `.agents/mcp.json` template/instructions, `src/control/Control.cpp` (`needsConfirmation`), `src/mcp/McpServer.cpp`, `src/main.cpp` CLI flags, `docs/MCP.md`, tests.
- **Dependencies:** P1-01 fixes the worst delete-scope issue; P2-03 adds schema validation so `confirm` is validated. Coordinate with P2-02 streaming consent.
- **Suggested implementation:**
  1. Change `packaging/install-mcp-config.sh` default to least-privilege (`--permissions controlled`) unless an explicit opt-in flag/env is supplied for full permission; document how to enable full. Update any local example config docs.
  2. Add an out-of-band confirmation mechanism for full/destructive tools when not `--trusted`: e.g., a GUI/desktop confirmation dialog mediated by the shared engine (P2-01), or a one-time approval token/`NEBULA_MCP_CONFIRM` environment/CLI prompt supplied by the user outside tool arguments, with a clear audit log entry. Keep `--trusted` explicitly for local automation that intentionally bypasses prompts.
  3. If an out-of-band mechanism is too large for this phase, add a strong warning/audit requirement and prevent the generated config from defaulting to full; clearly document that `confirm` is advisory for the client, not human approval.
  4. Consider limiting destructive operations when the tool is invoked by an untrusted/remote client; log request client identity and confirmation method in `mcp-actions.jsonl`.
- **Testing requirements:**
  - Installer script test: default generated config uses controlled; opt-in outputs full; JSON remains valid 0600 and backup preserved.
  - MCP tests for read-only/controlled/full/trusted behavior remain passing.
  - If an approval mechanism is added: test approved, denied, timeout, and trusted paths; verify denial returns `confirmation_required` and no state changes/deletion.
  - Documentation review of `docs/MCP.md` permission table and examples.

### P2-05 — Align hardware capability reporting and validation with implemented encoders

- **Priority:** Priority 2 (incorrect validation/options on AMD/Intel); addresses audit M-07.
- **Description:** Streaming validation treats probed VA-API as usable hardware, `summary()` lists VA-API codecs as encoders, but `VideoEncoder` only implements NVENC and x264/x265. On AMD/Intel VA-API machines the UI/API can accept a hardware request that is silently software or errors. Make capability/validation truthful and consistent.
- **Affected components:** `src/stream/StreamSupport.cpp`, `src/encode/HardwareCaps.*`, `src/encode/VideoEncoder.cpp`, `src/app/AppControllerPerformance.cpp` capability maps, UI capability display, `docs/DEPENDENCIES.md`/`docs/MCP.md`, tests.
- **Dependencies:** None. P4-02 may later wire VA-API encoding; design the API so probe-only vs usable capability is explicit.
- **Suggested implementation:**
  1. Introduce one source of truth for usable hardware encoders, e.g., `HardwareCaps::usableHardware(codec)` = NVENC only for now (or a map of wired encoders). Use it in `StreamSupport::streamCodecAvailable`, `HardwareCaps::hardwareAvailable`, encoder selection, validation errors, and `selected_for_*` labels.
  2. Keep VA-API probes in diagnostics but remove VA-API from usable-encoder summaries/lists or mark it explicitly `"probe_only": true` / `"usable_for_encoding": false`. Do not count it as hardware available in UI or `hardware_encoding_available`.
  3. Add a unit test with synthetic `HardwareCaps` (VA-API-only: `vaapiH264=true`, `nvencH264=false`, `x264=true`) verifying streaming hardware validation rejects/falls back with a clear message and reports CPU x264 as selected, while probe data remains diagnostic. Cover H.264 and HEVC.
  4. If a hardware preference cannot be satisfied, return a capability error or explicit fallback result naming the actual encoder; never claim hardware in status when software ran.
- **Testing requirements:**
  - New `tst_stream`/`tst_planner` unit tests for synthetic NVIDIA, VA-API-only, CPU-only capability sets.
  - Existing `stream_integration` hardware preference/encoder status tests still pass on NVIDIA.
  - Verify `get_encoder_capabilities`/MCP output and UI flags report VA-API as probe-only and `selected_for_h264` correctly.

---

## Priority 3 — Performance and reliability

Resource usage, synchronization, memory, stability, and recovery.

### P3-01 — Remove main-thread blocking polling and subprocess waits

- **Priority:** Priority 3; addresses audit M-02 and suspected S-03.
- **Description:** Recurring main-thread work blocks on synchronous subprocesses (`pactl` ×2 up to 1.2 s each every 2.5 s, `nvidia-smi` up to 900 ms timeout, `pw-cat` waits 400/200 ms, VR probes), and `/proc` scans every 2.5 s. Under load/hung tools this freezes the GUI event loop, delays timers/meters, and can worsen test flakes. Convert to async/threaded/cached operations with bounded refresh rates.
- **Affected components:** `src/audio/AudioEngine.cpp/.h` (`queryDefaults`, monitor process), `src/app/AppController.cpp` (timers, `refreshRunningApplications`), `src/app/AppControllerProfiles.cpp` (`/proc` scanning), `src/monitor/SystemMonitor.cpp/.h`, `src/vr/VrManager.cpp`, `src/app/AppControllerPerformance.cpp` (startup/benchmark waits if any), tests.
- **Dependencies:** P3-02 touches `AudioEngine`; coordinate edits (single owner per file or sequence P3-02 then P3-01). Can run P3-01 first for non-audio parts.
- **Suggested implementation:**
  1. Replace `pactl get-default-sink/source` calls with PipeWire/native metadata where feasible, or run `QProcess` asynchronously in a worker with no main-thread wait; cache last-known defaults and update on PipeWire registry/metadata changes. Never call blocking waits from timers or event-loop callbacks.
  2. Move `/proc` game/app scanning to a worker thread with results posted back; increase interval if safe or make event-driven from proc/PipeWire when possible.
  3. Run `nvidia-smi` fallback in a worker/subprocess asynchronously; use NVML fast path when available. Do not block `pollNow` up to 900 ms.
  4. Move VR probes and display refresh (`kscreen-doctor`, etc.) off the UI thread or cache; move `pw-cat` start/stop waits to async `QProcess::started`/`finished` handlers.
  5. Coalesce timers, avoid overlapping async refreshes, and preserve accurate failure/warning behavior when helpers are missing/slow.
- **Testing requirements:**
  - Add a test harness with a deliberately slow fake helper in `PATH` (temp script sleeping ~1 s) and assert the app remains responsive (heartbeat timer/QTimer tick keeps firing) during audio refresh, monitor polling and shutdown.
  - Existing `audio` unit tests, `audio_routing` diagnostic and `phase7` tests pass.
  - Watch/verify no new subprocess/process leaks after stop (RSS/child process checks).
  - Measure idle CPU baseline before/after under comparable conditions (system CPU metric caveat L-08; add process-level metric if available).

### P3-02 — Fix AudioEngine data race and move level metering/decay into the audio path

- **Priority:** Priority 3; addresses audit M-03, M-04, suspected S-01.
- **Description:** Unsynchronized `m_apps`/node list access between main-thread `onNodes`/`reconcile` and mixer-thread `mixFrames` is a data race. Live bus levels decay on a 100 ms main-thread `QTimer`, making silence timing dependent on UI-thread stalls; `audio_routing` times out under load while decoded routing is correct.
- **Affected components:** `src/audio/AudioEngine.cpp/.h`, `src/audio/AudioBus` (in `AudioEngine.h`), possibly `src/audio/MicProcessor` context, `tests/audio_integration.py`.
- **Dependencies:** Coordinate with P3-01 (AudioEngine). Can be combined or done before; P3-01's blocking removal reduces trigger frequency but does not replace the concurrency fix.
- **Suggested implementation:**
  1. Protect node/app/sink/source snapshots accessed by `mixFrames` and `reconcile` with a dedicated mutex or immutable shared snapshot (e.g., atomic `std::shared_ptr<const NodeSnapshot>` published by `onNodes`, read once at the start of `mixFrames`/`reconcile`). Do not hold locks across PipeWire calls or blocking operations; keep existing `m_channelsMutex` usage consistent.
  2. Replace main-thread `QTimer` level decay with decay computed in the mixer thread using actual mixed frames/sample time (or a monotonic timestamp-based decay applied atomically when reading/publishing meters), so levels fall deterministically when sources stop regardless of UI stalls. Keep thread-safe atomic/metring API for readers.
  3. Keep UI update timer only for reading/publishing already-decayed values; do not let meter correctness depend on UI-thread scheduling.
  4. Consider stress instrumentation: record/assert the peak-to-silence decay time in audio frames or expose timestamps for diagnosis.
  5. Re-evaluate `tests/audio_integration.py` wait helpers: keep decoded-audio assertions as routing truth; make silence waits allow deterministic decay and generous timeout only for capture/link setup, not to hide a race. Do not weaken routing checks.
- **Testing requirements:**
  - Run `audio_routing` repeatedly (e.g., 5–10 iterations) under simulated CPU/load and slow main thread; must pass consistently.
  - Add/execute a ThreadSanitizer or stress test if the build supports it (at minimum concurrent node churn test while recording/mixing).
  - Unit tests for meter decay timing using audio-block time, and existing `tst_audio` MicProcessor tests pass.
  - Verify decoding of recording/streaming tracks still proves independent mixes and no duplicate/feedback audio.

### P3-03 — Make automatic profile restore deterministic

- **Priority:** Priority 3; addresses audit M-05 and suspected S-02.
- **Description:** `phase7_integration` intermittently times out waiting for the previous profile to restore after a game closes following a deferred automatic profile switch. Standalone passes; full-suite failure points to timing/order dependence between pending profile restore and recorder finalization/state polling.
- **Affected components:** `src/app/AppControllerProfiles.cpp`, `src/app/AppController.cpp` (recording stop/profile pending logic), game detection timer/callback (`refreshRunningApplications`, `VrManager` signals), `tests/phase7_integration.py`.
- **Dependencies:** Benefits from P3-01/P3-02 deterministic event-loop behavior but must be fixed independently. Coordinate if P2-01 moves engine ownership.
- **Suggested implementation:**
  1. Inspect the pending restore state machine: identify all triggers (game stopped event, `list_detected_games`, timer poll, recorder stop completion). Centralize "apply pending profile" in one idempotent function called on relevant state transitions; remove reliance on arbitrary timer/poll ordering.
  2. Track explicit profile-switch provenance (pre-game active profile, deferred target, game session), and restore immediately when the running game list becomes empty and outputs are in a safe state. Emit `profileChanged`/`activeProfileChanged` events so API clients/tests can observe transitions; ensure `get_active_profile` reads the updated engine state synchronously.
  3. Ensure recorder stop finalization completes pending state updates before/with emitting stopped, with no stale pending timer overwriting the restored profile. Add structured log lines for profile transitions (applied, deferred, restored, cancelled) with reasons.
  4. In `phase7_integration`, replace polling timeouts where possible with event/condition waits triggered by profile state changes while retaining bounded timeout; add a regression test that repeatedly/stress runs deferred-switch -> stop -> game close (including under load) and asserts previous profile restore.
- **Testing requirements:**
  - Repeat `phase7_integration` and `phase7_unit` multiple times (including under CPU load or with full CTest) with zero failures.
  - Add unit tests for the restore state machine (deferred switch, cancel, recording stop ordering, game close before/after stop).
  - Confirm unrelated settings/credentials are preserved after restore.

### P3-04 — Read benchmark statistics after stopping/flushing outputs

- **Priority:** Priority 3; addresses audit M-06.
- **Description:** `runBenchmark()` captures recorder/streamer stats before calling `stop()` and computes FPS/file size from those pre-flush values, causing intermittent zero-frame/low-frame benchmark failures (observed earlier with software x264).
- **Affected components:** `src/app/AppControllerPerformance.cpp` (`runBenchmark`), `src/output/MediaSession.cpp/.h` (stats access if needed), `tests/phase7_sustained.py`/benchmark tests.
- **Dependencies:** None; independent small fix.
- **Suggested implementation:**
  1. Record `outputPath()` and any needed identifiers before stop; stop the recorder and streamer (so encoders/muxers flush and final stats/packets are finalized), and only then read final statistics (`recorder.stats()`, `streamer->stats()`, encoded frames, bytes, dropped counts, file size) and probe the file. If duration/sampling needs live values during the run, collect periodic samples separately and use final values after stop for totals/FPS.
  2. Ensure stop order cannot race with streamer using shared capture/audio (stop streamer/recorder before capture/audio as already done) and preserve error collection from both.
  3. Add a short (<=1 s) software x264 benchmark repeated several times in tests; assert `average_fps > 0` and valid file probes even with lookahead enabled.
  4. Verify temp benchmark files/directories are cleaned up and failures still return structured errors.
- **Testing requirements:**
  - Run benchmark tests (`phase7_integration` benchmark section and `phase7_sustained`) repeatedly including software x264 1080p60 1-second output benchmark; all must produce frames and valid files.
  - Confirm simultaneous benchmark stats remain accurate and no deadlock occurs stopping streamer before capture/audio.

### P3-05 — Add PipeWire daemon restart/recovery handling and test

- **Priority:** Priority 3; addresses matrix A17 reliability gap.
- **Description:** Device loss within a running PipeWire daemon is handled with warnings, but a full PipeWire/wireplumber restart is untested and the audio monitor/stream capture paths do not appear to rebuild connections automatically. Add explicit error handling/reconnect policy and verify behavior.
- **Affected components:** `src/audio/AudioEngine.cpp` (Monitor core error callback, registry reconnect), `src/audio/PipeWireAudioSource.cpp`, `src/capture/PipeWireVideo.cpp`, `src/capture/CaptureEngine.cpp`, `src/app/AppController.cpp`, tests.
- **Dependencies:** Coordinate with P3-01/P3-02 in AudioEngine and P2-01 if shared engine owns lifecycle. Builds on real PipeWire test harness in `audio_routing`/`stream_integration`/`output_integration`.
- **Suggested implementation:**
  1. Define desired policy: audio monitor reconnects automatically with bounded backoff and refreshes nodes/defaults; active recording/streaming capture streams report a clear error if the PipeWire daemon dies and either auto-reconnect preserving the output (preferred if muxer can continue) or stop cleanly without corrupting recording and allow manual restart; recovery must never silently mix dead/duplicate streams.
  2. Implement monitor reconnect/destroy/recreate safely (ensure thread/PipeWire cleanup, no leaks), and WirePlumber/PipeWire service restart detection.
  3. For capture stream errors, surface meaningful error kind `pipewire`/`capture`, finalize MKV gracefully, isolate recording vs streaming failures, and add a controlled test hook if simulating daemon restart on the live system is unsafe during automated tests (e.g., destroy/restart a private test PipeWire instance or simulated disconnect hook).
  4. Do not change system PipeWire configuration during tests; use an isolated test instance or deterministic error injection.
- **Testing requirements:**
  - Integration test with an isolated PipeWire instance or deterministic disconnect/restart hook: verify monitor reconnects, app/device list refreshes, routing still works after restart, recording finalizes validly or resumes per policy, and no crash/leak occurs.
  - Verify existing disconnect tests (mic/output virtual nodes) still pass.
  - Document observed behavior and any manual-retry limitation in audit-facing docs.

---

## Priority 4 — Incomplete features

Features planned or implied but not fully implemented or not verified live.

### P4-01 — Live portal, KDE overlay, global-hotkey, and VR/WiVRn validation

- **Priority:** Priority 4 (incomplete verification/real-environment integration).
- **Description:** Most core code exists, but key user journeys were not verified live: real XDG portal desktop/window capture, KDE LayerShell overlay above fullscreen games, KWin capture exclusion, real KGlobalAccel presses, multi-monitor/fractional scaling, overlay visual rendering and overhead, physical Quest 3S/WiVRn headset/game/mirror/audio capture. Automated tests mostly stop at test pattern, simulated VR state, and fake overlay IPC.
- **Affected components:** `PortalScreencast`, `CaptureEngine`, `OverlayWindow`, `Overlay.qml`, `KWinCaptureRule`, `GlobalShortcuts`, `OverlayIpc`, `VrManager`, `VrWindowProbe`, `AppControllerVr*`, tests/docs.
- **Dependencies:** P2-01 for realistic GUI+MCP shared-engine overlay tests; P3-01/P3-02 for stable audio/timing. Live hardware access on the reference machine is required.
- **Suggested implementation:**
  1. Create a live manual/integration validation checklist and, where feasible, safe automated tests: launch GUI offscreen with a deterministic portal/test source, or use a nested/test harness; capture real monitor/window via portal once with user approval; decode resulting MKV to verify non-test frames.
  2. Verify overlay with a real fullscreen test window on KDE Wayland: layer-shell layer, Escape/hotkey behavior, click controls, display targeting on each monitor, fractional scaling, KWin hide-from-capture during recording, cleanup on exit. Measure overlay idle/active GPU/CPU overhead and document numbers.
  3. Test real KGlobalAccel shortcut registration/conflict/persistence and presses outside/inside fullscreen apps.
  4. With physical Quest 3S + WiVRn: test runtime detection, headset connect/disconnect, VR game detection, mirror window listing/selection, portal capture of mirror window, VR audio routing, VR streaming and direct-mode rejection. Keep `NEBULA_TEST_VR_STATE_FILE` tests as deterministic CI and record live results separately; do not claim live hardware verified until the test is actually run.
  5. Add real GUI overlay IPC test (offscreen GUI + MCP process) after P2-01.
- **Testing requirements:**
  - Manual test report/log with exact commands/settings and decoded output proof for portal/mirror capture; automated additions for feasible offscreen paths (e.g., real GUI overlay IPC, test-pattern screenshot, shortcut conflict unit test).
  - Overlay performance numbers under idle/recording/fullscreen conditions; ensure no regressions.
  - Update audit/remediation status only with observed results.

### P4-02 — AMD/Intel hardware encoding and telemetry (or explicitly narrow claims)

- **Priority:** Priority 4.
- **Description:** Only NVIDIA NVENC and CPU x264/x265 are wired for encoding; VA-API is probe-only; AMD AMF and Intel QSV are absent; GPU telemetry is NVIDIA-only. Either implement an initial non-NVIDIA hardware path + telemetry with hardware testing, or make probe-only status and docs/UI consistently truthful (P2-05 is the minimum).
- **Affected components:** `src/encode/HardwareCaps.*`, `VideoEncoder.cpp`, `StreamSupport.cpp`, `SystemMonitor`, `AppControllerPerformance`, UI capability/performance pages, docs/packaging optional deps, tests.
- **Dependencies:** P2-05 (capability truth); hardware access for validation; P4-01 if extensive live validation.
- **Suggested implementation:**
  1. Decide supported scope: recommended initial step is to implement VA-API hardware encode via FFmpeg hwdevice/hwframe/sws upload path for H.264/HEVC if FFmpeg/VAAPI is available (with optional probe test), and add AMD/Intel GPU telemetry via sysfs/amdgpu or vendor tools only when reliable. If not implementing now, remove VA-API from usable encoder lists/summary and label probe data explicitly as unsupported for encoding; document AMF/QSV/GPU telemetry as unimplemented.
  2. Ensure encoder option mapping, bitrate/preset/10-bit/4K validation are codec/vendor-tailored and tests skip or report cleanly on unsupported hardware.
  3. Add dependency/probe docs and honest error messages when hardware path is unavailable.
- **Testing requirements:**
  - If implemented: encode/decode tests for H.264 and HEVC on AMD and Intel hardware, capability validation tests, simultaneous record+stream benchmark; otherwise synthetic capability tests from P2-05 plus documentation/UI verification.
  - Verify no NVIDIA behavior regression.

### P4-03 — VR direct capture decision and VR hardware follow-through

- **Priority:** Priority 4.
- **Description:** Direct OpenXR eye-buffer/stereo capture and in-headset VR overlay are explicitly not implemented. Current documented limitation is honest. Decide whether direct capture is on the roadmap; if yes, prototype using compositor/runtime-appropriate APIs and validate on WiVRn, otherwise keep the unsupported status prominent and avoid UI impressions to the contrary.
- **Affected components:** `src/vr/*`, docs/PHASE6, UI VR page, MCP sources/tools.
- **Dependencies:** P4-01 live VR validation; hardware/runtime engineering effort.
- **Suggested implementation:**
  1. Keep rejection paths and clear wording for direct/stereo modes and overlay.
  2. If pursuing, scope a Vulkan/OpenXR layer or runtime-supported mirror capture approach separately, with documented limitations and explicit runtime compatibility; do not fake buffers or label mirror capture as direct.
  3. Otherwise finish live mirror capture validation (P4-01) and mark direct capture permanently out of scope in docs.
- **Testing requirements:** If implemented, real headset/runtime tests with frame validation and failure modes; if not, regression tests for unsupported rejection and docs accuracy.

### P4-04 — Implement Streamable HTTP MCP transport (only if remote/non-STDIO clients are required)

- **Priority:** Priority 4.
- **Description:** MCP is STDIO-only; no HTTP/SSE, HTTP auth, Origin validation, or network bind exists. For Freebuff/local desktop, STDIO is sufficient and safest; only add HTTP if a real client requirement exists.
- **Affected components:** `src/mcp/McpServer.*`, `src/main.cpp`, `docs/MCP.md`, packaging, tests.
- **Dependencies:** P2-01 (single engine/client model), P2-03 (schema validation); security review.
- **Suggested implementation:** If needed, add a loopback-only Streamable HTTP endpoint with strict Origin/Host validation, authentication token file with 0600 permissions, no wildcard CORS, request size/time limits, per-client permission limits, and multi-client state tracking. If not needed, document STDIO as intentional and keep no network listener.
- **Testing requirements:** HTTP handshake/tool/resource tests, auth rejection, Origin rejection, request-size limiting, concurrent client tests, no regression to STDIO. If not implemented, keep documentation explicit.

### P4-05 — Tray/background mode and desktop notifications (or remove dead setting/docs)

- **Priority:** Priority 4.
- **Description:** `showTrayIcon` is persisted but no tray exists; closing the GUI exits; docs mention a tray; no desktop notifications exist, so failures while minimized/unfocused are easily missed. Implement a coherent background strategy or remove the dead setting and correct docs/UI.
- **Affected components:** `src/config/Config.*`, `src/app/AppControllerProfiles.cpp`, `src/qml/Main.qml`, `src/qml/Settings.qml`, new tray/notification code if implemented, `docs/OVERLAY.md`, `docs/ARCHITECTURE.md`.
- **Dependencies:** P2-01 may provide a background engine service; if engine service owns recording, closing GUI could leave outputs running with a tray indicator. If no background engine, make close behavior explicit.
- **Suggested implementation:**
  1. Decide product behavior. Preferred coherent option with P2-01: engine service keeps recording/streaming alive independently; tray icon (`QSystemTrayIcon`/StatusNotifier) shows status and controls show/quit; closing main window hides to tray only when configured, with clear quit action that stops outputs safely. Send desktop notifications via `org.freedesktop.Notifications` for start/stop/errors (respecting user setting).
  2. If background mode is out of scope: remove/deprecate `showTrayIcon` via settings migration, remove tray references from docs, relabel Settings overlay toggle to accurately describe enabling/preparing the overlay; add an in-app error banner/history so failures remain visible when window restored.
  3. Clarify cleanup preference: either implement an explicit cleanup action or remove inert preference (small related config cleanup).
- **Testing requirements:**
  - If implemented: offscreen tests for tray/notification availability fallback, close-to-tray only when settings/engine policy allow, quit stops outputs safely and saves state; manual KDE tray/notification test.
  - If removed: config migration tests ensure old `show_tray_icon` ignored without error; docs/QML static check passes; QML lint clean.

### P4-06 — Instant Replay: implement or remove placeholder

- **Priority:** Priority 4.
- **Description:** Instant Replay is not implemented; the overlay card says so, and `toggle_replay` exists in shortcut config but reports "not implemented." Keeping a configurable empty shortcut/card is unfinished surface.
- **Affected components:** `src/qml/Overlay.qml`, `src/config/Config.h/.cpp` (`OverlaySettings::toggleReplay`), `src/overlay/GlobalShortcuts.cpp`, `src/app/AppController.cpp` shortcut handlers, `src/control/ControlTools.cpp` overlay tools/schema, docs/OVERLAY.md, tests.
- **Dependencies:** None for removal; implementation needs ring-buffer recording architecture and storage policy (larger project).
- **Suggested implementation:**
  1. Unless implementation is planned soon, remove `toggle_replay` from active shortcut IDs/default handling/setters/MCP enums or reject it consistently; keep UI card hidden or clearly informational (no editable shortcut). Migrate settings by dropping/handling legacy key gracefully.
  2. If implementing, design a bounded memory/disk replay buffer (separate encoder/session lifecycle, safe disk/memory limits, hotkey save), update profiles/MCP/UI and docs with real tests. Do not half-wire a fake button.
- **Testing requirements:** Removal: tests assert no settable placeholder shortcut, overlay functions without replay card, config migration handles old values. Implementation: end-to-end save-buffer test with real encode, limits, failure isolation.

### P4-07 — Add coverage for rotation, mixed encoders, HEVC/RTMPS/software streaming, and screenshot

- **Priority:** Priority 4.
- **Description:** Several implemented features lack dedicated automated verification: file rotation (`_partN.mkv`), simultaneous NVENC+x264, HEVC/software/RTMPS streaming, screenshot capture, input monitoring. Add tests so claims are backed by execution.
- **Affected components:** `tests/tst_recorder.cpp`, `tests/output_integration.py`, `tests/stream_integration.py`, `tests/mcp_client.py`, test helpers (local TLS RTMP fixture), `src/app/AppController.cpp` (screenshot), `src/audio/AudioEngine.cpp` (monitor).
- **Dependencies:** P3-04 for benchmark stability; P3-05 for isolated PipeWire instance if restart tests need it.
- **Suggested implementation:**
  1. Rotation test: set tiny `maxFileSizeMb`, record enough test-pattern data to trigger `_part2.mkv`, verify both files probe valid, stats `parts`, and recovery/rename/list behavior.
  2. Mixed encoders: simultaneous recording with NVENC + streaming with x264 (or vice versa) to localhost, verify both decode and stats/FPS.
  3. Streaming: forced x264 local RTMP test; HEVC custom destination test if FLV listener supports it; local TLS RTMP/RTMPS publish test fixture or explicitly document TLS not supported for publish; assert failure clearly.
  4. Screenshot: run app with test-pattern/source, trigger `takeScreenshot`, verify PNG exists/decodes; MCP/overlay if exposed.
  5. Input monitor: test `micMonitor` path with virtual mic and a sink capture if feasible, or document manual verification clearly.
- **Testing requirements:** New tests pass in full CTest and headless environment without user devices; no public network; tests clean up temp files.

### P4-08 — Design/backlog decision for HDR, chroma, zero-copy pipeline

- **Priority:** Priority 4.
- **Description:** HDR capture/metadata, 4:2:2/4:4:4, and zero-copy GPU/DMA-BUF capture→encode are absent. They are performance/quality features, not current regressions.
- **Affected components:** Capture/encoder pipeline design, docs/limitations, capability/UI reporting.
- **Dependencies:** P4-02 for hardware encoding path; architecture work.
- **Suggested implementation:** Keep explicit limitations in docs/UI; if prioritized, implement incrementally: color-range/pixel-format verification first (V07/V09 tests), then hardware frames/DMA-BUF upload path, then HDR metadata. Do not advertise unsupported formats.
- **Testing requirements:** For any added path, decoded metadata/pixel-format assertions and performance measurements; otherwise documentation and capability-flag tests remain accurate.

---

## Priority 5 — Polish

Minor UI improvements, documentation, quality-of-life, observability, and test hygiene.

### P5-01 — Fix undefined QML property and add App-symbol/Smoke checks

- **Priority:** Priority 5; addresses audit L-01 / G04.
- **Description:** `Performance.qml:265` uses `App.recordingEncoderLag`, which is not exposed by `AppController`, causing a runtime binding error/empty hint while recording.
- **Affected components:** `src/app/AppController.h/.cpp`, `src/app/AppControllerPerformance.cpp`, `src/qml/Performance.qml`, test tooling.
- **Dependencies:** None.
- **Suggested implementation:** Expose `Q_PROPERTY(int recordingEncoderLag READ recordingEncoderLag NOTIFY statsChanged)` backed by the recording `MediaSession::Stats::encoderLagFrames` (or derive from existing snapshot property), update it in the stats update path, reset to 0 on stop. Add a lightweight CI check that extracts `App.<identifier>` references from QML and compares against `AppController` Q_PROPERTY/Q_INVOKABLE/QObject signals (the static audit script that found this bug can be adapted), or an offscreen `QQmlEngine`/QML smoke test that fails on unknown context property warnings.
- **Testing requirements:** Offscreen load of Performance.qml with a recording state (or QML engine warning check) produces no unknown-property warning; lag value matches stats in a test; `qmllint` and build still clean.

### P5-02 — Harden MCP action log and cap STDIO message size

- **Priority:** Priority 5; addresses audit L-05, L-06.
- **Description:** Action log file is opened before 0600 chmod and grows without bound; STDIO input buffer has no max line size.
- **Affected components:** `src/mcp/McpServer.cpp/.h` (`logAction`, `readStdin`), docs, tests.
- **Dependencies:** P2-03/P2-04 if audit/approval logging changes; otherwise independent.
- **Suggested implementation:** Create state dir with 0700 if needed, open log safely with 0600 permissions (check not symlink/regular file; use OS open flags or verify/QFile options) and rotate/truncate by size/age; keep in-memory last-100 behavior. In `readStdin`, enforce a maximum line/buffer size (e.g., 4–16 MiB configurable constant), discard oversized input, and return JSON-RPC error/close per policy. Add tests.
- **Testing requirements:** Unit/integration tests: log file mode is 0600 immediately, rotation at threshold preserves recent entries, symlink/pre-existing permissions rejected or repaired; oversized line rejected without unbounded memory growth; normal MCP test still passes.

### P5-03 — Correct CPU metric labeling and stale documentation

- **Priority:** Priority 5; addresses audit L-04, L-08.
- **Description:** CPU is system-wide `/proc/stat` but docs call it "whole-process"; Phase 7 docs claim 16/16 passes and overlay docs reference a tray that does not exist. These mislead users and performance interpretation.
- **Affected components:** `src/core/Core.cpp`, `src/monitor/SystemMonitor.*`, `src/app/AppControllerPerformance.cpp`, UI labels, `docs/PHASE7.md`, `docs/OVERLAY.md`, `docs/DEPENDENCIES.md`, `docs/MCP.md` (field naming if changed), audit docs if needed.
- **Dependencies:** P3-01 for measurement stability; P4-05 for tray decision. Documentation edits should wait until the behavior changes from earlier priorities are known.
- **Suggested implementation:**
  1. Either add a process CPU% metric (read `/proc/<pid>/stat` deltas) and use/expose it for per-process claims, or rename/label the existing metric `system_cpu_percent` consistently in MCP/UI/docs and adjust feasibility/benchmark language. Prefer exposing both with clear names; update tests expecting fields compatibly (consider aliases/migration).
  2. Correct PHASE7 claims about test pass count/time and CPU semantics (do not falsify history; state current results), remove tray references or point to implemented behavior per P4-05, and update any stale feature claims identified by audit (auto cleanup preference notes are already honest).
  3. Update `docs/MCP.md` resource/field descriptions and UI tooltips to match metric names.
- **Testing requirements:** Field/name tests updated; unit test for process CPU calculation if added; docs link/command check; no user-facing field loses backward compatibility unintentionally (document if renamed).

### P5-04 — Close MCP test coverage gaps and add schema/screenshot tests

- **Priority:** Priority 5; addresses audit L-07 and incomplete test coverage.
- **Description:** Ten MCP tools are only listed in test name sets; `get_mcp_status` has no literal test reference; several features lack dedicated tests (see P4-07). Add real behavior/error tests.
- **Affected components:** `tests/mcp_client.py`, `tests/output_integration.py`, `tests/vr_integration.py`, `tests/phase7_integration.py`.
- **Dependencies:** P2-03 (output schemas/tests), P2-05 (capability tests), P2-01 (live GUI overlay tests if needed), P4-07.
- **Suggested implementation:**
  1. Invoke and assert state/effect for: `get_stream_encoder_capabilities`, `list_sources`, `remove_source`, `update_source`, `set_source_enabled`, `remove_profile_assignment`, `hide_overlay`, `set_global_shortcut`, `reset_global_shortcut`, `set_overlay_monitor`, `get_mcp_status` — using real headless paths and the fake/real overlay IPC where appropriate (keep test assertions meaningful; do not simply remove them from REQUIRED_TOOLS).
  2. Add negative tests for representative schema violations, read-only/controlled/full boundaries, subscription validation and overlay-unavailable behavior.
  3. Add screenshot, rotation, streaming/input-monitoring tests per P4-07.
  4. Ensure flaky timing tests use event-driven waits where practical and run repeated/stress jobs in CI once available.
- **Testing requirements:** All new tests pass in full CTest; coverage inventory regenerated shows 0 tools listed-only; test count/status documented in a future verification run.

### P5-05 — UI polish and accessibility/consistency review after functional fixes

- **Priority:** Priority 5 (broad UI/UX suggestions; not a redesign).
- **Description:** Automated audit could not visually review scaling, tooltips, loading indicators, status labels, or consistency. Known static issues: misleading "background" overlay description (L-04), undefined lag hint (L-01), placeholder replay card (P4-06), and docs/UI cleanup of cleanup preference/tray. This task covers a focused visual/UX QA pass once functional outcomes are decided.
- **Affected components:** `src/qml/*.qml`, `src/app/AppController.h`, docs.
- **Dependencies:** P4-05/P4-06 outcomes, P5-01, P5-03.
- **Suggested implementation:** Review every page at small/large window sizes and fractional scaling on KDE Wayland; verify recording vs streaming separation labels; check tooltips for icon-only controls; check loading/error states for async operations introduced in P3-01; remove duplicate/dead setting UI; add QML accessibility names where missing. Keep changes minimal and consistent with existing visual style.
- **Testing requirements:** `qmllint` clean; offscreen QML smoke tests; manual screenshot/visual verification at 100%, 125%, 150% scaling and at least two window sizes; document what was visually verified.

---

## Plan completion criteria

1. Priority 1 and Priority 2 tasks completed with tests; no arbitrary file deletion through recording tools; MCP attaches to the real application; streaming prompt cannot auto-broadcast; schemas validated; VA-API reporting truthful.
2. Full CTest is deterministically green (including repeated runs of previously flaky `audio_routing`, `phase7_integration`, and software x264 benchmark) with no timing-based failures hidden by loosened assertions.
3. Priority 3 fixes verified by targeted tests/stress runs; no main-thread blocking helper stalls, no AudioEngine data race, deterministic profile restore, correct benchmark stats.
4. Priority 4 scope decisions documented; feasible tests added; real-hardware live validation recorded honestly before any VERIFIED claim.
5. Documentation (`docs/MCP.md`, `docs/ARCHITECTURE.md`, `docs/PHASE7.md`, `docs/OVERLAY.md`, etc.) and generated audit docs (`docs/audits/mcp-inventory.md`) updated to match implemented behavior. No audit finding is closed without recorded evidence.

Do not start implementation until the audit report and this plan are reviewed and approved.
