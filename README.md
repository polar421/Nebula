# Nebula

**A personal Linux recording and streaming application developed entirely with AI.**

## About

Nebula is a personal software project focused on screen recording, live streaming, audio
management, and VR capture. It is a native Qt 6 / QML application with PipeWire capture
and audio, FFmpeg encoding and RTMP publishing, and optional KDE Plasma Wayland
integration. It is not an OBS fork and does not use libobs or OBS plugins.

The entire application was developed using AI tools. AI was used throughout the software
development process, including code generation, architecture, implementation, debugging,
and documentation.

This is an independent personal project, not a commercial product or professionally
maintained team project.

## Features

### Screen recording and recording library

- Capture the desktop, a single window, a VR mirror window, a test pattern, or a
  PipeWire video node through the XDG Desktop Portal.
- H.264 and HEVC recording, including 8-bit and 10-bit HEVC where the encoder supports it.
- Matroska (`.mkv`) output with crash journals; optional MP4 remux.
- Resolution, frame rate, bitrate/quality, scaling, crop, aspect ratio, colour range,
  keyframe interval, cursor option, and file splitting controls.
- Recording library with metadata, thumbnails, search/sort, rename, and guarded
  deletion of recognized recordings.
- Automatic recovery of interrupted recordings into a playable MKV. The original file
  is kept.
- Recording-only settings and controls independent from streaming.

### Audio routing and mixing

- Native PipeWire device and application stream monitoring.
- Separate recording and streaming mixers with independent routing, volumes, and mutes.
- Per-application audio controls with include-selected, exclude-selected, and capture-all
  modes.
- Microphone selection, gain, mute, channel selection, noise reduction, noise gate,
  compressor, and input monitoring.
- Up to four named multitrack audio tracks with per-source and per-application
  assignment.
- AAC and Opus support; Opus is limited to 48 kHz and Matroska output.
- Live level meters and device disconnect warnings.

### Live streaming

- RTMP/RTMPS publishing to YouTube, Twitch, and custom destinations through FFmpeg.
- Saved destinations, connection tests, stream-key storage in the system keyring
  (`secret-tool`) when available, and an owner-only fallback.
- CBR, VBR, and automatic bitrate modes, presets, scaling, reconnection with backoff,
  and error classification.
- Independent streaming video and audio settings; simultaneous recording and streaming
  with different resolutions, frame rates, codecs, and audio mixes.
- **Unverified:** automated tests use local FFmpeg RTMP listeners and synthetic PipeWire
  sources. Real YouTube/Twitch broadcasts, RTMPS publishing, and the portal screen picker
  have not been verified end-to-end.

### VR capture and WiVRn integration

- WiVRn/OpenXR/OpenVR runtime, headset, session, application, and mirror-window
  detection through documented local interfaces.
- Desktop window/display capture of a VR game through the normal portal pipeline, with
  resolution and upscaling warnings.
- VR audio routing, VR profiles, per-game profile matching, diagnostics, and capture
  recovery options.
- **Experimental / unverified:** VR integration has been tested with simulated
  WiVRn/OpenXR state and real capture/encode/RTMP pipelines, not with a physical
  headset. Direct OpenXR eye-buffer capture and stereo/separate-eye capture are **not
  implemented**. There is no in-headset overlay.

### In-game overlay

- Full-screen overlay over games on KDE Plasma Wayland using LayerShellQt, with a
  normal always-on-top fallback window on other desktops.
- Global shortcuts through KGlobalAccel on KDE; shortcut support is unavailable on
  desktops without it.
- Overlay display selection with monitor preview, disconnection handling, dimming,
  element visibility, scale, and test mode.
- Recording, streaming, VR, performance, profile, and quick-action controls.
- Capture exclusion through KWin on KDE Wayland only.
- **Not implemented:** Instant Replay. The overlay card is shown as unavailable and
  disabled; there is no replay buffer yet.

### Profiles, performance, and diagnostics

- Built-in and user profiles for recording, streaming, VR, and combined setups.
- Profile duplicate, rename, categories, default profile, export/import with stream
  keys and URLs stripped, and per-game/application assignments.
- Per-game detection from process/application identifiers, with automatic switching
  that avoids interrupting active outputs.
- Performance page with CPU, GPU, VRAM, encoder, capture, disk, network, and VR metrics,
  recommendations, optional conservative auto-optimization, and benchmark reports.
- Hardware capability detection with honest encoder reporting.
- Hardware encoding: NVIDIA NVENC H.264/HEVC (including 10-bit HEVC where supported)
  and CPU x264/x265. **AMD VAAPI and Intel VAAPI are probe-only** and are not usable for
  encoding. AMD AMF and Intel QSV are **not implemented**.

### MCP integration

- Built-in Model Context Protocol server over STDIO (`nebula mcp`), with 202 unique
  tools, 56 resources, and 5 prompts.
- One authoritative engine shared by the GUI and headless MCP clients over a per-user
  local socket. Additional MCP processes attach as bridges and keep their own session
  permissions.
- Permission modes: `read-only`, `controlled` (default), and `full`.
- Host approval for sensitive actions, guarded deletion of recognized recordings only,
  confirmation for destructive tools, and redaction of stream keys and URLs from
  responses, logs, and action records.
- Scoped Automated Testing Mode for localhost/temporary testing; it never authorizes
  public broadcasts or production credentials.
- See [docs/MCP.md](docs/MCP.md) for setup, tool groups, permissions, and safety details.

### Command line

| Command | Purpose |
|---|---|
| `nebula` | Start the desktop application. |
| `nebula --probe` | Detect the GPU and encoders, then exit. |
| `nebula --self-test --seconds 4` | Record the test pattern and verify the file. |
| `nebula --recover DIR` | Repair interrupted recordings in a folder. |
| `nebula --page N` | Start on page N. |
| `nebula --demo` | Start with the test pattern preview. |
| `nebula mcp --permissions controlled` | Run the MCP server on stdin/stdout. |

## Platform and Dependencies

### Tested platform

Developed and tested on CachyOS/Arch rolling with KDE Plasma 6 on Wayland, an NVIDIA
RTX 3060 12 GB (NVENC and NVML), an Intel i5-9600K, PipeWire 1.6, FFmpeg 9.1, Qt 6.12,
CMake 4.5, and WiVRn/OpenXR configuration. Only Arch/CachyOS was built and run for the
current verification. Debian/Ubuntu and Fedora package names are provided in
[docs/DEPENDENCIES.md](docs/DEPENDENCIES.md) as setup guidance and were not tested.

### Requirements

- 64-bit Linux desktop with **Wayland** (X11 screen capture is not supported).
- Qt 6.5 or newer: Core, Gui, Qml, Quick, QuickControls2, Svg, Concurrent, DBus,
  Network, and Test (for tests).
- FFmpeg 6 or newer development libraries: libavcodec, libavformat, libavutil,
  libswscale, and libswresample.
- PipeWire and SPA development libraries.
- A working XDG Desktop Portal ScreenCast backend, such as
  `xdg-desktop-portal-kde` on KDE Plasma or `xdg-desktop-portal-gnome` on GNOME.
- CMake 3.22+, Ninja or another CMake generator, pkg-config, and a C++20 compiler.
- Optional KDE runtime components: `libkf6globalaccel`/KGlobalAccel for global shortcuts,
  `layer-shell-qt` for the overlay layer surface, and `kscreen` for KDE primary display
  selection.
- Optional `libsecret` / `secret-tool` for keyring-backed stream-key storage.
- Optional OpenXR loader and WiVRn/runtime for VR features; Nebula reads existing
  OpenXR/OpenVR configuration and does not replace it.
- NVIDIA proprietary driver for NVENC and NVML telemetry on NVIDIA GPUs. AMD and Intel
  systems can use CPU x264/x265 encoding.

### Install packages on Arch Linux / CachyOS

```bash
sudo pacman -S --needed base-devel cmake ninja pkgconf \
    qt6-base qt6-declarative qt6-svg qt6-tools \
    ffmpeg pipewire xdg-desktop-portal xdg-desktop-portal-kde \
    kglobalaccel layer-shell-qt kscreen nvidia-utils libsecret
```

For VR, also install `openxr-loader` and a runtime such as WiVRn. WiVRn, xrizer, and
OpenComposite package names vary; install current AUR packages or upstream builds.
See [docs/PHASE6.md](docs/PHASE6.md).

## Installation

### Build from source

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j$(nproc)
./build/nebula
```

A normal build installs a per-user copy to `~/.local/bin/nebula` and installs the
desktop entry and icon automatically. Start **Nebula** from the application menu or run
`~/.local/bin/nebula`.

Turn off the automatic per-user install when needed:

```bash
cmake -S . -B build -G Ninja -DNEBULA_INSTALL_LOCAL=OFF
```

Install an existing build system-wide:

```bash
sudo cmake --install build --prefix /usr
```

Build a self-contained release without tests or automatic per-user installation:

```bash
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DNEBULA_BUILD_TESTS=OFF -DNEBULA_INSTALL_LOCAL=OFF
cmake --build build-release -j$(nproc)
```

An Arch package recipe is provided in [packaging/PKGBUILD](packaging/PKGBUILD), but
`makepkg` itself was not run on the publish machine.

### First run

1. Start Nebula.
2. Click **Choose screen** and select a screen or window in the portal dialog.
3. Choose **Test pattern** to test encoding without the portal dialog.
4. Configure video on **Video** and audio on **Audio**.
5. Press **Record**. Files are saved to `~/Videos/Nebula` by default.

### Tests

```bash
cmake -S . -B build -DNEBULA_BUILD_TESTS=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

The current suite has 18 CTest entries covering unit tests, MCP contracts, shared-engine
and approval integration, PipeWire audio routing, localhost streaming, independent
outputs, VR with simulated state, profiles/performance, recording recovery, and a
sustained recording test. On the publish machine all 18 tests passed.

## Project Status

Nebula is a personal project. It is usable on the tested KDE Plasma Wayland setup, but
it is experimental in several areas, and features, configuration formats, and
compatibility may change without notice.

**Known limitations and unverified areas:**

- Instant Replay is not implemented.
- Direct OpenXR eye-buffer and stereo VR capture are not implemented.
- Real physical VR headset capture, disconnect handling, and VR mirror capture have not
  been verified; VR tests use simulated runtime state and the test pattern.
- Real public broadcasts, RTMPS publishing, and the portal screen picker have not been
  verified. Streaming tests use local RTMP listeners.
- AMD/Intel VAAPI is probe-only, and AMD AMF/Intel QSV are not implemented.
- The full GUI was built and checked with QML lint, but was not visually inspected on a
  live desktop in all phases.
- Named scene editing and combined-profile creation are available through MCP/legacy
  profile paths, not full GUI editors.
- Recording and streaming share one capture pipeline sized to the highest requested
  resolution and frame rate. Adding an output above the active capture size requires a
  restart.
- Captured frames use shared memory; direct DMA-BUF import into NVENC is not implemented.
- H.264 NVENC is limited to 4096 pixels wide; use HEVC for wider or 4K 120 outputs.
- Overlay layer-shell behavior and capture exclusion are KDE Plasma Wayland features.
- Profile sharing has no online repository.
- Benchmarks use a controlled test pattern and do not guarantee real-game performance.
- Debian/Ubuntu and Fedora packages were not tested on those distributions.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/DEPENDENCIES.md](docs/DEPENDENCIES.md),
[docs/PHASE2.md](docs/PHASE2.md) through [docs/PHASE7.md](docs/PHASE7.md), and the
[audit documents](docs/audits/full-application-audit.md) for full design notes, test
matrices, measurements, limitations, and the P2 remediation record.

## AI Development

Nebula was developed entirely with AI tools. AI was used for code generation, software
architecture, implementation, debugging, testing, documentation, and review. Human
direction was used to choose goals and review results, but the application is not a
professionally maintained team product.

When using or contributing to this personal project, review the code and test it on
your own hardware before relying on it for important recordings or broadcasts.

## License

Existing source files contain SPDX headers declaring `GPL-3.0-or-later`, and
[packaging/PKGBUILD](packaging/PKGBUILD) declares `license=('GPL-3.0-or-later')`. No
standalone `LICENSE` file is present in this repository, and no new license has been
selected for publication.
