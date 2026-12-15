# Phase 5 — Independent Recording and Streaming

Phase 5 turns recording and streaming into two independent output systems that can run
at the same time. One shared capture feeds two fully separate pipelines, each with its
own video settings, encoder, rate control, muxer/destination, audio mixer, status,
statistics and error handling.

The version in this phase is `1.0.0`.

## 1. Configuration

Recording and streaming configurations are stored separately in `AppSettings`:

- **Recording video:** resolution, FPS, codec, encoder preference, rate-control mode
  (quality, CBR, VBR), quality preset, bitrate/min/max, colour format, 10-bit, colour
  range, encoder preset, custom picture options, keyframe interval, cursor capture,
  file splitting and scaling.
- **Recording audio:** its own mixer, per-application include/exclude rules, microphone
  and DSP, volume/mute, codec, bitrate, sample rate and up to four tracks.
- **Recording storage:** folder, container (`mkv` or `mp4`), filename template and
  date/time formats, low-space threshold, size estimate and storage monitoring.
- **Streaming video:** resolution, FPS, codec, encoder preference, CBR/VBR/adaptive
  bitrate, quality, colour/preset/keyframe interval and scaling.
- **Streaming audio:** its own mixer, per-application rules, microphone/DSP, codec,
  bitrate, sample rate and channels.
- **Destination:** provider (YouTube/Twitch/custom), saved destinations, active
  destination, custom RTMP/RTMPS URL and a securely stored key.

`set_recording_settings` validates and changes only recording fields. `set_stream_settings`
changes only streaming fields. The integration test compares both settings objects before
and after changes to confirm neither output edits the other.

## 2. Shared capture and output pipelines

```
Capture source (portal, PipeWire node, test pattern or VR mirror)
                    |
          Shared CaptureEngine
       (max requested width, height, FPS)
          /                     \
   Recording MediaSession     Streaming MediaSession
   scale -> own encoder       scale -> own encoder
   own frame selection        own frame selection
   own MKV/MP4 muxer          own RTMP/RTMPS muxer
```

- `AppController::captureTarget()` uses the maximum width, height and FPS of the
  recording and streaming settings, so either output can start first without lowering the
  other's quality.
- Each `MediaSession` scales to its own resolution and selects frames for its own frame
  rate (recording drops excess capture frames by source PTS; streaming uses its wall-clock
  target). Both encoders remain independent NVENC/x264/x265 instances.
- The capture is started once. When no output is active, `ensureCapture()` recycles a
  running preview capture to a new target after settings change. If an output is already
  active and the new output requests a larger capture, the new start fails with an
  explicit configuration error instead of silently reducing quality.
- The recording file is crash-safe Matroska (`live=1`, crash journal) unless MP4 is
  selected. Streaming writes FLV over RTMP/RTMPS.

## 3. Audio

Both outputs use the Phase 3 PipeWire `AudioEngine` buses. Each session receives its own
`AudioProfile` snapshot: separate application inclusion/exclusion, microphone selection
and processing, volumes/mutes, track layout and audio codec settings. Including the same
application or microphone in both mixes is allowed; changing one mixer never changes the
other. The integration test plays real 440/880/1320 Hz PipeWire tones for Roblox, Discord
and Browser, records Roblox + Discord and streams Roblox only, then decodes both output
files and verifies the tone amplitudes independently.

## 4. Resource monitoring and feasibility

- `SystemMonitor` reports CPU, memory, GPU utilization, VRAM, GPU temperature and (via
  NVML where available) GPU encoder utilization. Missing NVML reports `-1` and
  `encoder_utilization_available: false`.
- `get_resource_usage` adds capture FPS/size, recording disk-write speed, free disk
  space/estimated remaining time, recording and streaming FPS/bitrate/dropped frames,
  network upload/target/stability and the current feasibility assessment.
- `output/OutputSupport::assessOutputs()` validates recording and streaming separately,
  then estimates combined pixel rate and recording bitrate. It returns warnings,
  recommendations and limitations. It never promises that a combination will sustain
  real time and never changes settings automatically.
- `check_output_feasibility` evaluates optional proposed width/height/FPS/codec values on
  a copy of the settings and leaves active settings unchanged.
- Low disk space blocks recording only (`recording_supported: false`); streaming remains
  valid.

## 5. Independent status, controls and overlay

- Recording status and streaming status are separate objects. Recording reports state,
  duration, resolution, configured/encoded FPS, bitrate (video/audio/total), encoder,
  file size, disk write speed, free space, estimated remaining time and dropped frames.
  Streaming reports state, duration, destination, resolution, FPS, current/target
  bitrate, upload rate, network/encoder/capture drops, encoder lag, connection state and
  errors. Statistics keep separate dropped percentages; there is no shared bitrate.
- Top bar and Home/Performance controls provide separate Start/Stop Recording and
  Start/Stop Streaming plus Start both. Global shortcuts: `Meta+Shift+F9` for recording
  and `Meta+Shift+F11` for streaming (configurable in Settings).
- Overlay: separate Record and Livestream cards with independent indicators, errors and
  controls, plus an action row with **Start both**, **Stop recording only** and **Stop
  streaming only**. Overlay IPC adds `start_recording`, `stop_recording`,
  `toggle_recording`, `get_recording_status`, `start_recording_and_streaming` and keeps
  the existing streaming calls.
- Pages: Home, Streaming, Audio (separate mixers), Recording (recording-only video and
  VR), Shared Sources, VR, Performance, Recordings, Settings.
- Performance page shows independent recording/streaming cards, shared capture,
  CPU/memory/GPU/GPU-encoder/VRAM/disk, feasibility warnings, combined profiles and
  encoder capabilities.

## 6. Profiles

- Recording profiles: `4K 120 FPS HEVC`, `4K 60 FPS HEVC`, `1080p 60 FPS`,
  `Small File Recording`.
- Streaming profiles: YouTube 1080p60, YouTube 1440p60, YouTube 4K60, Twitch 1080p60,
  Custom RTMP, Low bandwidth.
- Combined profiles: `VR Recording + YouTube Streaming` (recording 4K 120 HEVC with
  Roblox + Discord + mic; streaming 1440p 60 H.264 with Roblox + mic), plus
  `4K120 Recording + YouTube 1080p60`, `4K60 Recording + Twitch 1080p60` and
  `1080p60 Recording + Low Bandwidth Streaming`.
- Applying a combined profile sets both configurations and the audio rules. Later
  recording-only or streaming-only changes remain independent. The VR combined profile
  also enables the VR profile/mirror source; disable VR on the VR page to return to
  desktop capture.

## 7. Recovery and error isolation

- Recording encoder/start failure, disk full, write error or capture failure ends and
  reports only the recording. Streaming continues (verified with an invalid NVENC
  `level=99` recording option while live).
- Streaming encoder failure, network loss or reconnection ends/retries only the stream;
  recording continues (verified with invalid streaming encoder options and by killing the
  RTMP listener while both outputs run, then reconnecting).
- Low disk during simultaneous operation stops recording with error kind `disk` while the
  stream stays live. The runtime check runs once per second and requires at least 64 MB
  free. `NEBULA_TEST_DISK_FREE_FILE` is a test-only hook pointing to a file containing a
  simulated free-byte count; it is not a user feature.
- Recording files are finalized with the Matroska trailer/crash journal when possible so
  completed footage is not silently lost.

## 8. MCP additions

New tools (12): `start_recording_and_streaming`, `get_output_status`,
`get_output_statistics`, `get_resource_usage`, `get_encoder_status`,
`get_recording_errors`, `get_output_profiles`, `set_recording_profile`,
`set_streaming_profile`, `set_combined_profile`, `check_output_feasibility`,
`get_output_diagnostics`. Existing recording, streaming and audio mix tools are updated
to report separate status and the extended recording container/filename settings.

New resources (6): `output://status`, `output://recording`, `output://streaming`,
`output://statistics`, `output://resources`, `output://errors`. Total discovery is 146
tools and 39 resources.

`start_recording_and_streaming` and overlay `start_recording_and_streaming` report
`recording` and `streaming` results separately and set `both_started` only when both
actually started; if one is still starting it reports pending, and if one fails it
reports the error for that output only.

## 9. Automated verification (tests 1-22)

`tests/output_integration.py` runs the real binary through MCP with local FFmpeg RTMP
listen servers, real PipeWire tone streams, a temporary null sink, overlay IPC and a
test-pattern source. Result on the reference machine (RTX 3060, driver 620.73.04):
all checks passed.

| # | Test | Implementation and result |
|---|---|---|
| 1 | Recording without streaming | 1280x720 30 FPS H.264/AAC MKV; streaming inactive. Pass |
| 2 | Streaming without recording | 640x360 30 FPS H.264 FLV to local RTMP; recording inactive. Pass |
| 3 | Recording and streaming simultaneously | `start_recording_and_streaming`; both active; separate frames produced. Pass |
| 4 | Different resolutions | Recording 1280x720, streaming 640x360 verified by ffprobe. Pass |
| 5 | Different FPS | Recording 30 FPS, streaming 60 FPS verified by ffprobe. Pass |
| 6 | Different codecs | Recording HEVC, streaming H.264 verified by ffprobe. Pass |
| 7 | Different bitrates | Recording quality mode, streaming CBR 1500 kbit/s; settings checked and ffprobe measures a real bitrate in both files (stream in the CBR target range, recording not forced to 1500 kbit/s). Pass |
| 8 | Different audio mixes | Decoded recording has Roblox + Discord; decoded stream has Roblox only. Pass |
| 9 | Different application exclusions | Browser excluded from both; Discord excluded only from streaming. Pass |
| 10 | Start recording while streaming | Stream started first, then recording; both live. Pass |
| 11 | Start streaming while recording | Recording started first, then stream; both live. Pass |
| 12 | Stop recording while streaming continues | Stream stays live after recording stop. Pass |
| 13 | Stop streaming while recording continues | Recording stays active and valid after stream stop. Pass |
| 14 | Recording encoder failure | Invalid recording NVENC option while live; recording error kind encoder, stream stays live. Pass |
| 15 | Streaming encoder failure | Invalid streaming NVENC option while recording; stream error kind encoder, recording stays active and valid; combined start does not claim both started. Pass |
| 16 | Network disconnection during simultaneous operation | RTMP listener killed; stream enters reconnect, recording continues, new listener receives reconnected media, recording spans the outage. Pass |
| 17 | Insufficient disk space during streaming | Simulated free space below 64 MB; recording stops with kind disk, stream stays live, error recorded only for recording. Pass |
| 18 | Independent overlay controls | Overlay IPC start both, stop recording only, start recording, stop streaming only, stop recording. Pass |
| 19 | Independent MCP controls | Separate start/stop; real isolation checks change recording to 1080p60 H.264 and confirm streaming JSON is identical, then change streaming to 960x540 and confirm recording JSON is identical; output status/statistics/diagnostics and all six output resources readable. Pass |
| 20 | Combined profiles | VR Recording + YouTube Streaming applies 4K120 HEVC + 1440p60 H.264 and separate app audio rules; later independent changes to either output work; recording/streaming-only profiles apply. Pass |
| 21 | Resource monitoring | `get_resource_usage` with plausible CPU/memory/GPU values, live capture/recording/streaming FPS and bitrates, disk free space, real NVML GPU encoder utilization (or truthful `-1` when unavailable), `get_encoder_status` (actual NVENC on both pipelines), feasibility warnings/recommendations/limitations, 4K120 HEVC + 1080p60 H.264 check, unsupported 8K240 rejection, diagnostics. Pass |
| 22 | Configured outputs verified in files | ffprobe confirms resolution, codec, frame rate and audio in both files; decoded tones confirm mixes. Pass |

Additional checks:

- `tests/tst_output.cpp` unit tests cover built-in recording/streaming/combined profiles,
  independent audio rules, the streaming shortcut, recording validation (quality-mode
  bitrate, 4K120 capability, 8K limit, H.264 4K120 rejection), separate recording and
  streaming feasibility, low-disk blocking recording only, portal cursor_mode 1/2
  selection, and error classification.
- Sustained run: 14 seconds of simultaneous 960x540 30 FPS H.264 recording and 640x360
  30 FPS H.264 streaming with audio. Both stayed active, files had real duration
  (recording > 10 s), A/V span delta was 0.03 s (recording) and 0.08 s (streaming), and
  Nebula RSS changed from 208160 kB to 215604 kB (about 7.3 MB growth) on the final
  measured run. This is a short stability check, not a multi-hour soak.

## 10. Incomplete features and hardware limits

- **No real provider broadcast:** YouTube/Twitch publishing was not exercised with
  authorized credentials; tests use local FFmpeg RTMP ingest. RTMPS configuration and
  connection checks exist but live RTMPS publishing was not tested.
- **Encoders:** NVENC H.264/HEVC/10-bit/4K120 and CPU x264/x265 are implemented. AMD
  AMF and Intel QSV are not implemented; VAAPI is probe-only. HEVC streaming requires a
  custom destination with Enhanced RTMP HEVC; YouTube/Twitch ingest uses H.264.
- **Shared capture ceiling:** one capture pipeline serves both outputs at the maximum
  requested size/FPS. Adding an output that needs more than an already running capture
  fails with an error; stop the active output to recycle the capture. The 4K 120 FPS
  test path uses a test pattern; a real 4K 120 Hz portal capture depends on the desktop
  and compositor.
- **Settings during active output:** resolution, FPS, codec and audio routing changes
  apply to the next start of that output (live audio routing/mute/volume updates take
  effect immediately). A combined profile requires stopping both outputs first.
- **Feasibility is an estimate:** `assessOutputs`/`check_output_feasibility` use static
  probes, pixel rates, bitrate estimates and current CPU/GPU load to warn about heavy
  combinations such as 4K120 HEVC + 1440p60 H.264. They cannot promise sustained real-time
  performance and never auto-downgrade either output.
- **GPU encoder utilization:** uses NVML `nvmlDeviceGetEncoderUtilization` (or
  `nvidia-smi utilization.encoder` fallback). Unavailable values report `-1` with
  `encoder_utilization_available: false`. It is the GPU engine's busy percentage, not a
  per-output split: recording and streaming share one NVENC engine, so the UI reports
  separate output FPS/bitrate/drops and one GPU-wide encoder percentage.
- **Cursor capture:** the recording cursor toggle is passed to the portal as
  `cursor_mode` 1 (hidden) or 2 (embedded) for desktop/window capture and recycled on
  the next preview/start. VR mirror capture always hides the pointer; a custom PipeWire
  node uses whatever cursor mode that node produces. The portal dialog itself was not
  clicked in automated tests (the helper that selects cursor_mode 1/2 is unit-tested).
- **UI:** the new Recording, Shared Sources, Audio, Performance pages, TopBar and overlay
  action row build and pass `qmllint`, but were not visually inspected in this session.
  The Shared Sources page selects the single shared capture source (display, window, VR
  mirror, test pattern, PipeWire node) and explains the shared-capture model. Named
  source scenes exist in the scene store and can be created, activated or removed via
  the MCP scene tools; the GUI does not yet have a scene CRUD editor, and combined
  profiles are built-in or applied via MCP/saved full profiles rather than created in a
  dedicated UI form.
- **Sustained testing:** the automated sustained test runs 14 seconds; long multi-hour
  operation, thermal throttling and live VR capture were not verified.
- **Test hook:** `NEBULA_TEST_DISK_FREE_FILE` is a test-only environment variable used to
  simulate low disk space without filling a disk. It is not a normal user setting.
