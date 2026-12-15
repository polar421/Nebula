# Phase 3 — Advanced PipeWire Audio Routing

Phase 3 extends the existing Phase 1/2 audio engine. It does not add a second
recorder or change the user's PipeWire configuration. PipeWire remains the source of
truth for devices, microphones and application streams; the engine only adds capture
streams and mix buses.

## 1. Routing design

```
PipeWire graph
  Audio/Sink monitors ─┐
  Audio/Source (mics) ─┼─► one PipeWireAudioSource per source (48 kHz stereo f32)
  Stream/Output/Audio ─┘             │
                                    ▼
                   per-source shared ring buffers
                            │
              ┌─────────────┴─────────────┐
              ▼                           ▼
      Recording mixer              Streaming mixer
      (own routes/volumes)         (own routes/volumes)
      mic DSP per profile          mic DSP per profile
              │                           │
       4 AudioBus rings             4 AudioBus rings
              │                           │
   enabled tracks → AAC/Opus → MKV     streaming encoder
```

- **One capture per source.** A microphone, sink monitor or application stream is
  captured once and fanned out to both profiles. Application channels are keyed by a
  unique `app:<nodeName>#<nodeId>` channel, so several streams from the same process
  or application name remain separate sources while still sharing saved routing.
- **Two independent buses.** Recording and streaming have separate profile state,
  exclusions, volume/mute settings and `AudioBus` ring buffers. A change to Discord's
  recording volume or mute never changes the streaming mix. Both mixes sum the same
  source rings on one 48 kHz clock so track lengths stay aligned with video.
- **Sink monitor capture.** Desktop audio captures the monitor of the selected output
  sink using PipeWire's native capture API with `stream.capture.sink=true`. The target
  is resolved by node name; the session manager (WirePlumber) links the capture to the
  monitor ports. The system default output is never changed.
- **No duplicate capture when app streams cover desktop.** When application routing is
  enabled and the selected sink has live application streams, the desktop monitor is
  not added for that profile; otherwise the monitor is used as the fallback. An
  excluded application's stream channel is skipped, not hidden inside a desktop mix.
- **Stable application identity.** A live row carries `application.name`,
  `application.id` when PipeWire exposes it, `application.icon-name`, PID, node name,
  output device, stream state and level. Saved routing is matched in this order:
  `appId`, then application name, then node name. Offline applications keep their saved
  rows and can be edited through the UI/MCP. A restarted application with a different
  node name and PID gets its saved routing back.
- **No system audio changes.** Nebula does not create persistent virtual sinks or
  replace default devices. It creates no feedback links; microphone monitoring is
  optional and off by default. The target application stream is captured in parallel
  with its normal output, so playback continues through the user's headphones or
  speakers.

## 2. Features

### Application audio and mixers
- Three routing modes per profile: `include_selected`, `exclude_selected`,
  `capture_all`. The legacy `appsFollowDefault` flag is migrated to the same model.
- Per-application row: icon, name, identifier, PID, output device, live state, level,
  recording toggle/volume/mute and streaming toggle/volume/mute.
- Per-profile desktop source, microphone, application bus and additional sources with
  volume, mute and enable controls.
- Per-source volume and enable tools change either mix independently. Exclusions are
  per profile and are never copied between them.
- Removing or stopping a stream drops its capture channel without stopping an active
  recording. Changes to routing apply live to the running mixer.

### Microphone
- Independent microphone node, volume, mute and enabled state per profile.
- Built-in `MicProcessor` per profile: channel selection (stereo/left/right/mono),
  gain, adaptive noise reduction, noise gate and compressor. No external plugins are
  required.
- Input monitoring is available per profile with its own volume, routed to the active
  output through `pw-cat --playback --raw` at 48 kHz stereo f32.
- Microphone probing, switching, disconnect detection and warnings. A disconnected
  microphone does not stop the recorder; selecting another device reopens capture.

### Devices
- Native PipeWire monitor lists input and output devices with labels, node names,
  sample rate, channel count, connection status, current stream state, defaults and
  whether each is selected for recording or streaming.
- Per-profile input/output selection, independent defaults, explicit refresh, channel
  configuration and disconnect warnings. A selected device that disappears stays
  selected as a saved preference with a warning until the user selects another one.
- Device hotplug connects/disconnects are handled without a crash or recorder stop.

### Multitrack recordings
- Up to four named tracks. Each track has enabled, volume, mute, desktop/microphone/
  application flags and optional explicit application assignment (`app_names`).
- Only enabled tracks are muxed. Every enabled track is encoded independently to AAC
  or Opus and written as its own Matroska audio stream with the track title as stream
  metadata.
- A muted track is still written as silence so the track layout is preserved.
- Disabling/removing a track and changing names/titles change what the next session
  writes; the track layout is validated before recording starts.

### Audio quality
- Recording and streaming quality are stored separately.
- AAC at 44.1/48 kHz in mono or stereo; Opus at 48 kHz in mono or stereo. Default:
  AAC, 48 kHz, stereo, 192 kbit/s (recording) / 160 kbit/s (streaming).
- `Config::validateAudioQuality` rejects unsupported combinations before saving or
  applying them. Opus at 44.1 kHz is rejected; Opus recordings remain Matroska, and
  MP4 remuxing of Opus is refused rather than producing a broken file.
- Encoding uses FFmpeg `libswresample` for sample-rate/channel conversion and
  `libavcodec` for AAC/Opus.

### Audio UI
The **Audio** page has five sections:

1. **Audio devices** — inputs and outputs, defaults, selection per mix, rate/channel
   information, refresh and warnings.
2. **Recording audio** — recording mixer, microphone DSP, quality and levels.
3. **Streaming audio** — independent streaming mixer, microphone DSP, quality and levels.
4. **Application audio** — per-application recording/streaming toggles, volumes, mutes,
   icons and live meters.
5. **Audio tracks** — track names, enable/disable, volume, mute, source/app assignment
   and add/remove.

All controls update the same `AppController` settings used by MCP, and routing changes
are synced to the live `AudioEngine`.

## 3. MCP tools and resources

All 30 Phase 3 audio tools are registered in `ControlTools` and implemented through
`Control`/`AppController`:

- **Devices:** `list_audio_devices`, `get_audio_device`,
  `set_audio_input_device`, `set_audio_output_device`, `refresh_audio_devices`
- **Applications:** `list_audio_applications`, `get_application_audio`,
  `set_application_audio`, `set_application_volume`, `set_application_mute`,
  `set_audio_exclusions`
- **Mixers:** `get_recording_audio_mix`, `set_recording_audio_mix`,
  `get_streaming_audio_mix`, `set_streaming_audio_mix`,
  `set_audio_source_volume`, `set_audio_source_enabled`
- **Microphone:** `get_microphone_settings`, `set_microphone_settings`,
  `set_microphone_mute`, `set_microphone_gain`
- **Tracks:** `get_audio_tracks`, `set_audio_tracks`, `create_audio_track`,
  `delete_audio_track`, `assign_audio_source_to_track`
- **Diagnostics:** `get_audio_status`, `get_audio_levels`, `get_audio_routing`,
  `get_audio_diagnostics`

Resources: `audio://devices`, `audio://applications`, `audio://recording-mix`,
`audio://streaming-mix`, `audio://microphone`, `audio://tracks`, `audio://status`,
`audio://routing`. All return live JSON; resource update notifications are sent after
audio changes.

Tools validate devices, application rows and quality combinations before applying
changes, and return structured errors such as `not_found`, `invalid_argument`,
`conflict` or `confirmation_required`. A success response means the controller saved
and synced the change; for live capture, use `get_audio_levels` or
`get_audio_diagnostics` to confirm PipeWire channels are producing audio.

## 4. Testing

Unit tests in `tests/tst_audio.cpp` (25 tests) cover:

- routing mode include/exclude/capture-all and per-profile exclusion independence;
- saved routing matching by `appId`, name, restart node names and offline entries;
- settings round-trip, sanitization, legacy migration and quality validation;
- per-profile application mute/volume, source enable/volume and mix controls;
- `MicProcessor` channel selection, gain, gate, compressor and noise suppression;
- track names, volume, assignment and enabled-track selection;
- AAC/Opus encoder open/encode at 48 kHz and 44.1 kHz stereo/mono (Opus 48 kHz only).

`tests/audio_integration.py` is a real PipeWire + external MCP test. It starts the
built binary in MCP mode, creates a temporary null sink, a `pw-loopback` virtual
microphone and three synthetic PipeWire application streams (`pw-cat`) with distinct
tones and application properties. It inspects captured MKV files with FFmpeg/ffprobe
and measures per-frequency amplitude, RMS, track lengths, titles and sync. It covers
the 21 required scenarios:

| # | Scenario | Real check |
|---|---|---|
| 1 | Detect PipeWire devices | `list_audio_devices`, `get_audio_device`, virtual mic/sink present with rate/channels/status |
| 2 | Detect running audio applications | live rows with name, `appId`, icon, PID, output device |
| 3 | Capture desktop audio | record selected virtual sink with apps disabled; all three tones appear in the MKV |
| 4 | Capture individual application audio | include-selected Roblox only; only Roblox tone appears |
| 5 | Include selected apps in recording | same capture, verified by tone analysis |
| 6 | Exclude selected apps from recording | exclude-mode recording contains Roblox+Browser, not Discord |
| 7 | Include selected apps in streaming | streaming bus level for live Discord |
| 8 | Exclude selected apps from streaming | Roblox only in recording while streaming bus is silent |
| 9 | Independent recording/streaming mixes | same source has separate gains; mute in recording leaves streaming audible |
| 10 | Change application volume | recorded RMS changes to ~0.25× with volume 0.25 |
| 11 | Mute individual application | muted Discord absent from the file; unmute while recording adds it live |
| 12 | Switch microphones | virtual mic list, independent per-profile mic selection and DSP settings |
| 13 | Microphone disconnection | stopping the virtual mic raises warning; recording stays active; switching recovers |
| 14 | Headset/output disconnection | destroying a selected virtual output raises warning; recording continues; switching recovers |
| 15 | Multitrack recording | three enabled tracks with titles and per-app tones; disabled track omitted; muted track is silent |
| 16 | Audio/video synchronization | audio track spans match video span within tolerance |
| 17 | Routing persists after restart | restart binary with same config; modes, sink, mic, quality, tracks and per-app routing restored |
| 18 | Preferences return when apps reopen | new stream node name/PID receives saved gains; live capture reaches mixer |
| 19 | Audio while recording | recording continues while routing, mute and unmute change live |
| 20 | Audio while streaming | independent streaming mix bus captures live app audio (RTMP network publish not exercised) |
| 21 | MCP tools with external client | all 30 audio tools and 8 audio resources exercised/validated via stdio MCP |

Additional checks in the integration run: Opus 48 kHz and AAC 44.1 kHz mono MKV output,
quality validation rejection (Opus 44.1 kHz leaves old setting intact), track create/
delete/assign tools, refresh devices, offline saved rows and unchanged system default
output.

Run the integration test alone:

```bash
python3 tests/audio_integration.py --bin build/nebula
cd build && ctest -R audio_routing --output-on-failure
```

The existing `tests/mcp_client.py` was extended to require all Phase 3 audio tools and
resources; it still covers the Phase 1/2 recording, streaming, video, VR, profile and
overlay paths. `ctest` runs unit, recovery, recorder, MCP and real audio-routing tests.

## 5. Verified results

On the reference machine (CachyOS, PipeWire, WirePlumber, HyperX Cloud III Wireless
default output, virtual test sink/source):

- `cmake --build build -j6` succeeds.
- `qmllint` on `src/qml/*.qml` succeeds.
- `ctest --output-on-failure`: all suites pass, including `audio_routing`.
- `tests/audio_integration.py`: all 21 scenario checks pass with real PipeWire audio
  capture and FFmpeg analysis; the system default output is unchanged at the end.

## 6. Honest limitations

- Real Roblox, Discord, Firefox and Helium clients were not available in this
  environment. The tests use real PipeWire streams with equivalent
  `application.name`/`application.id`/`application.icon-name` properties and real
  audio tones. Application icons come from the icon theme/icon provider when a matching
  icon exists.
- Streaming was verified through the independent streaming audio bus and live levels.
  No RTMP server was available, so a live network publish (and the encoded FLV audio
  track on a real stream) was not exercised end-to-end.
- Device hotplug was tested by creating/destroying PipeWire virtual devices and a
  virtual microphone, not by physically unplugging the HyperX headset.
- Input monitoring code launches `pw-cat --playback` to the selected output; the
  player path is implemented and cleaned up on stop, but audible monitoring through
  speakers/headphones was not listened to in this automated session.
- Microphone DSP behavior is covered by unit tests and the processing is applied per
  profile; perceived noise-suppression/compression quality was not subjectively
  evaluated with a live human voice.
- Desktop capture follows the selected output sink's monitor. Applications routed to a
  different sink are captured only when their own application stream is included.
- Opus is limited to 48 kHz by the codec; 44.1 kHz Opus is rejected. Opus recordings
  stay in Matroska (MP4 remux is not offered for Opus).
- Recording still uses at most four tracks, matching the existing engine design.
