# Dependencies

## Verified on the reference machine

CachyOS (Arch rolling), KDE Plasma 6.8.3, Wayland, NVIDIA RTX 3060 12 GB (driver
620.73.04), Intel i5-9600K, PipeWire 1.6.12, Qt 6.12.1, CMake 4.5.1, FFmpeg 9.1.

| Package | Verified version | Used for |
|---|---|---|
| qt6-base | 6.12.1 | Core, Gui, D-Bus, Concurrent |
| qt6-declarative | 6.12.1 | QML, Quick, Quick Controls |
| qt6-svg | 6.12.1 | SVG icons |
| qt6-tools | 6.12.1 | QML tooling (build only) |
| ffmpeg | 9.1 | libavcodec / libavformat / libavutil / libswscale / libswresample |
| pipewire | 1.6.12 | `libpipewire-0.3`, `libspa-0.2` |
| xdg-desktop-portal | 1.22.1 | ScreenCast interface |
| xdg-desktop-portal-kde | 6.8.3 | The KDE implementation of the portal |
| kwin | 6.8.3 | Compositor (supplies the frames) |
| kglobalaccel | 6.32.0 | Global overlay, recording and screenshot hotkeys |
| layer-shell-qt | 6.8.3 | Overlay above windows and fullscreen on KDE Wayland |
| kscreen | 6.8.3 | KDE primary display and output list through `kscreen-doctor -j` (optional runtime) |
| nvidia-utils | 620.73.04 | NVENC via the driver, NVML for monitoring |
| cmake / ninja | 4.5.1 / 1.13 | Build |
| pkgconf | 3.x | Finds PipeWire and FFmpeg |
| gcc | 16.2 | C++20 |

## Install on Arch based distributions

```bash
sudo pacman -S --needed base-devel cmake ninja pkgconf \
    qt6-base qt6-declarative qt6-svg qt6-tools \
    ffmpeg pipewire xdg-desktop-portal xdg-desktop-portal-kde \
    kglobalaccel layer-shell-qt kscreen nvidia-utils
```

On GNOME use `xdg-desktop-portal-gnome`; on wlroots compositors use
`xdg-desktop-portal-wlr` (it exposes monitors, not individual windows).

## Other distributions

- Debian/Ubuntu: `qt6-base-dev qt6-declarative-dev libqt6svg6-dev qt6-tools-dev
  libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev
  libpipewire-0.3-dev libspa-0.2-dev xdg-desktop-portal xdg-desktop-portal-kde
  libkf6globalaccel-dev liblayershellqtinterface-dev`
- Fedora: `qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtsvg-devel
  qt6-qttools-devel ffmpeg-devel pipewire-devel xdg-desktop-portal
  xdg-desktop-portal-kde kf6-kglobalaccel-devel layer-shell-qt-devel`

The code only uses APIs available in Qt 6.5 or newer and FFmpeg 6 or newer.
KGlobalAccel and LayerShellQt are optional at build time. When CMake finds both, the
overlay uses the KDE global shortcut service and a layer-shell surface on KDE Wayland.
When they are missing, the build still succeeds and the UI reports the reduced
backend instead of pretending the feature works.

Only Arch Linux/CachyOS was built and run for this report. Package names for
Debian/Ubuntu and Fedora are provided as setup guidance, not as tested
compatibility claims; `libsecret` (Arch) is optional for keyring credential storage
and development headers may have different names on those distributions.

## Hardware and encoder support

| Hardware / encoder | Status in Nebula 1.0.0 | Notes |
|---|---|---|
| NVIDIA NVENC H.264 / HEVC | Implemented, tested on RTX 3060 12 GB | Requires the proprietary NVIDIA driver and FFmpeg NVENC support; 10-bit and 4K120 are gated by the capability probe |
| Software x264 / x265 | Implemented, tested | Fallback on every CPU; heavier CPU load (see PHASE7.md) |
| AMD VAAPI | Probe only | Capability output and streaming validation both report it as not usable for encoding; no AMD GPU was available for testing |
| AMD AMF | Not implemented | Reported honestly as unavailable |
| Intel VAAPI | Probe only | Capability output and streaming validation both report it as not usable for encoding |
| Intel QSV | Not implemented | Reported honestly as unavailable |
| NVIDIA GPU telemetry | NVML, fallback `nvidia-smi` | CPU and system memory always available; AMD/Intel GPU telemetry unavailable |
| Consumer NVENC session limits | Not reliably detectable | Use the localhost simultaneous benchmark as a practical check |

## Installation and release packaging

Requirements: a 64-bit Linux Wayland desktop (KDE Plasma recommended), PipeWire,
Qt 6.5+, FFmpeg 6+, a ScreenCast portal for desktop/window capture, and optional
KDE components (`kglobalaccel`, `layer-shell-qt`, `kscreen`) for the overlay and
hotkeys. See the README for install commands, first run, profiles, MCP setup and
troubleshooting.

Release build (current x86_64 system):

```bash
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DNEBULA_BUILD_TESTS=OFF -DNEBULA_INSTALL_LOCAL=OFF
cmake --build build-release -j$(nproc)
DESTDIR=/tmp/nebula-stage cmake --install build-release --prefix /usr
```

`packaging/PKGBUILD` is updated to 1.0.0 with KDE/libsecret optional dependencies
and installs the built binary, desktop entry and icon through CMake. `makepkg`
itself was not run here (no package signing/clean chroot environment); verify it
on the target Arch/CachyOS system.

## Optional at runtime

| Component | Effect when missing |
|---|---|
| `libnvidia-ml.so.1` (NVML) | GPU stats fall back to `nvidia-smi`, then to "not available" |
| NVENC | Encoder falls back to x264/x265 |
| `xdg-desktop-portal-kde` (or another ScreenCast portal) | Only the test pattern can be captured |
| WiVRn / Monado / SteamVR | The VR page reports no runtime |
| KGlobalAccel (`kglobalaccel`) | No global hotkeys; the overlay opens from MCP or the app only. Other desktops report unavailable either way. |
| LayerShellQt (`layer-shell-qt`) | The overlay opens as a normal always-on-top window and can sit below a fullscreen game. |
| KScreen (`kscreen-doctor`) | **Primary Display** uses Qt's primary screen instead of KDE's priority-1 display; specific monitor selection still works. Disconnect detection still comes from Qt screen signals. |

## Why these and not others

- **libobs**: not packaged here, and its plugin model is unnecessary for one capture
  and two outputs.
- **XDG Desktop Portal**: the only supported way to capture the screen on Wayland.
  X11 screen grabbing is deliberately not supported; the app targets Wayland.
- **PipeWire directly**: `pactl`/`pw-cli` subprocesses would add latency, polling and a
  process per query. The registry and streams are used directly instead.
- **FFmpeg libraries**: NVENC through FFmpeg is the same codec API as the SDK, without
  vendoring `nv-codec-headers` or writing CUDA interop for the first version.
- **NVML via `dlopen`**: no build dependency on the NVIDIA SDK; the binary still runs on
  machines without an NVIDIA GPU.
- **KGlobalAccel and LayerShellQt**: these are the supported KDE Wayland interfaces for
  a global hotkey and an overlay above fullscreen windows. An X11 key grab does not work
  on Wayland, and the portal `GlobalShortcuts` interface is not implemented in this
  build. Both libraries are optional so the application still builds without KDE; the
  UI then reports which backend is missing.
