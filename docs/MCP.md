# Nebula MCP control

Nebula has a built-in Model Context Protocol server. Freebuff (or any MCP client)
can inspect the recorder and operate the real capture, audio, encoder, recording,
streaming and VR engine. There is no separate recording logic for MCP: the server
calls the same `AppController`, `MediaSession`, `AudioEngine` and `CaptureEngine`
objects as the QML interface.

```
Qt6 / QML interface          Freebuff / MCP client
          \                       /
           \                     /
            +--- Control API ----+
                     |
             AppController (the single engine)
             Capture / Audio / Video / VR / Profiles / Diagnostics
```

The MCP server runs in the same binary with `nebula mcp`, so it needs no window and
works with the GUI closed or minimised. There is one authoritative `AppController`
engine per user session:

- If the Nebula desktop app is running, it owns the engine and a `QLocalServer` at
  `$XDG_RUNTIME_DIR/nebula-engine-<uid>.sock` (mode 0600, same-user `SO_PEERCRED`
  check, versioned handshake). `nebula mcp` attaches as a JSON-RPC STDIO bridge.
- If no engine is running, the first `nebula mcp` process becomes the authoritative
  headless engine and hosts the same socket; later `nebula mcp` processes attach to
  it. A second GUI process refuses to start while an engine is already running.
- Every MCP session has its own `Control` permission mode and trusted flag, even when
  several clients share the same engine. Closing a bridge does not stop an active
  recording or stream owned by the engine.
- GUI and MCP therefore see the same recording, streaming, audio, overlay, profiles
  and settings live. Stale sockets left by a killed process are detected and replaced
  on the next start.

The overlay tools still require a running desktop app (see [OVERLAY.md](OVERLAY.md));
when MCP runs inside the GUI they are handled in-process.

## Protocol and transport

- MCP revision `2025-11-25`, with `2025-06-18`, `2025-03-26` and `2024-11-05`
  negotiation for older clients.
- STDIO transport with newline-delimited JSON-RPC 2.0. This is the transport
  Freebuff uses for local servers.
- Tools, resources (including subscriptions), prompts, completion, logging,
  notifications and structured tool errors.
- STDIO only in this build. The deprecated HTTP+SSE transport is not implemented.
  Streamable HTTP with bearer authentication and Origin checks is left for a later
  release; it is not silently exposed.

### SDK choice

The wire protocol follows the official Model Context Protocol specification and
was checked against the published JSON schemas. The maintained C++ SDK that was
evaluated (QtMCP, `signal-slot/qtmcp`) uses a transport-plugin directory and a
static, process-wide resource registry. Nebula is installed as one self-contained
binary and runs many MCP sessions only as separate processes, so those two
constraints would add a second deployment artifact and a second source of truth for
resources. The transport/framing layer is therefore small and in-tree
(`src/mcp/McpServer.*`) while all behaviour lives in the shared `Control` API
(`src/control/Control.*`). The transport can be replaced without changing a tool.

## Start the server

```bash
nebula mcp --permissions controlled
```

The command does not open the recorder window. If no display is present it selects
the offscreen Qt platform automatically. For local automation over disposable temporary files and localhost test streams:

```bash
nebula mcp --permissions full --trusted
```

`--trusted` is not consent for public broadcasts, public credentials, or recording
mutations outside temporary test folders. Public streaming always needs explicit
interactive approval; automated headless runs must use a localhost RTMP destination or
a scoped Automated Testing Mode session (below).

| Option | Meaning |
|---|---|
| `--permissions read-only` | Inspect status, settings, devices, profiles and recordings. |
| `--permissions controlled` | The default. Start/stop recording and streaming, change safe settings and audio, manage scenes and profiles. |
| `--permissions full` | Also delete recognized recordings and profiles, change the recordings folder, import profiles and change credentials. |
| `--trusted` | Skip `confirm` for local automation and allow localhost/temp operations without a prompt. It never bypasses public-broadcast or production-recording approval. |

Permissions are fixed when the server starts and cannot be raised by a client.
To revoke access, stop the MCP process (disable the server in Freebuff, remove the
configuration, or end the process). The server also exits when its stdin closes.

## Freebuff configuration

Freebuff reads project MCP servers from `.agents/mcp.json` and user-wide servers
from `~/.agents/mcp.json`. This repository contains an example entry in
[`packaging/mcp-config.example.json`](../packaging/mcp-config.example.json):

```json
{
  "mcpServers": {
    "nebula": {
      "command": "/usr/local/bin/nebula",
      "args": ["mcp", "--permissions", "controlled"],
      "env": {
        "QT_QPA_PLATFORM": "offscreen"
      }
    }
  }
}
```

Use an absolute path for `command` (for example `~/.local/bin/nebula` expanded to
your home directory, or the path where you installed Nebula). Freebuff launched from
the desktop menu may not have `~/.local/bin` in `PATH`. Change the path if Nebula is
installed elsewhere.

For every project on the machine, copy the same object into
`~/.agents/mcp.json`, or merge it safely with:

```bash
packaging/install-mcp-config.sh
```

The script defaults to `--permissions controlled`, keeps other servers, writes a
`.bak` of the previous file once and sets mode 0600. Full permissions are an explicit
opt-in: `packaging/install-mcp-config.sh --full` (or `--permissions full` or
`NEBULA_MCP_PERMISSIONS=full`). Freebuff Desktop keeps its own approval state in `~/.freebuff/mcp.json`,
so the merged entry still has to be approved once:

1. Open **Integrations** in the left rail (between **Sites** and **Settings**), then
   choose **Custom**.
2. Select `nebula`. It shows **Needs approval**.
3. Choose **Review**, then **Run it and show me its tools**. Nothing starts before
   this step.
4. Choose the tools the agent may use, then choose **Enable**. `All` gives full
   control; `Safe only` hides the tools that change or delete things.

The status becomes **Connected**. If `nebula` does not appear, quit Freebuff
completely and start it again. If the server is connected but its tools are missing,
open the Nebula connector and press **Refresh**.

The tools appear with the prefix `nebula__`, for example
`nebula__get_app_status` and `nebula__start_recording`. The agent calls them through
`search_mcp_tools` and `call_mcp_tool`. The Freebuff CLI trusts servers from
`~/.agents`, so it needs no approval step.

Required environment variables: none. Optional:

| Variable | Use |
|---|---|
| `QT_QPA_PLATFORM=offscreen` | No window and no display needed. Recommended for Freebuff. |
| `XDG_CONFIG_HOME`, `XDG_STATE_HOME`, `XDG_DATA_HOME` | Use an isolated profile, for example in tests. |

When a launcher passes no `XDG_RUNTIME_DIR`, the server derives `/run/user/<uid>`
and the session bus address from the user id. A reduced environment (Freebuff starts
the server without `XDG_RUNTIME_DIR` or `DBUS_SESSION_BUS_ADDRESS`) therefore still
gets audio devices, application streams and the portal. An explicit value from the
launcher is never changed.

To verify the live connection, ask Freebuff to call these read-only tools in order:

| Call | Expected result |
|---|---|
| `nebula__get_app_status` | `"app": "Nebula"`, version `1.0.0`, and the configured permission mode (default `"controlled"`) |
| `nebula__get_encoder_capabilities` | `caps_ready: true` and the RTX 3060 NVENC encoders. Poll it if the first call returns false; the GPU probe takes about 2 s. |
| `nebula__get_recording_settings` | destination, codec, resolution and FPS |
| `nebula__get_mcp_status` | client name and permission mode |
| `nebula__list_recordings` | the files in the configured destination |

## Tools

Discovery returns 202 unique tools and 56 resources (including the server-owned
`mcp://clients` and `mcp://actions`). Every tool has an input schema validated by
`Control::invoke` before dispatch (`type`, `required`, `enum`, `additionalProperties`,
numeric bounds, item and length limits) and returns `invalid_argument` naming the
offending property. Prioritized read tools also declare `outputSchema`; real responses
are validated against them in `tests/p2_integration.py`. Tool names are unique (the
three duplicated streaming-audio registrations were removed). The main groups:

| Area | Tools |
|---|---|
| Recording | `start_recording`, `stop_recording`, `pause_recording`, `resume_recording`, `get_recording_status`, `get_recording_settings`, `set_recording_settings`, `get_recording_directory`, `set_recording_directory`, `estimate_recording_size`, `list_recordings`, `get_recording_info`, `rename_recording`, `delete_recording` |
| Streaming controls | `start_streaming`, `stop_streaming`, `get_stream_status`, `get_stream_health`, `get_stream_statistics`, `get_stream_connection_status` |
| Stream destinations | `list_stream_destinations`, `get_stream_destination`, `create_stream_destination`, `update_stream_destination`, `delete_stream_destination`, `set_active_stream_destination`, `test_stream_connection` |
| Stream video and settings | `get_stream_settings`, `set_stream_settings`, `get_stream_encoder_capabilities`, `set_stream_bitrate`, `set_stream_resolution`, `set_stream_fps`, `set_stream_codec`, `set_stream_bitrate_mode` |
| Stream audio | `get_streaming_audio_mix`, `set_streaming_audio_mix`, `set_stream_audio_source`, `set_stream_audio_volume`, `set_stream_audio_exclusions` |
| Stream diagnostics | `get_stream_network_status`, `get_stream_dropped_frames`, `get_stream_encoder_status`, `get_stream_errors` |
| Streaming presets | `list_stream_presets`, `apply_stream_preset`, `save_stream_preset`, `delete_stream_preset` |
| Audio devices | `list_audio_devices`, `get_audio_device`, `set_audio_input_device`, `set_audio_output_device`, `refresh_audio_devices` |
| Application audio | `list_audio_applications`, `get_application_audio`, `set_application_audio`, `set_application_volume`, `set_application_mute`, `set_audio_exclusions` |
| Audio mixers | `get_recording_audio_mix`, `set_recording_audio_mix`, `get_streaming_audio_mix`, `set_streaming_audio_mix`, `set_audio_source_volume`, `set_audio_source_enabled` |
| Microphone | `get_microphone_settings`, `set_microphone_settings`, `set_microphone_mute`, `set_microphone_gain`, plus legacy `set_microphone` |
| Audio tracks | `get_audio_tracks`, `set_audio_tracks`, `create_audio_track`, `delete_audio_track`, `assign_audio_source_to_track` |
| Audio status and settings | `get_audio_status`, `get_audio_levels`, `get_audio_routing`, `get_audio_diagnostics`, plus legacy `get_audio_settings`, `set_audio_settings` |
| Video | `get_video_settings`, `set_video_settings`, `get_encoder_capabilities`, `list_video_presets`, `set_video_preset`, `create_video_preset`, `update_video_preset`, `delete_video_preset` |
| VR status | `get_vr_status`, `get_vr_runtime`, `get_vr_session`, `get_vr_application`, `get_wivrn_status`, `get_headset_status` |
| VR capture | `list_vr_sources`, `get_vr_capture_source`, `set_vr_capture_source`, `get_vr_capture_settings`, `set_vr_capture_settings`, `start_vr_capture`, `stop_vr_capture`, `get_vr_capture_status`, `refresh_vr_sources`, plus legacy `set_vr_source`, `get_vr_settings`, `set_vr_settings` |
| VR profiles | `list_vr_profiles`, `get_vr_profile`, `create_vr_profile`, `update_vr_profile`, `delete_vr_profile`, `activate_vr_profile` |
| VR audio | `list_vr_audio_devices`, `get_vr_audio_settings`, `set_vr_audio_settings` |
| VR diagnostics | `get_vr_diagnostics`, `get_openxr_status`, `get_wivrn_diagnostics`, `get_vr_performance` |
| Sources and scenes | `list_sources`, `add_source`, `remove_source`, `update_source`, `set_source_enabled`, `list_scenes`, `set_active_scene` |
| Unified profiles | `list_profiles`, `get_profile`, `create_profile`, `update_profile`, `duplicate_profile`, `set_default_profile`, `delete_profile`, `activate_profile`, `export_profile`, `import_profile`, `get_active_profile` |
| Per-game switching | `assign_profile_to_application`, `remove_profile_assignment`, `list_running_applications`, `list_detected_games`, `get_game_profile`, `set_game_profile`, `get_auto_profile_switching`, `set_auto_profile_switching` |
| Performance | `get_performance_status`, `get_hardware_capabilities`, `get_encoder_capabilities`, `get_gpu_statistics`, `get_cpu_statistics`, `get_memory_statistics`, `get_recording_performance`, `get_streaming_performance`, `get_vr_performance`, `get_performance_recommendations`, `analyze_performance` |
| Optimization and benchmarks | `get_optimization_settings`, `set_optimization_settings`, `run_encoder_benchmark`, `run_capture_benchmark`, `run_output_benchmark`, `run_simultaneous_benchmark`, `get_benchmark_results` |
| Diagnostics and reset | `get_application_diagnostics`, `get_recent_errors`, `get_component_status`, `get_dependency_status`, `get_runtime_information`, `reset_settings_section`, `reset_all_settings` |
| Independent outputs (Phase 5) | `start_recording_and_streaming`, `get_output_status`, `get_output_statistics`, `get_resource_usage`, `get_encoder_status`, `get_output_profiles`, `set_recording_profile`, `set_streaming_profile`, `set_combined_profile`, `get_recording_errors`, `check_output_feasibility`, `get_output_diagnostics` |
| Status | `get_app_status`, `get_system_stats`, `get_capture_status`, `get_diagnostics`, `get_recent_errors`, `get_mcp_status` |
| Overlay and shortcuts | `show_overlay`, `hide_overlay`, `toggle_overlay`, `get_overlay_status`, `get_overlay_settings`, `set_overlay_settings`, `get_global_shortcuts`, `set_global_shortcut`, `reset_global_shortcut`, `get_overlay_monitor`, `set_overlay_monitor` |
| Overlay display | `list_displays`, `get_overlay_display`, `set_overlay_display`, `get_display_information`, `get_display_status`, `test_overlay_display`, `refresh_displays` |

Streaming destinations are validated before saving or starting: a custom destination
needs an `rtmp://` or `rtmps://` URL, YouTube and Twitch default to their RTMPS ingest
servers, and only a custom destination can opt in to Enhanced RTMP HEVC
(`supports_hevc: true`). Saving, replacing or clearing a stream key needs full
permission and `confirm=true`; keys are stored in the system keyring through
`secret-tool` when available and otherwise in the owner-only settings file. Keys are
never returned by tools, resources, status or errors. `set_stream_codec` and the other
stream video tools validate against the active destination and detected hardware and
return a structured error instead of silently changing values. Stream video changes
apply to the next stream while one is live.

Audio routing is independent per mixer. `set_recording_audio_mix` and
`set_streaming_audio_mix` accept `app_mode` (`include_selected`, `exclude_selected`,
`capture_all`), desktop/microphone/application enables, volumes and mutes, microphone
DSP settings and `audio_codec`/`audio_sample_rate`/`audio_channels`/`audio_bitrate_kbps`.
`set_audio_exclusions` changes only `recording` or `streaming`; it never shares
exclusions between them. Quality is validated before apply: AAC supports 44.1/48 kHz,
Opus supports 48 kHz only, each mono or stereo.

`list_audio_applications` includes live PipeWire streams (name, `app_id`, icon, PID,
node, output device, level, recording and streaming state) and saved offline rows.
`set_application_audio`, `set_application_volume`, `set_application_mute`,
`set_audio_source_volume` and `set_audio_source_enabled` accept an application name,
application id or node name in `app` (or source reference) and a `profile` of
`recording` or `streaming`. `get_audio_tracks`/`set_audio_tracks` control named,
enabled, volume/muted tracks with source flags and `app_names`; only enabled tracks
are written to the MKV.

`set_overlay_settings` validates every value in the request before it changes any of
them. A conflicting or malformed hotkey, or capture exclusion on a desktop that cannot
support it, leaves the rest of the overlay settings unchanged.

`set_overlay_display` accepts a stable id from `list_displays`, or `primary`. The result
separates `selection_saved` from `applied_to_overlay`: when the overlay is hidden the
selection is stored but `applied_to_overlay` is false; when it is open the surface is
recreated on the new monitor and `applied_to_overlay` is true only after the show
succeeded. `test_overlay_display` can take an optional `id` to test a monitor without
changing the saved selection, and returns `recording: false` and `streaming: false`.
`set_overlay_monitor` and the `monitor_index` field of `set_overlay_settings` remain for
compatibility; `-1` now means the primary display, not the cursor. Display results are
never keyed by resolution alone.

Video changes are validated against the detected GPU. For example, HEVC 10-bit is
rejected when no 10-bit encoder opens, 4K 120 FPS is rejected unless the real
3840x2160@120 NVENC HEVC probe succeeds, H.264 above 4096 pixels is rejected, and an
odd width or a 7-pixel frame returns a structured `invalid_argument` error instead of
a crash. Library delete and rename resolve the path again and refuse the file that is
still being recorded.

`set_recording_settings` and `set_stream_settings` accept `color_format`
(`auto`, `yuv420p` or `p010le`), `bitrate_mode` (`quality`, `auto`, `cbr`, `vbr`
or `manual`), `quality` (`small`, `balanced`, `high`, `maximum`), `scaling`
(`nearest`, `bilinear`, `bicubic`, `lanczos`), `encoder_preset` (NVENC p1-p7 or an
x264/x265 preset), `custom_options` (safe `key=value` pairs), `encoder`, resolution,
FPS and codec. `set_video_settings` takes a `profile` of `recording`, `streaming` or
`vr`.

`set_recording_directory` changes the folder, filename template, date/time formats,
low-space threshold and cleanup preference. The cleanup flag is a preference only;
Nebula never deletes a recording without a confirmed `delete_recording` call.
`estimate_recording_size` accepts a duration and optional video overrides and returns
an estimated size with a note when the mode is quality-driven.

### Example requests Freebuff can perform

> Exclude Discord from my livestream but keep it in my recording.

Freebuff should read `audio://recording-mix`, `audio://streaming-mix` and
`audio://applications`, then call `set_application_audio` with
`{"app": "Discord", "profile": "streaming", "enabled": false}` while keeping the
recording profile untouched, and verify both mixes with `get_recording_audio_mix`
and `get_streaming_audio_mix`. `set_audio_exclusions` with `profile: "streaming"` is
the bulk equivalent and never modifies recording.

> Record Roblox and my microphone, but exclude all browser audio.

Freebuff should call `set_recording_audio_mix` with `app_mode: "include_selected"`
and `mic_enabled: true`, set Roblox and the microphone included, keep the browser
entry disabled (or call `set_application_audio` with `enabled: false`), then confirm
with `get_recording_audio_mix` and `get_audio_diagnostics`.

> Set my HyperX headset as the audio output and make a separate track for my microphone.

Freebuff should call `list_audio_devices`, pick the HyperX output value, call
`set_audio_output_device` with `profile: "recording"` (and streaming if intended),
then `create_audio_track` with `{"name": "Microphone", "mic": true}` or
`set_audio_tracks` and verify with `get_audio_tracks` and `audio://devices`.

> Start recording Roblox at 4K 60 FPS using HEVC, exclude Discord audio, include my
> microphone, and save recordings to my Videos folder.

Freebuff should call `get_encoder_capabilities`, `set_recording_settings`,
`list_audio_applications`, `set_application_audio`, `set_microphone`,
`get_recording_settings` (verify) and `start_recording`. If 4K HEVC is unavailable,
the tool returns a capability error and Freebuff can choose a supported fallback.

> Create a 4K 120 FPS recording profile and switch to it.

Freebuff should call `get_encoder_capabilities` to check HEVC/4K120 support, then
`create_profile` with `type: "recording"` and the validated settings (or create from
current settings after calling `set_video_settings`), call `activate_profile`, and
verify with `get_profile` and `get_recording_settings`. If a recording is active and
the new profile changes video settings, the call fails with instructions to stop
recording first.

> Assign my VR profile to Roblox and switch automatically when it launches.

Freebuff should call `list_detected_games`, `assign_profile_to_application` with
`profile_id`, `application` and an appropriate `match_type`/`pattern`, then check
`get_auto_profile_switching`. Automatic switching never starts recording or streaming
unless `auto_start_recording`/`auto_start_streaming` was explicitly enabled, and it
defers switches that would interrupt an active output. Use `set_game_profile` for a
simple application-to-profile assignment or `remove_profile_assignment` to remove it.

> Compare HEVC and H.264 performance and tell me why recording drops frames.

Freebuff should call `analyze_performance`, `get_hardware_capabilities`,
`get_performance_recommendations`, then run `run_encoder_benchmark` or
`run_output_benchmark` for each codec/config and read `get_benchmark_results`
comparison. `run_simultaneous_benchmark` only accepts a localhost RTMP test URL; it
never contacts a public streaming server. Recommendations never modify settings unless
optional automatic optimization is enabled by the user.

> Prepare my VR recording setup, use my WiVRn mirror, record at 120 FPS, and make
> sure Discord is excluded from the recording.

Freebuff should call `get_vr_status`, `get_vr_runtime`, `get_headset_status`,
`list_vr_sources` (or `refresh_vr_sources`), `get_vr_capture_settings`,
`set_vr_capture_settings` (for example 4K 120 HEVC with source validation and
upscaling warnings), `get_vr_audio_settings` / `list_vr_audio_devices`,
`set_vr_audio_settings` and `start_vr_capture` with `start_recording: true`.
`set_vr_capture_source` selects a mirror window, display or test pattern. Direct and
stereo modes return `unsupported`. Starting mirror capture can open the KDE
screen-sharing picker once; the restore token keeps the mirror for later sessions.

## Resources

| URI | Content |
|---|---|
| `recorder://status` | Recording, streaming and capture state |
| `recorder://capabilities` | GPU, encoders and portal |
| `recorder://settings` | All settings, secrets removed |
| `recording://status` | Timer, size, bitrate and encoder |
| `recording://recent` | Latest files |
| `recording://library` | Every recording with metadata |
| `output://status` | Separate recording/streaming state, shared capture and active outputs. |
| `output://recording` | Recording-only status and recording settings. |
| `output://streaming` | Streaming-only status and streaming settings with keys removed. |
| `output://statistics` | Separate recording and streaming counters and dropped percentages. |
| `output://resources` | CPU, memory, GPU/encoder, disk write, network upload and feasibility warnings. |
| `output://errors` | Separate recording and streaming error histories. |
| `recording://storage` | Folder, free space, filename rules and cleanup preference |
| `streaming://status` | Live state, destination, bitrate, dropped-frame breakdown and reconnection state |
| `streaming://settings` | Active destination, video, bitrate mode, reconnect options and validation |
| `streaming://destinations` | Saved destinations with key status (no keys or secret URLs) |
| `streaming://statistics` | Session counters, target/current/upload bitrate, stability and drop split |
| `streaming://audio` | Streaming mixer, application routing, codec, sample rate and levels |
| `streaming://network` | Upload rate, stability, write latency, server endpoint and reconnection state |
| `streaming://errors` | Recent streaming errors with credentials and URLs redacted |
| `audio://devices` | Microphones, outputs, defaults, rates, channels and selection state |
| `audio://applications` | Live and offline application streams and both mixes |
| `audio://recording-mix` | Recording mixer routing, volumes, mutes, microphone DSP and quality |
| `audio://streaming-mix` | Independent streaming mixer configuration |
| `audio://microphone` | Microphone settings for both mixes and input device list |
| `audio://tracks` | Multitrack layout, titles, assignments and container/codec info |
| `audio://status` | Engine, device counts, application levels, mix levels and track levels |
| `audio://routing` | Recording/streaming routing and current applications |
| `video://settings` | Recording, streaming and VR video settings |
| `video://capabilities` | Codec limits, rate control and presets |
| `video://presets` | Built-in and user video presets |
| `vr://status` | Runtime, mirror, headset/session/application, capture and VR profile state |
| `vr://runtime` | Active OpenXR runtime, available runtimes, loader, OpenVR/xrizer/OpenComposite and direct-capture status |
| `vr://session` | Headset connection, VR session state and application |
| `vr://application` | Running VR application and detected windows |
| `vr://sources` | Mirror windows, displays, test pattern and unsupported direct/stereo entries |
| `vr://capture-settings` | VR video settings, source assessment, upscaling/crop warnings and capture state |
| `vr://audio` | VR audio devices, per-mix routing, effective profiles and warnings |
| `vr://performance` | Application FPS availability (unavailable on WiVRn/Monado; never estimated from headset refresh), separate headset refresh, capture/recording/streaming FPS, drops, lag, GPU/CPU and latency |
| `vr://diagnostics` | Structured OpenXR, WiVRn, OpenVR, mirror, portal, overlay and capture checks |
| `wivrn://status` | WiVRn install/server/D-Bus/headset/session details and read-only diagnostics |
| `system://statistics` | CPU, memory, GPU and disk |
| `profiles://list` | Unified built-in and user profiles, active/default, categories and auto-switch state |
| `profiles://active` | Currently active profile, active game, default profile and switching state |
| `profiles://assignments` | Application/game profile rules, auto-start flags, instances and auto-switch state |
| `performance://status` | Live CPU, GPU, memory, encoder, capture, audio, disk, network and VR metrics with recommendations |
| `performance://capabilities` | Hardware/encoder capabilities, supported codecs, formats, resolutions, FPS and notes |
| `performance://recommendations` | Current recommendations derived from live measurements |
| `performance://benchmarks` | Stored benchmark reports, count and latest comparison |
| `diagnostics://status` | Component status, application diagnostics, performance and runtime information |
| `diagnostics://errors` | Recent log warnings/errors plus recording and streaming error entries |
| `mcp://status` | Permission mode, client, tool counts |
| `mcp://clients` | Clients that connected |
| `mcp://actions` | Recent actions with secrets redacted |
| `overlay://status` | Overlay visibility, backend, monitor, capture exclusion and shortcut backend |
| `overlay://displays` | Connected displays, the saved overlay display, its availability and the real overlay screen |

Resources are read with `resources/read`. `resources/subscribe` accepts only known
resource URIs (unknown URIs are rejected with invalid params) and a client may hold up
to 64 subscriptions. Nebula tracks the changed resource topic and sends
`notifications/resources/updated` only for subscribed URIs in that topic, with a short
coalescing delay. Unsubscribing stops those notifications. Application messages are
sent as `notifications/message`.

## Prompts

`prompts/list` exposes:

- `optimize_recording` - inspect capabilities and choose quality-first settings.
- `prepare_vr_recording` - check the runtime and mirror, then set the VR profile.
- `prepare_streaming` - check service, key presence, audio, encoder and connection.
- `diagnose_audio` - find microphone, desktop and application routing problems.
- `performance_check` - inspect CPU, GPU, dropped frames and encoder health.

Each prompt declares its real arguments (`fps`/`profile` for
`prepare_vr_recording`, `fps`/`codec` for `optimize_recording`) and validates them;
unknown or malformed prompt arguments return JSON-RPC `-32602`. `prepare_streaming`
is preparation-only: it never instructs the client to call `start_streaming`
automatically and always requires explicit user authorization before going live.

## Security

- Stream keys are never returned by tools or resources, never written to the MCP
  action log, and are removed from errors and status URLs. `key_configured` is a
  boolean only. A custom `server_url` is returned as scheme, host and port only
  (`server_url_configured` reports whether one exists); a key embedded in the URL
  path is never returned.
- Setting or clearing the stream key, changing a credentialed destination endpoint
  or switching to another keyed destination needs `full` permission and host approval
  (`confirm: true` is still required for destructive tools unless `--trusted`).
- Deleting a recognized recording, changing the recordings folder, deleting a profile
  and importing a profile need `full` permission and `confirm: true`; sensitive ones
  also need interactive host approval. A tool-supplied `confirm` flag alone is never
  treated as human approval.
- `delete_recording` only accepts a regular, media-valid Nebula recording directly
  inside the recordings folder. Ordinary files, symlinks, subdirectories, invalid media
  and the active recording are rejected, and the inode is re-checked before unlink.
  Directory changes apply the same permission, confirmation and approval boundary;
  profile activation and `reset_all_settings` cannot bypass it.
- The desktop app shows a blocking approval dialog for sensitive MCP requests. A
  headless engine refuses unless an external overlay approval bridge is present or an
  explicitly authorized Automated Testing Mode session applies. Refusal returns
  `confirmation_required` or `approval_unavailable` and changes nothing.
- Public broadcasts always require explicit interactive approval. `--trusted` and
  Automated Testing Mode never authorize them; use localhost RTMP for tests.
- Automated Testing Mode (`NEBULA_TEST_AUTHORIZATION=<file>`) accepts only a
  user-owned, non-symlink, mode-0600 JSON file with `mode: automated-testing`,
  `session_id`, `project_dir`, an unexpired `expires_at`, explicit
  `authorized_operations`, and absolute `temp_dirs`. Recording mutations are allowed
  only inside those temp directories and credentials only when explicitly listed.
  The MCP server can never create or extend the authorization. `tests/automated_session.py`
  is a host runner that creates a short-lived scoped file, runs one command, writes a
  JSON report and removes the file.
- Profile exports never contain stream keys or stream URLs (custom URLs can embed a
  key); imports ignore incoming URLs, strip injected keys, validate all fields and
  reject recordings folders outside the user's home, media mounts or temp folders
  (system paths/traversal) or malformed JSON. Legacy `AppSettings` imports use the same
  folder check and strip keys/URLs. Profiles reference destinations by id/name/provider;
  activation keeps live keys and URLs.
- `reset_all_settings` requires full permission and explicit `confirm: true` even when
  `--trusted` is set; it is refused while recording/streaming, keeps streaming
  destinations/keys separate, and keeps the current recordings folder unchanged so a
  reset can never widen the recording/delete scope. Use `set_recording_directory` with
  confirmation and approval to change the folder. `reset_settings_section` resets one
  section.
- There is no shell tool and no arbitrary file tool. Recording paths are restricted
  to the configured recordings folder and must be existing files there.
- The action log is `~/.local/state/nebula/mcp-actions.jsonl` (mode 0600). It records
  the client, tool, result, permission mode, trusted flag and redacted arguments.
- VA-API is reported as probe-only (`usable_for_encoding: false`) and never satisfies
  hardware-encoder validation. Only NVENC and CPU x264/x265 are usable encoders.
- `mcp://clients` and `mcp://actions` show who connected and what they did.
- The GUI's settings file still holds the real stream key with mode 0600. MCP cannot
  read it through a resource.

## Automated Testing Mode

The host can authorize a scoped test session by exporting `NEBULA_TEST_AUTHORIZATION`
to a JSON file it creates itself. Nebula never creates, edits, or extends this file.
An expired, malformed, symlinked, or non-0600 file fails closed. Required fields are
`mode: "automated-testing"`, `session_id`, `project_dir`, `expires_at` (ISO UTC),
`authorized_operations` (for example `recording`, `streaming`), and absolute
`temp_dirs` (for example `/tmp`). Optional flags `allow_build`, `allow_restart`,
`allow_auto_fix`, and `allow_code_edits` only describe the intended scope; `git` stays
false.

Authorized recording mutations are restricted to temporary test folders; streaming
is restricted to loopback RTMP/RTMPS destinations; public broadcasts and production
credentials are never authorized. If no valid authorization is present, sensitive
operations fail closed with `confirmation_required` or `approval_unavailable`.

Run one command in a fresh, short-lived session and get a JSON report:

```bash
python3 tests/automated_session.py --seconds 120 --operation recording \\
  --report /tmp/nebula-session-report.json -- ./build/nebula --self-test --seconds 2
```

The runner creates `authorization.json` with mode 0600 inside an isolated temporary
directory, exports `NEBULA_TEST_AUTHORIZATION` and `NEBULA_TEST_SESSION_ID` only to
the child, records command, scope, timestamps, exit code, and removes the file unless
`--keep` is given. It never targets public streams or production folders.

## Test the integration

The external client test starts the real binary, negotiates MCP, discovers the
catalogue and exercises the controller:

```bash
python3 tests/mcp_client.py --bin build/nebula
```

It uses isolated `XDG_CONFIG_HOME`, `XDG_STATE_HOME` and `XDG_DATA_HOME`, a temporary
recordings folder and the test-pattern source. It checks:

1. initialize, tool discovery, resources and prompts
2. status, capabilities and system statistics
3. recording setting changes, colour format, track count and validation errors
4. microphone selection and application audio exclusion separately for recording and streaming
5. profiles, export/import and confirmation on delete
6. VR source and 120 FPS VR settings
7. a real start/pause/resume/stop recording, file probe, rename and delete
8. advanced video settings, CBR/VBR, presets, destination rules and size estimation
9. library search, sorting and metadata
10. streaming configuration, key redaction (including a key embedded in a custom URL),
    TLS and TCP connection tests and offline health
11. read-only permission enforcement and trusted automation
12. the 18 overlay tools, `overlay://status` and `overlay://displays`; without a desktop
    app the read-only display calls (`list_displays`, `get_overlay_display`,
    `get_display_information`, `get_display_status`, `refresh_displays`) return local
    settings with `desktop_app_running: false`, while show/hide, selection and test
    calls return `overlay_unavailable`. The live display checks on the two-monitor
    reference desktop are listed in [OVERLAY.md](OVERLAY.md).

The Phase 3 audio test starts the same binary through an external MCP client plus real
PipeWire streams, a temporary null sink and a virtual microphone:

```bash
python3 tests/audio_integration.py --bin build/nebula
```

The Phase 6 VR test (`tests/vr_integration.py`) checks all VR tools and resources,
source validation, unsupported direct/stereo modes, profiles, VR audio routing,
recordings at 60/90/120 FPS, HEVC/4K, simultaneous VR recording/streaming, state
transitions and diagnostics using simulated VR state and real pipelines; see
[PHASE6.md](PHASE6.md).

The Phase 7 tests are registered with CTest as `phase7_unit`, `phase7_integration`
and `phase7_sustained`:

```bash
python3 tests/phase7_integration.py --bin build/nebula
python3 tests/phase7_sustained.py --bin build/nebula --seconds 30
```

They cover unified profile CRUD/export/import and key stripping, embedded-URL
secret exclusion, legacy import folder validation, combined/VR profile conversion,
profile import validation, deferred-switch cancellation when a game closes or
auto-switching is disabled, active-output switching conflicts and deferral,
per-game detection and
automatic switching through `NEBULA_TEST_VR_STATE_FILE`, manual override, disabling
auto-switching, auto-start/stop recording, performance and hardware tools,
optimization settings validation, real encoder/capture/output benchmarks,
localhost-only simultaneous RTMP streaming, diagnostics, all nine Phase 7 resources,
overlay element settings, section/all reset with confirmation, invalid settings
backup/recovery and a 30-second sustained recording with RSS/CPU/GPU/FPS checks.
See [PHASE7.md](PHASE7.md) for measured results and limits.

It checks all 30 audio tools and all 8 `audio://` resources, device validation, live
routing and mute changes while recording, per-application capture, independent
recording/streaming mixes, multitrack MKV titles/tones/sync, Opus/AAC quality, device
disconnects, restart persistence and reopened application routing. It is registered
with CTest as `audio_routing`.

The Phase 4 streaming test starts the same binary with the streaming MCP tools and a
real local FFmpeg RTMP listen server:

```bash
python3 tests/stream_integration.py --bin build/nebula
```

It checks all Phase 4 requirements 1-19: custom RTMP and RTMPS destinations, server
connectivity without sending the key, live start/stop through overlay IPC and MCP,
transmitted video and audio probed from FLV files, manual CBR, automatic bitrate with
live network statistics, encoder-init failure handling, network interruption and
automatic reconnection, real PipeWire application-tone exclusion from the outgoing
stream while recording keeps the app, simultaneous recording and streaming at different
resolutions/FPS, streaming presets, all streaming resources and update notifications,
and key redaction in MCP responses, resources, logs and stderr. It also checks the
system keyring path when `secret-tool` is usable.

The Phase 5 independent-output test starts the same binary and checks simultaneous
recording and streaming through MCP, overlay IPC, local RTMP listeners and real PipeWire
tones:

```bash
python3 tests/output_integration.py --bin build/nebula
```

It covers tests 1-22 (recording only, streaming only, simultaneous outputs with
different resolution/FPS/codec/bitrate/audio mixes, independent start/stop, encoder
failures, network disconnection, low disk space, overlay controls, combined profiles,
resource/encoder/feasibility monitoring and output probing) plus a 14-second sustained
run. See [PHASE5.md](PHASE5.md).

All integration tests are registered with CTest:

```bash
cd build && ctest -R 'p2_contracts|p2_integration|mcp|audio_routing|stream_integration|output_integration' --output-on-failure
```

`tests/tst_p2.cpp` covers the schema validator, loopback/temp path rules and scoped
Automated Testing Mode authorization (missing, malformed, insecure mode, symlink,
expired, out-of-scope paths). `tests/p2_integration.py` starts real engines and MCP
bridges and covers shared-engine attachment/state sync, GUI-hosted engine plus MCP,
single-instance behaviour, 202 unique tools, output-schema validation, prompt argument
validation, targeted subscriptions, controlled defaults and installer opt-in,
approval approve/deny, non-recording/symlink protections and test-session scoping.

The test pattern avoids the portal picker. A real portal capture still needs one
human click on the KDE screen-sharing dialog the first time. Streaming is verified
against local FFmpeg RTMP ingest, not a live YouTube/Twitch account. The audio and
streaming tests use synthetic PipeWire application streams and virtual devices instead
of live Roblox/Discord/Firefox clients and physical headset unplugging; see
[PHASE3.md](PHASE3.md) and [PHASE4.md](PHASE4.md) for the full matrices and limits.

## Troubleshooting

**Freebuff does not show the tools**

- The server must be approved in Freebuff: open **Integrations**, choose **Custom**,
  select `nebula`, choose **Review**, then **Run it and show me its tools**. Quit and
  start Freebuff again after editing `~/.agents/mcp.json` if `nebula` does not appear.
- Press **Refresh** in the Nebula connector when the server is connected but its tools
  are missing.
- Run the exact `command` and `args` in a terminal. If it prints
  `nebula mcp: stdio ready`, the binary and arguments are correct.
- Use an absolute `command` path. Check `~/.local/bin/nebula` exists and is executable.
- Read Freebuff's MCP log and the stderr line printed by Nebula.

**`permission_denied`**

The tool needs a higher mode than the server was started with. Restart with
`--permissions full` if the user wants deletes or key changes. Do not use
`--trusted` on a shared machine.

**`confirmation_required` / `approval_unavailable`**

Ask the user, then repeat the same tool call with `"confirm": true`. For sensitive
operations, the desktop app must approve the request (or an Automated Testing Mode
session must cover the temporary path), and a denied request changes nothing. The key
itself is never echoed. Use `--trusted` only for local disposable automation; it does
not approve public broadcasts or production recordings.

**`caps_ready` is false**

The GPU probe is still running. Poll `get_encoder_capabilities` for a few seconds.
Video changes are rejected until the probe finishes, with a useful error.

**Recording does not start**

`start_recording` may return `"starting": true` while capture opens. Poll
`get_recording_status`. If the source is a desktop or window, the KDE portal dialog
needs a human click. The test-pattern scene needs no dialog.

**No audio applications**

Applications only appear while they have an active PipeWire stream. Start the game
or browser audio, then call `list_audio_applications` again.

**Empty recording list**

`list_recordings` reads the configured destination. Check the `destination` in
`get_recording_settings` and the disk space in `get_system_stats`.

**Logs**

- Nebula log: `~/.local/state/nebula/nebula.log`
- MCP action log: `~/.local/state/nebula/mcp-actions.jsonl`
- Settings: `~/.config/nebula/settings.json`
- Unified profiles, game assignments, optimization and benchmark history:
  `~/.config/nebula/settings.json` (invalid JSON is backed up as `settings.json.invalid`)
- Legacy scenes/older profile store: `~/.config/nebula/profiles.json`

## Current limits

- STDIO only; Streamable HTTP is not enabled in this build.
- Direct OpenXR eye-buffer capture and stereo capture are unsupported on WiVRn/Monado
  with documented external APIs; VR records the game's desktop window or display
  through the portal, as the GUI does. See [PHASE6.md](PHASE6.md).
- Phase 7 limits: per-game detection uses process/executable hints, VR app lists and
  PipeWire application ids; unusual launchers may need a custom regex. Auto-optimization
  is off by default, never changes game graphics or VR runtime settings, and recording
  adjustments apply at the next start. Benchmarks use a controlled test pattern and
  localhost-only simultaneous streaming; they do not guarantee real-game performance and
  never publish publicly. Consumer NVENC session limits are not exposed by the driver.
  The new Profile Manager/Performance QML pages were linted/built but not visually
  inspected in a live desktop session. See [PHASE7.md](PHASE7.md).
- Phase 6 limits: VR tests use simulated WiVRn/OpenXR/headset/window state and the
  synthetic test pattern. A physical headset, real mirror portal capture and visual
  overlay exclusion were not tested automatically; wired/wireless transport is not
  reported by WiVRn D-Bus; no in-headset overlay is implemented.
- Phase 5 adds its own limits: one shared capture sized to the highest requested output;
  adding an output above a capture already running for the other output is rejected rather
  than downgraded; active output setting changes apply at next start; real YouTube/Twitch
  broadcasts and RTMPS publishing were not tested; the UI was not visually inspected;
  the sustained test lasts 14 seconds, not hours. See [PHASE5.md](PHASE5.md).
- Real portal capture and real YouTube/Twitch publishing still need a human check with
authorized credentials; automated streaming tests use the test pattern, real PipeWire
tones and a local FFmpeg RTMP listen server.
- NVENC is the only hardware streaming encoder implemented and verified. AMF and
  VAAPI/QSV encoding are not implemented (VAAPI is probe-only); software x264/x265 works
  as the fallback. YouTube and Twitch ingest accept H.264 only here; HEVC requires a
  custom destination with Enhanced RTMP HEVC enabled.
- Automatic bitrate adjusts adaptive CBR by reconnecting the stream with the new target
  (there is a short gap while it re-opens); it reacts to measured write latency,
  stability, network drops and upload below target, not to GPU load.
- Phase 3/4 audio tests use real PipeWire streams with Roblox/Discord/Browser-like
properties and real tones, not the actual third-party clients. Audible microphone
monitoring was not exercised.
- Opus is limited to 48 kHz and stays in Matroska; 44.1 kHz Opus is rejected.
- 4K capture needs a 4K source. The reference desktop is 1600x900, so the 4K encoder
  path is tested with a 4K test pattern. 4K 120 FPS is tested with NVENC HEVC.
- Library playback opens the system video player; there is no embedded player.
- Automatic cleanup is a stored preference only. Nothing is deleted without a
  confirmed request.
- The Freebuff connection must be approved and reloaded in the Freebuff UI; a running
  chat cannot restart its own MCP client process.
- Overlay show/hide, display selection, test mode and hotkey changes need the Nebula
  desktop application running. A headless MCP server can read the overlay settings and
  saved display selection but cannot open or move a window, and reports
  `desktop_app_running: false`.
- Global shortcuts need KDE Plasma with KGlobalAccel. The portal `GlobalShortcuts`
  backend is not implemented; see [OVERLAY.md](OVERLAY.md).

See [PHASE2.md](PHASE2.md) for the full Phase 2 feature list and test matrix,
[PHASE3.md](PHASE3.md) for Phase 3 audio routing, [PHASE4.md](PHASE4.md) for Phase 4
live streaming, [PHASE5.md](PHASE5.md) for Phase 5 independent recording and
streaming, and [PHASE6.md](PHASE6.md) for Phase 6 VR and WiVRn detection, capture,
profiles, audio routing, diagnostics, tests and limitations.
