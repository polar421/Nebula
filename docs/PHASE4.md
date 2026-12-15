# Phase 4 — Live Streaming Engine

Phase 4 turns Nebula into a real live streaming application. Streaming reuses the
existing capture pipeline (`CaptureEngine`), PipeWire audio engine (`AudioEngine`),
video encoder (`VideoEncoder` / `VideoEncoderPlan`), FLV muxer (`MediaMuxer`) and MCP
server. The recording engine and Phase 3 audio routing were extended, not rebuilt.

## 1. Design

### Destinations
- `StreamSettings` stores a list of `StreamDestination` entries: `id`, `name`,
  provider (`youtube`, `twitch`, `custom`), server URL, stream key, `supportsHevc`.
- YouTube defaults to `rtmps://a.rtmp.youtube.com:443/live2` with its backup ingest;
  Twitch defaults to `rtmps://live.twitch.tv:443/app` with RTMP/RTMPS server presets;
  custom destinations accept any `rtmp://` or `rtmps://` URL, including query
  parameters such as `?backup=1`.
- Multiple destinations can be saved and switched without re-entering keys. The active
  destination is synchronised with the legacy `stream.provider/serverUrl/streamKey`
  fields so older tools, QML bindings and profiles keep working.
- The engine has no provider-specific branches. Provider choice supplies default server
  presets, bitrate ceilings (YouTube 51000, Twitch 8500, custom 200000 kbit/s) and
  HEVC eligibility.

### Streaming configuration and independent pipelines
- A streaming session is a `MediaSession` in `Stream` mode. It shares the single
  capture source with a recording session but has its own `VideoEncoder`, audio
  encoder, muxer, scaling, FPS, codec, bitrate mode and streaming audio mix.
- Recording and streaming can run simultaneously with different resolutions, frame
  rates, codecs, bitrates and audio mixes. Changing stream video or audio settings
  never edits the recording profile.
- Supported streaming video: resolution (720p/1080p/1440p/4K/custom even sizes),
  30/60/120/custom FPS, H.264 and HEVC where the destination and encoder support it,
  colour range, colour format (8-bit 4:2:0, 10-bit HEVC 4:2:0), keyframe interval,
  encoder preset, scaling filter, custom safe encoder options and encoder preference
  (Auto / Hardware / CPU).
- Validation (`StreamSupport::validateStreamVideo`) runs before video changes apply
  and before a stream starts. Unsupported combinations are rejected with a concrete
  reason and are never silently coerced: HEVC on YouTube/Twitch, 10-bit H.264,
  H.264 above 4096 px wide, bitrate above the destination ceiling, VBR peaks above the
  limit, unavailable encoders, invalid presets, 4K above 60 FPS without NVENC HEVC
  4K120, and quality-based rate control for streams.

### Bitrate control
- **Constant bitrate (CBR)** is the default streaming mode.
- **Variable bitrate (VBR)** validates target/minimum/maximum against the destination
  limit and warns that most RTMP services expect CBR.
- **Automatic bitrate** is adaptive CBR. `AdaptiveBitrate` consumes real session
  measurements: network drop deltas, write latency/backpressure, network stability,
  and measured upload below target when the encoder is at target. It lowers the target
  after repeated bad samples with a 6 s cooldown, leaves a stable connection alone,
  and probes upward slowly after sustained health (12 good samples and a 15 s cooldown)
  or measured upload headroom. Changes restart the stream session with the new concrete
  target, shown as "Adjusting bitrate" rather than a connection error.

### Hardware encoding
- Auto prefers NVENC H.264/HEVC when the capability probe opened the encoder, falling
  back to x264/x265. The active encoder is reported in status, statistics and health.
- HEVC streaming requires a custom destination with Enhanced RTMP HEVC enabled; the
  muxer sets `rtmp_enhanced_codecs=hvc1` for those destinations.

### Streaming audio
- Uses the Phase 3 streaming `AudioProfile` only: independent microphone, desktop,
  application include/exclude/capture-all routing, per-source volume/mute, DSP, codec,
  sample rate, channels and bitrate.
- The streaming mix is converted to AAC (or configured codec) and muxed into the live
  FLV. Application exclusions are applied in the audio engine before the stream mix,
  so an excluded app is absent from the transmitted audio while the recording mix is
  unchanged.

### Status, errors and reconnection
- Live stats separate `network_dropped_frames`, `encoder_dropped_frames`,
  `capture_dropped_frames`, `encoder_lag_frames`, total dropped frames, video and audio
  bitrate, target bitrate, upload rate, network stability, write latency, encoder FPS,
  encode time, capture FPS and audio active state.
- `AppController` manages Offline, Connecting, Live, Reconnecting, Error and Stopping.
  On connection loss it classifies the error (`network`, `authentication`, `encoder`,
  `configuration`, `unknown`), retries only retryable kinds with exponential backoff
  (`reconnectInitialDelayMs`, `reconnectMaxDelayMs`, `reconnectMaxAttempts`), and stops
  with an explanation for invalid keys, encoder failures and configuration errors.
  Stopping cancels a pending reconnect.
- `isStreaming()` is true only while the session is actually running. Status never
  claims live when the stream is reconnecting, failed or errored.

### Preview
- The Streaming page shows the actual capture feed the encoder receives when preview is
  enabled. Disabling preview clears the image source so QML does no preview rendering;
  preview is optional and does not create another capture pipeline.

### Streaming presets
- Built-in presets: YouTube 1080p60, YouTube 1440p60, YouTube 4K60, Twitch 1080p60,
  Custom RTMP and Low bandwidth. Users can save/delete custom presets.
- Applying a preset validates it against the active destination and hardware and
  rejects incompatible presets with an explanation instead of changing values silently.

### Credentials
- Keys are stored in `secret-tool` (Secret Service keyring) with an account derived from
  a SHA-256 hash of the settings file path and destination id. If the keyring is
  unavailable or `NEBULA_DISABLE_KEYRING=1` is set, keys fall back to the 0600 settings
  file. Clearing a key or deleting a destination clears the keyring entry too.
- Keys are removed from settings written to disk when the keyring succeeds, from
  profiles/exports, and from all MCP results/resources/errors. Server URLs appear only
  as origins in MCP output. The core log handler redacts every configured key and all
  `rtmp(s)://` URLs before writing to memory, log files or stderr.

### Interface and overlay
- The dedicated Streaming page has live control, saved destination list and editor
  (service, server presets, URL, key replace/clear, HEVC opt-in, connection test),
  stream video, bitrate mode and validation, streaming audio mixer with applications,
  presets, preview toggle, live status with separate drop counters, reconnection
  options and error history.
- The gaming overlay Livestream card starts/stops through the same `AppController`
  engine, shows live/reconnecting/error states, destination, duration, bitrate,
  encoder and stability. Overlay IPC exposes `start_streaming`, `stop_streaming`,
  `toggle_streaming` and `get_streaming_status` returning the same engine state.

## 2. MCP

New or updated tools:

- Controls: `start_streaming`, `stop_streaming`, `get_stream_status`,
  `get_stream_health`, `get_stream_statistics`, `get_stream_connection_status`
- Destinations: `list_stream_destinations`, `get_stream_destination`,
  `create_stream_destination`, `update_stream_destination`,
  `delete_stream_destination`, `set_active_stream_destination`,
  `test_stream_connection`
- Video/settings: `get_stream_settings`, `set_stream_settings`,
  `get_stream_encoder_capabilities`, `set_stream_bitrate`, `set_stream_resolution`,
  `set_stream_fps`, `set_stream_codec`, `set_stream_bitrate_mode`
- Audio: `get_streaming_audio_mix`, `set_streaming_audio_mix`,
  `set_stream_audio_source`, `set_stream_audio_volume`, `set_stream_audio_exclusions`
- Diagnostics: `get_stream_network_status`, `get_stream_dropped_frames`,
  `get_stream_encoder_status`, `get_stream_errors`
- Presets: `list_stream_presets`, `apply_stream_preset`, `save_stream_preset`,
  `delete_stream_preset`

Resources: `streaming://status`, `streaming://settings`, `streaming://destinations`,
`streaming://statistics`, `streaming://audio`, `streaming://network`,
`streaming://errors`. State changes trigger `notifications/resources/updated` for
subscribed resources. Discovery now returns 134 tools and 33 resources.

Stream key operations require full permission and `confirm=true` unless the client is
trusted. Stream video changes validate and return either the applied settings or a
structured error; they never report success when the engine rejected the change.

## 3. Automated test matrix

`tests/stream_integration.py` runs the real binary through an external MCP client,
streams a test-pattern source and real PipeWire tones to local FFmpeg RTMP listen
servers, and probes the transmitted FLV files. `tests/tst_stream.cpp` covers config,
validation, adaptive bitrate and credential units. `tests/mcp_client.py` exercises the
general MCP contract and all streaming resource/tool discovery.

| # | Required test | Coverage |
|---|---|---|
| 1 | Configure a custom RTMP destination | MCP create/list/get, local RTMP destination active, key protected |
| 2 | Configure an RTMPS destination | RTMPS URL saved, details/port/rtmps flag, update, clear/replace key, delete |
| 3 | Test streaming server connectivity | `test_stream_connection` against TCP listener and refused TLS endpoint, key never sent |
| 4 | Start a stream | Overlay IPC and MCP start, live state confirmed |
| 5 | Stop a stream | Overlay IPC and MCP stop, live false, FFmpeg finalises FLV |
| 6 | Verify transmitted video | FFprobe FLV video stream, 1280x720, real duration |
| 7 | Verify transmitted audio | FFprobe audio stream and decoded PipeWire Roblox/Discord tones present in FLV |
| 8 | Test manual bitrate | CBR 2500 target in live stats; FLV output |
| 9 | Test automatic bitrate | Auto mode live, concrete target within bounds, upload measured; unit test covers drop/backpressure/low-upload lowering and cooldown-guarded raising |
| 10 | Test encoder failure handling | Invalid NVENC option => encoder error kind, not retrying, stored in error history |
| 11 | Test network interruption | FFmpeg listener killed while live; session detects loss |
| 12 | Test automatic reconnection | New listener on same port; stream returns live and produces valid FLV |
| 13 | Test streaming audio exclusions | Discord tone excluded from outgoing FLV while Roblox stays; recording mix still includes Discord |
| 14 | Test independent recording/streaming settings | Recording 1080p60 + stream 720p30 simultaneously; settings unchanged by the other |
| 15 | Test simultaneous recording and streaming | Both active together, both files valid with audio/video, stopping one leaves the other |
| 16 | Test streaming through the gaming overlay | Overlay IPC start/status/stop against the same engine; overlay shows duration/bitrate/destination/error |
| 17 | Test MCP streaming controls | Start/stop/status/statistics/health/network/encoder/dropped/errors and resources |
| 18 | Test MCP destination management | Create/update/activate/delete/confirmation rules and key cleanup |
| 19 | Keys never in logs or MCP | Keyring storage checked, settings JSON omits key with keyring, no keys in MCP/responses/resources/errors/stderr/state files |

Unit `tst_stream` adds defaults (CBR, built-in presets, destinations), destination
round-trip and URL/key composition with query parameters, legacy key loading,
unsupported combination rejection, automatic target bounds, adaptive bitrate
hysteresis, error classification/retry policy, `SecretStore` account hashing and
keyring replace/clear, fallback 0600 storage, and keyring save/load/clear.

## 4. Verified and not verified

Verified on the reference machine (RTX 3060, CachyOS, PipeWire, secret-tool keyring):

- Real RTMP publish to local FFmpeg ingest with NVENC H.264, video and AAC audio
  present in FLV, manual CBR, automatic adaptive-CBR mode, VBR configuration, encoder
  failure handling, server-loss reconnection and valid post-reconnect media.
- Real PipeWire application tone streams captured through the streaming mix: included
  Roblox/Discord tones reach the FLV; excluding Discord removes its tone from the live
  stream while the recording mix keeps it.
- Simultaneous recording (1920x1080@60 H.264 quality) and streaming (1280x720@30 H.264
  CBR) with independent settings and valid output files.
- Overlay IPC start/status/stop, MCP streaming tools/resources/notifications, destination
  management and keyring/redaction checks.
- All seven existing CTest suites plus new `stream` and `stream_integration` suites
  should pass after a full build (`ctest --output-on-failure`).

Not verified here, and honest limits:

- **Real YouTube and Twitch publishing** was not performed: no authorized test
  credentials or test channel were available, and no public test stream was published.
  Server URLs, RTMPS defaults, destination validation and connection-test behavior are
  configured for both providers; a human with a channel key should run one private
  unlisted test each before relying on them.
- **RTMPS end-to-end publish** was only config/connection-tested (TLS handshake path
  and redaction); the automated live stream used plain RTMP to a local FFmpeg listener.
- **YouTube/Twitch HEVC** is rejected because their standard RTMP ingest expects H.264;
  HEVC is only allowed for custom destinations that explicitly enable Enhanced RTMP
  HEVC. Even that path was not tested against a real Enhanced RTMP server.
- **Hardware encoders**: NVENC H.264/HEVC is implemented and tested. AMD AMF and Intel
  QSV encoders are not implemented; VAAPI is probe-only and not wired into
  `VideoEncoder`. Software x264/x265 remains the fallback.
- **Automatic bitrate** was verified live to produce a bounded concrete target and
  observe real upload rate; its downward/upward decisions were verified with synthetic
  samples in `tst_stream`, not by throttling a real network. A real change restarts the
  session and causes a brief stream gap. Low upload detection reacts only when the
  encoder is actually at target (a mostly static scene is not mistaken for network
  congestion).
- **Preview** in QML was compiled and lint-checked but not viewed interactively here;
  the preview shows the shared capture image, not a separately encoded stream decode.
- **Reconnection** was tested by killing the local listener and starting a new one on
  the same port. Invalid-key authentication errors from a real provider were not
  available to test; classification and non-retry behavior are covered by unit tests.
- **Provider live credentials** were not tested through real provider APIs (YouTube
  Data API etc.); Nebula uses standard RTMP/RTMPS ingest keys only.
