# Nebula — P2 Remediation Report

- **Date:** 2026-12-15
- **Scope:** P1 recording-deletion protections preserved; P2-01 through P2-05 implemented and verified. P3-P5 not started.
- **Companion docs:** [Full audit](full-application-audit.md), [remediation plan](remediation-plan.md), [MCP inventory](mcp-inventory.md), [MCP guide](../MCP.md).

## Results by task

| Task | Finding | Implementation | Verification |
|---|---|---|---|
| P1-01 (preserved/regression-tested) | H-03 | `delete_recording` accepts only regular, media-valid recordings directly inside the recordings folder; rejects ordinary files, symlinks, directories, journals and the active recording, and re-checks identity before unlink. Directory changes require `full` permission and host approval; profile activation and `reset_all_settings` cannot bypass the checks. | `tests/p2_integration.py`: ordinary file rejected and intact; symlink rejected and outside target intact; denied approval leaves file; approved deletion removes only the recognized recording and unrelated files remain. |
| P2-01 | H-01 | One authoritative engine per user session. The GUI, or the first headless `nebula mcp`, hosts `EngineIpc` on `$XDG_RUNTIME_DIR/nebula-engine-<uid>.sock` with mode 0600, same-UID `SO_PEERCRED` check and versioned handshake. Other MCP processes are STDIO bridges with per-session permissions/trusted flag. Closing a bridge does not stop active outputs. Stale sockets are recovered. | `tests/p2_integration.py`: second MCP attaches and sees shared state; retains its own permissions; closing bridge keeps recording; GUI `--demo` hosts engine and MCP attaches; overlay IPC stays after MCP closes; stale socket from terminated GUI recovers. |
| P2-02 | H-02, L-03 | `prepare_streaming` stops before live and requires explicit user authorization; no automatic `start_streaming` instruction. All prompt arguments are declared and validated; invalid or unknown arguments return JSON-RPC `-32602`. | `tests/p2_integration.py` prompt list/get checks and invalid-argument assertions. |
| P2-03 | M-01, M-09, L-02 | `Control::invoke` validates all tool arguments against declared input schemas before dispatch (unknown keys, required fields, types, integers, enums, ranges, string/array limits). Exactly 202 unique tools; duplicate streaming-audio registrations removed. 24 prioritized read tools declare `outputSchema`, matched to real responses. `resources/subscribe` rejects unknown URIs, caps subscriptions and emits updates only for subscribed URIs in the changed topic. | `tests/tst_p2.cpp` (schema validator and pure contract tests); `tests/p2_integration.py` (202 unique tools, real-response output-schema validation, invalid arguments, unknown subscription rejection, targeted notification test). |
| P2-04 | M-08 | Default MCP config/installer uses `controlled`; `--full`, `--permissions`, `NEBULA_MCP_PERMISSIONS` are explicit opt-ins; backup preserved once, mode 0600. Sensitive actions require host approval through the overlay approval bridge or GUI; denied/unavailable approval changes nothing. `--trusted` allows only localhost/disposable-temp operations; public broadcasts always require interactive approval. Automated Testing Mode uses a user-created mode-0600 JSON authorization, validated strictly (malformed, insecure, symlink, expired fail closed), scoped to operations/temp dirs and expiring. Host runner `tests/automated_session.py` creates and removes a short-lived scoped file and writes a report. | `tests/p2_integration.py`: controlled default and installer opt-in/backup/mode/permissions; approval approve/deny; public stream refused without broadcast; trusted/test-auth cannot bypass public or out-of-scope actions; destination changes guarded; automated-session runner scoped auth/report/cleanup. `tests/mcp_client.py`, `tests/stream_integration.py` pass under CTest. |
| P2-05 | M-07 | VA-API remains diagnostic only: capability output marks `usable_for_encoding: false`; hardware validation accepts only implemented encoders (NVENC and CPU x264/x265), so VA-API-only probes do not satisfy hardware requests. | `tests/tst_stream.cpp`: 13 passed (including synthetic NVIDIA, VA-API-only and CPU-only capability sets). |

## Commands and observed results

These are the commands run during this remediation. Re-run them on the target machine to reproduce.

| Check | Command | Observed result |
|---|---|---|
| Debug build | `cmake --build build -j4` | PASS, exit 0; installed to `~/.local/bin/nebula` |
| Release build | `cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DNEBULA_BUILD_TESTS=OFF -DNEBULA_INSTALL_LOCAL=OFF && cmake --build build-release -j4` | PASS, exit 0; `build-release/nebula` 15 MB |
| P2 pure unit tests | `./build/tests/tst_p2` | 7 passed, 0 failed |
| P2 integration | `timeout 260 python3 tests/p2_integration.py --bin ./build/nebula` | PASS, 66 PASS lines, `ALL P2 INTEGRATION TESTS PASSED` |
| Focused CTest | `ctest --test-dir build -R '^(p2_contracts|p2_integration|mcp|stream_integration)$' --output-on-failure` | 4/4 passed (57.71 s) |
| Full CTest | `ctest --test-dir build --output-on-failure -j1` | 18/18 passed (298.69 s), including all unit, MCP, audio, stream, output, VR, phase7 and P2 tests |
| Release capability probe | `QT_QPA_PLATFORM=offscreen ./build-release/nebula --probe` | PASS; NVENC H.264/HEVC/10-bit/4K120, x264, x265; no VA-API claimed as usable |
| QML lint | `cd src/qml && qmllint -I . *.qml` | PASS, exit 0, no diagnostics |
| Documentation consistency | `python3 docs/audits/verify-audit-docs.py` | PASS: 23 sections, 181 matrix rows, 20 issues, 24 plan tasks, 202 unique tools, 24 output schemas, 56 resources, 5 prompts |

Full CTest initially exposed three regressions from the new central schema validation (`set_vr_capture_settings` crop/aspect arguments, numeric `audio_sample_rate`, and the `profile` alias for profile tools). All three were fixed in the schemas, not by weakening tests. `phase7_integration` also needed an isolated runtime directory for its invalid-config child process because two processes with the same runtime directory now correctly share one engine; and `reset_all_settings` now preserves the current recordings folder so a reset cannot change the deletion scope. With those fixes the full 18-test suite passes.

## Remaining limits and honest notes

- Public RTMP publishing is not tested with a real service and must not be used for automated tests; all streaming tests use localhost RTMP listeners and synthetic PipeWire sources.
- Automated Testing Mode is a host-created file contract, not a cryptographic attestation of the originating process; it is scoped to temporary directories and localhost destinations, expires, and never authorizes public broadcasts or production credentials.
- The 24 output schemas cover prioritized read tools; the other tools still return `structuredContent` without `outputSchema`, and clients should inspect those at runtime.
- Approval dialogs require the desktop app (or the test approval bridge in isolated tests); a headless engine without either fails closed after the approval wait, returning `approval_unavailable`. A headless request for a non-temp path or public broadcast does not start anything.
- `reset_all_settings` deliberately keeps the current recordings folder; changing the folder stays in `set_recording_directory`/`set_recording_settings`, behind full permission, confirmation and approval.
- GUI approval dialog interaction was verified through the real overlay IPC approval bridge in tests, not by automated clicking of the QML dialog. The dialog code path was built and QML-linted; visual appearance was not reviewed.
- P3, P4 and P5 work was not started.
