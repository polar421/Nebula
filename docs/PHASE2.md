# Phase 2 — advanced video and recordings library

Phase 2 extends the Phase 1 recorder. The capture, audio, muxing and recovery
engines are unchanged. The new work is video configuration, rate control,
recording presets, storage rules, the recordings library and the matching MCP
surface.

## What is implemented

### Video settings

- Resolutions: 720p, 1080p, 1440p, 4K and a custom even size from 320x240 to
  7680x4320.
- Frame rates: 30, 60, 90, 120 and a custom value from 1 to 240.
- Codecs: H.264 and HEVC. NVENC is used when it opens; x264/x265 are the
  fallback. The encoder preference can force hardware or software.
- 8-bit and 10-bit colour. 10-bit is HEVC only because the available H.264
  encoders have no 10-bit mode. The UI disables the option when the probe says
  it is unavailable. Software x265 10-bit is offered when it opens.
- Full and limited colour range.
- Colour format: automatic, 8-bit 4:2:0 (`yuv420p`) or 10-bit 4:2:0
  (`p010le` on NVENC, `yuv420p10le` on CPU).
- Cursor recording toggle.
- Scaling filter: nearest, bilinear, bicubic or Lanczos.
- Encoder preset: automatic, NVENC p1-p7, or an x264/x265 preset.
- Custom encoder options as `key=value` pairs. Only a safe allow-list is kept;
  rate control, pixel format and preset keys are rejected so a saved preset
  cannot create an unplayable file.

### Rate control

- **Automatic quality** uses NVENC CQP or x264/x265 CRF. Four levels: Small
  files (CQ 28), Balanced (CQ 23), High quality (CQ 19) and Maximum quality
  (CQ 15).
- **Constant bitrate** sets the target, minimum and maximum to the same value.
  NVENC uses `rc=cbr`; x264/x265 use VBV with CBR filler.
- **Variable bitrate** uses a target with an optional minimum and maximum.
- Streaming keeps its own automatic and constant bitrate modes. Recording
  quality control is not mixed with network-adaptive streaming.

### Recording presets

Five built-in presets: Small Files, Balanced, High Quality, 4K 60 FPS and
4K 120 FPS. A built-in preset is never modified. Applying one copies its values
into the current recording settings. A user can save the current settings as a
new preset, update it and delete it. User presets are stored in the settings
file. The 4K 120 FPS preset is rejected unless the 3840x2160@120 NVENC HEVC probe
succeeds.

### Recording destination and storage

- Recordings folder with a native folder picker.
- Filename template with `{date}`, `{time}`, `{codec}`, `{resolution}` and
  `{fps}` tokens.
- Separate date and time formats, with a live filename preview.
- Free and total disk space, and a configurable low-space warning.
- A cleanup preference (enabled flag and keep-days). It is a preference only:
  Nebula never deletes a recording automatically. Every deletion needs an
  explicit confirmation in the GUI or `confirm=true` over MCP.

### Recordings library

- Thumbnail from the first decodable frame.
- Filename, date, duration, resolution, frame rate, codec, file size and
  location.
- Play with the system video player, open the containing folder, rename,
  delete with confirmation, and a details panel with the full metadata.
- Sort by date, size, duration or name, in either direction.
- Search by filename or codec.
- Refresh, and MKV/MP4 support.
- Metadata is read with FFmpeg. The file is opened read-only and is never
  changed by the library.

### File size estimation

The estimator uses the same `BitratePlanner` as the encoder. It takes
resolution, frame rate, codec, rate-control mode, bitrate and duration. Quality
and variable-bitrate results are labelled as estimates, not guaranteed sizes.

### MCP

New tools:

- `get_recording_directory`, `set_recording_directory`
- `estimate_recording_size`
- `create_video_preset`, `update_video_preset`, `delete_video_preset`

Extended tools:

- `get_video_settings` and `set_video_settings` accept scaling, encoder preset,
  custom options, CBR/VBR and the maximum quality level.
- `get_encoder_capabilities` reports limits, rate-control modes, colour formats
  and scaling filters.
- `list_video_presets` returns the five built-ins and all user presets.
- `set_video_preset` applies a preset by id or name.
- `list_recordings` supports search and sort and returns FPS, bitrate, location
  and modified time.
- `get_recording_info` returns the location and metadata.

New resources:

- `video://settings`
- `video://presets`
- `recording://library`
- `recording://storage`

`video://capabilities` now includes the video presets and the real limits.

## Verification

Run on the reference machine: RTX 3060, driver 620.73.04, 1600x900 desktop.

| Check | Result |
|---|---|
| Build | Passes |
| `ctest` | 6/6 test programs pass |
| 1080p 60 FPS H.264 | Pass, NVENC, file decodes |
| 1440p 60 FPS HEVC | Pass, NVENC, file decodes |
| 4K 60 FPS HEVC | Pass, NVENC, file decodes |
| 4K 120 FPS HEVC | Pass, NVENC, file decodes |
| 1080p 120 FPS H.264 | Pass, NVENC, file decodes |
| 1080p 60 FPS HEVC 10-bit | Pass, P010, file decodes |
| Constant bitrate 4 Mbit/s | Pass, plan reaches the encoder |
| Software constant bitrate 4 Mbit/s | Pass, x264 with filler, measured 3-5.5 Mbit/s |
| Variable bitrate 6/9 Mbit/s | Pass, plan reaches the encoder |
| Maximum quality | Pass, CQ 15 |
| 4K 120 NVENC probe | Pass on RTX 3060; other GPUs are rejected |
| App path 1080p 60 FPS H.264 | Pass through MCP start/stop, file probes as 1080p60 |
| Library delete while recording | Pass, rejected and the file stays on disk |
| Estimator with 2 audio tracks | Pass, audio and bytes count both tracks |
| User preset with `copy_current:false` | Pass, starts from defaults |
| Recording presets | Pass, built-in apply, user create/update/delete |
| Destination and filename rules | Pass |
| Library search, sort, metadata | Pass |
| Size estimation | Pass, quality mode marked as an estimate |
| MCP video and library tools | Pass, 84 tools and 22 resources |
| Playback | Every recorded test file decodes with FFmpeg |

The recorder test uses the built-in test pattern. It proves the encoder, muxer
and file are real. It does not prove a 4K monitor is attached.

## Incomplete or limited

- **4K capture is not available on this machine.** The desktop is 1600x900, so
  a 4K recording is scaled up. The 4K encoder path is tested with a 4K test
  pattern. A real 4K capture needs a 4K source.
- **4K 120 FPS** is tested with NVENC HEVC on the RTX 3060. The capability probe
  opens a real 3840x2160@120 HEVC session; the preset is rejected when it fails. It
  was not tested with a 4K 120 Hz display.
- **10-bit H.264** is not offered. The available encoders do not support it.
- **Colour formats** are limited to 4:2:0 8-bit and 10-bit. 4:2:2 and 4:4:4 are
  not exposed.
- **HDR** capture and HDR metadata are not implemented.
- **Library playback** opens the system default player. There is no embedded
  player or timeline scrubbing.
- **Thumbnails** use the first decodable frame. There is no thumbnail cache on
  disk.
- **Automatic cleanup** is a stored preference only. Nothing is deleted without
  a confirmed request.
- **Live settings changes** do not alter an active recording. The new values
  apply to the next session; the UI and MCP say so.
- **VA-API and Quick Sync** are probed but were not tested: the reference
  machine has no such hardware.
- **Streaming** still uses the Phase 1 automatic and constant bitrate paths.
  The new quality presets are for recording.
- **MCP transport** is still STDIO only. Streamable HTTP is not implemented.
