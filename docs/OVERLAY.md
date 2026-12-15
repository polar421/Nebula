# Gaming overlay

Nebula has a full-screen gaming overlay. A global shortcut opens it above the game,
and the same shortcut closes it. The layout follows the reference design: a dark,
translucent background, three cards in the centre and a vertical toolbar on the right.

The overlay is part of the desktop application. It is not a second process and it
does not copy the recording, streaming or screenshot code. Every button calls the same
`AppController` that the main window uses. The MCP tools call the same object through a
local socket.

## Open and close

| Way | Result |
|---|---|
| `Meta+Shift+Z` (default) | Open the overlay. Press it again to close. |
| `Escape` | Close the overlay. |
| The X button | Close the overlay. |
| `show_overlay`, `hide_overlay`, `toggle_overlay` over MCP | Same path as the GUI. |

When the overlay closes, the keyboard and pointer return to the application that had
focus before. This was checked with a fullscreen video player: after the hotkey action
closed the overlay, the player was the active window again.

The overlay blocks clicks and wheel events from reaching the game below while it is
visible. It does not take input while it is hidden: the window is unmapped after the
170 ms fade.

## The three cards

### Instant Replay

The card is shown, but it says that instant replay is not available in this build. The
button is disabled and the replay shortcut is empty. There is no replay buffer, so there
is nothing to fake: a working button would record nothing.

### Record

The card shows one of two states:

- **Not recording**, with a **Start recording** button.
- **Recording in progress**, with the live duration and bitrate, a red active border
  a **Stop recording** button and an independent **Start both**, **Stop recording only**
  and **Stop streaming only** action row.

A click anywhere on the card toggles recording. The state comes from the real recording
engine, so a recording started from the main window or from MCP shows here at once.

### Livestream

The card shows the real stream state and toggles the configured provider. It uses the
same `MediaSession` and stream key as the Streaming page. When no stream key is set, the
overlay shows the error from the engine instead of pretending to stream.

### VR strip

A lightweight VR strip sits below the cards and shows headset connection, active VR
runtime, running VR game, capture source, capture/recording status and streaming status.
It calls the same `AppController` VR actions as the VR page: start/stop VR recording,
start/stop streaming and open VR settings. Enabling or disabling VR mode and switching
back to desktop recording is on the VR page, not in the overlay strip. It is hidden or dimmed in test mode like the
other controls. The desktop overlay does not appear inside the headset; an in-headset
OpenXR overlay is a separate advanced feature and is not implemented. The source is
never claimed to be a direct eye-buffer view; when VR is unsupported or idle the strip
shows that state, and direct/stereo capture options remain unavailable. The strip was
built and linted with the rest of `Overlay.qml` but was not visually inspected in the
Phase 6 automated session; see [PHASE6.md](PHASE6.md).

## The toolbar

| Button | Action |
|---|---|
| Recordings | Close the overlay and open the recordings library. |
| Screenshot | Save a PNG of the latest frame of the configured capture source to the screenshots folder. |
| Settings | Close the overlay and open Settings. |

The screenshot folder is set in **Settings → Output**. The default is
`~/Pictures/Nebula`. The file name is `Nebula_YYYY-MM-DD_HH-mm-ss.png`. A toast shows
the full path. The screenshot uses the latest captured frame, so the overlay itself is
not in the image. If capture is not running, Nebula starts the configured source first.

## Settings: Overlay & Hotkeys

The Settings page has a card with this name. It contains:

- **Enable overlay**: turns the shortcut and the overlay off without deleting settings.
- **Hotkey fields** for toggle overlay, start/stop recording and screenshot. Each field
  records the next key combination. A combination that another Nebula action already
  uses is rejected with the name of that action. **Reset** restores the built-in default.
- **Instant Replay** hotkey field, disabled until replay exists.
- **Overlay Display**: choose **Primary Display** or one specific connected monitor.
  The list shows the monitor name, manufacturer and model, resolution, refresh rate,
  position, primary marker and connection state from the real Qt/KScreen data. The
  choice is saved in the settings file and never follows the cursor or the focused
  monitor.
- **Monitor preview**: a scaled map of the connected displays in their real layout.
  The selected monitor has the accent border. Click a monitor tile or the picker to
  select it. A disconnected saved display leaves no tile selected and shows the warning.
- **Test Overlay**: opens the same overlay in test mode on the selected display. Test
  mode shows a `TEST OVERLAY · no recording or streaming` banner, disables the card and
  toolbar actions, and has a Close button. It does not start recording or streaming and
  it does not change the saved selection.
- **Background dimming**: 20 to 100 percent.
- **Overlay scale**: 80 to 125 percent (default 100).
- **Elements**: independently show/hide replay status, recording, streaming, VR,
  performance indicators, quick actions, profile selector and screenshot button.
  Hidden elements are not rendered, keeping the overlay lighter.
- **Hide from recordings and streams**: exclude the overlay from KWin capture on KDE
  Wayland.
- **Reset overlay settings**: restores overlay defaults without touching recording,
  streaming or profile settings.
- **Status**: the overlay backend, the shortcut backend and the capture-exclusion state.

Defaults:

| Action | Default |
|---|---|
| Toggle overlay | `Meta+Shift+Z` |
| Start/stop recording | `Meta+Shift+F9` |
| Start/stop streaming | `Meta+Shift+F11` |
| Screenshot | `Meta+Shift+F10` |
| Instant Replay | unset |

`Meta` is the Super key. All settings are saved to `~/.config/nebula/settings.json`
and are applied again on the next start.

## Overlay display selection

The overlay has exactly one target display. It opens there when the global shortcut,
the tray, the overlay MCP tools or the Test Overlay button asks for it.

### Stable display identity

A saved selection stores a stable `display_id` plus the connector, manufacturer, model
and serial when they are available. The id is built in this order:

1. `edid:<manufacturer>|<model>|<serial>` when EDID identity is usable.
2. `model:<manufacturer>|<model>|<connector>` for panels without a serial. Two identical
   monitors stay separate because the connector is part of the id.
3. `connector:<name>` when no model data exists.
4. `unknown:display` only when nothing else is available.

Resolution, refresh rate and screen index are never part of the identity. When a saved
selection is resolved, Nebula tries the exact id, then the connector, then a unique
serial, then a unique manufacturer/model pair. A legacy `monitorName` or index is
resolved once and rewritten with the new identity fields. The special id `primary`
means "whichever display KDE currently marks as primary".

On KDE Wayland the primary flag is read from `kscreen-doctor -j` priority 1, with Qt's
`primaryScreen()` as the fallback. On this reference session Qt reported HDMI-A-1 as
primary while KDE marked DP-1; using KScreen keeps **Primary Display** consistent with
the KDE display settings.

### Availability and disconnect handling

If the selected display is not connected:

- The overlay refuses to open. It does not substitute the primary, the focused or the
  cursor display.
- An already open overlay is hidden.
- A notification explains which display is unavailable and that another display can be
  chosen; the Settings card shows the same warning.
- The saved id and its connector/EDID fields are kept. The selection is not rewritten to
  another monitor.
- When the same display returns, the saved selection matches again and the overlay opens
  on it.

The display list is refreshed from Qt screen signals, a 3-second signature check, and a
watch on the KDE `kwinoutputconfig.json` file. A timer refresh covers resolution,
refresh-rate and scaling changes that do not add or remove a screen.

### Changing the selection while the overlay is open

A mapped layer-shell surface is not moved reliably by calling `LayerShellQt::setScreen()`
alone. Nebula hides the surface, changes its screen and layer-shell output, resizes it to
the new available geometry, and shows it again. The MCP result reports
`applied_to_overlay: true` only after that show succeeded and the overlay really uses the
new monitor. If the overlay is hidden, `set_overlay_display` returns
`selection_saved: true` and `applied_to_overlay: false`; the next open uses the new
selection.

### Geometry, scaling and orientation

The surface is anchored to all four edges of the selected output. Margins use the
difference between the output geometry and `QScreen::availableGeometry()`, so panels and
reserved edges are respected. Content is centered in the available area. The foreground
layout scales down as one piece when the logical screen is smaller than 1280x720; this
covers fractional scaling that leaves a 1600x900 output at 800x450 in Qt coordinates,
without changing the layout on normal screens. There is no X11 position call on KDE
Wayland.

## Global shortcuts

On KDE Plasma, the overlay uses KGlobalAccel from KDE Frameworks 6. The actions live in
the `nebula` component. KGlobalAccel works while another application or a fullscreen
game has focus, and it works while recording or streaming, because it is a compositor
service and not a key grab in the Nebula window.

Nebula checks a new combination against its own other actions and against the
KGlobalAccel registry. It does not steal a key from another application silently. A
conflict is reported in the hotkey field.

Other desktops report **Global shortcuts unavailable** instead of falling back to an X11
key grab. The XDG Portal `GlobalShortcuts` interface is the cross-desktop alternative,
but it is not implemented in this build.

## Window backend

| Session | Backend | What it means |
|---|---|---|
| KDE Plasma Wayland with `layer-shell-qt` | LayerShellQt | The surface is anchored to all four edges of the chosen output, on the overlay layer, with no exclusive zone. It is above normal windows and above fullscreen windows where the compositor allows it. |
| Other Wayland desktops | Frameless always-on-top toplevel | The overlay works as a normal window. A fullscreen game can cover it, depending on the compositor. |
| X11 | Toplevel | Same as above; global shortcuts are unavailable. |

The active backend is written to the log at start, shown in the Settings card and
returned by `get_overlay_status`. The `NEBULA_OVERLAY_TOPLEVEL=1` environment variable
forces the toplevel backend for testing.

## Hide from recordings and streams

On KDE Wayland, Nebula loads a small KWin script through the supported
`org.kde.kwin.Scripting` D-Bus interface. The script sets `excludeFromCapture` on the
overlay surface only (class `nebula`, empty caption). This makes the overlay disappear
from KWin screen capture and screenshots while the game stays in the recording.

The setting is refused on other compositors. Nebula does not use private Plasma
protocols and does not write a KWin window rule. A window rule cannot match a
layer-shell surface by title, and a class-only rule would also hide the main window.
Older Nebula builds wrote such a rule; the current build removes it once.

The overlay is normally excluded. The Settings card reports **hidden from capture** or
**visible to capture**, and `get_overlay_status` returns
`hide_from_capture_status`. The VR capture status and `vr://capture-settings` also
report `overlay_excluded`; an exclusion warning is shown if it is off. Capture exclusion
is a KDE Wayland feature and only applies to the desktop overlay surface, not to the
headset image. Actual overlay absence in real recorded mirror footage was not visually
re-verified in Phase 6.

## MCP

The overlay adds 18 tools:

| Tool | Use |
|---|---|
| `show_overlay`, `hide_overlay`, `toggle_overlay` | Control visibility. |
| `get_overlay_status` | Visible state, backend, monitor, capture exclusion, shortcuts backend, screenshot folder. |
| `get_overlay_settings`, `set_overlay_settings` | Enabled state, hotkeys, dimming, capture exclusion and legacy monitor fields. |
| `get_global_shortcuts`, `set_global_shortcut`, `reset_global_shortcut` | Read, change and reset hotkeys. |
| `get_overlay_monitor`, `set_overlay_monitor` | Legacy compatibility. `-1` now means the primary display, not the cursor. Use the display tools below. |
| `list_displays` | Every connected display with id, connector, manufacturer, model, serial, resolution, refresh rate, position, scale, primary and selected flags. |
| `get_overlay_display` | The saved selection, its recorded identity fields, availability, and the screen the overlay is showing on. |
| `set_overlay_display` | Select an id from `list_displays` or `primary`. Reports `selection_saved`, `applied_to_overlay` and `overlay_screen`. |
| `get_display_information` | Full information for one display id, or all displays when id is omitted. |
| `get_display_status` | Selected display, availability, reason text, connected count, display list and overlay screen. |
| `test_overlay_display` | Open test mode on the selected display, or on an optional `id` without changing the saved selection. Returns `test_mode`, `recording` and `streaming`; both are false. |
| `refresh_displays` | Rescan displays and return the current list. |

The resources `overlay://status` and `overlay://displays` return the overlay status and
the display selection/availability data. The display tools need the desktop application
running because they talk to its real overlay window; the headless MCP server reports
`desktop_app_running: false` instead of claiming a change.

The desktop application must be running for these tools: the overlay is a window of
that process. The MCP server connects to it over a local socket
(`$XDG_RUNTIME_DIR/nebula-overlay-<uid>.sock`), so both sides share one settings file
and one overlay. There is no second overlay process. Without the desktop app, the
read-only calls return the local settings with `desktop_app_running: false`, and the
show/hide calls return `overlay_unavailable`.

## Performance

- There is one process and one overlay window. The window is hidden when the overlay is
  closed, so Qt Quick renders nothing for it.
- The overlay does not run a timer or an animation while hidden. The only animation is
  the 170 ms fade.
- The screenshot reuses the latest captured frame. If capture is not running, Nebula starts the configured source once; it does not open a second capture stream.
- The QML scene is static except for the recording and streaming timers, which update
  once per second.

Measured on the reference machine with the overlay hidden and then open and idle:
about 1.9 percent of one CPU core for the whole application in both cases (19 clock
ticks in 10 seconds at 100 Hz), including PipeWire audio monitoring. The overlay added
no measurable CPU at idle. GPU utilisation was also the same with the overlay hidden
and open (about 38 percent in both cases, caused by the rest of the desktop), so no
overlay-specific GPU load was visible. The QML scene is static when nothing changes, so
Qt Quick has no continuous render loop.

## Test matrix

Verified on CachyOS, KDE Plasma 6.8.3, KWin Wayland, RTX 3060, two screens:
HDMI-A-1 1600x900 @ 60 Hz at (0,180) and DP-1 1920x1080 @ 165 Hz at (1600,0), with
KDE primary on DP-1 and Qt `primaryScreen()` reporting HDMI-A-1:

| Check | Result |
|---|---|
| Build and QML lint | Pass |
| Settings round trip and sanitising tests | Pass |
| Overlay renders with the three cards and toolbar | Pass, screenshots inspected |
| Open and close through the KGlobalAccel action | Pass; the action is the same one the compositor calls for the key |
| Same shortcut opens and closes | Pass |
| Overlay over a fullscreen video player | Pass on DP-1 |
| Dimming covers only the chosen screen | Pass |
| Close returns focus to the fullscreen player | Pass; the active-window capture showed the player |
| Open on Monitor 1 (DP-1) and Monitor 2 (HDMI-A-1) | Pass; KWin reported exactly one overlay window on the selected output, full output geometry |
| Overlay never appears on the other monitor | Pass; capture-exclusion off screenshots showed dimming only on the selected screen, KWin window output on the other |
| Change monitor while the overlay is open | Pass; DP-1 to HDMI-A-1 and back recreated the surface, logged `open=false` then `shown on ...`, MCP returned `applied_to_overlay: true` |
| Selection changed while the overlay is hidden | Pass; `selection_saved: true`, `applied_to_overlay: false`, next open used the new display |
| Primary Display selection | Pass; resolved to DP-1 (KScreen priority 1), not Qt's HDMI-A-1. Changing KScreen priority to HDMI-A-1 moved the open overlay to HDMI-A-1 and changed `monitor_name`, `monitor_index` and `status_text`; restoring DP-1 moved it back |
| Repeated close/open | Pass; 3 cycles opened on HDMI-A-1 each time; KWin window count was 1 |
| Restart persistence | Pass; HDMI-A-1 selection loaded after restart and the overlay opened on HDMI-A-1 |
| Disconnect selected display | Pass with `kscreen-doctor output.HDMI-A-1.disable`; overlay hid, selection stayed HDMI-A-1, `available: false`, count 1, no fallback to DP-1 |
| Reconnect selected display | Pass; after `output.HDMI-A-1.enable`, `available: true` and the overlay opened on HDMI-A-1 with the same saved id |
| Resolution change | Pass; HDMI 1600x900 to 1280x720 while open; overlay stayed on HDMI, full geometry, no restart |
| Refresh-rate change | Pass; HDMI 1600x900 60 Hz to 75 Hz and back; list updated within the 3 s refresh, overlay stayed on HDMI |
| Scaling change | Pass; HDMI scale 2 (logical 800x450); Qt window and screen DPR 2.0, layer surface full logical output, 3 s refresh, UI fit factor active; restored to scale 1 |
| Test Overlay | Pass; test mode opened on DP-1 while HDMI-A-1 stayed saved, banner and disabled cards shown, Close button present, `recording: false`, `streaming: false`. Pressing it with HDMI-A-1 already open recreated the surface on DP-1 (KWin output DP-1, 1920x1080, one overlay window) and left the saved HDMI-A-1 selection unchanged |
| Mismatched saved identity on the same connector | Pass; a saved model/manufacturer that contradicted the monitor on HDMI-A-1 was rejected (`available: false`), the saved id was not overwritten, `show_overlay` returned an error, and the status text said the display was unavailable |
| Monitor preview and picker | Pass; Settings screenshot showed both tiles in real positions, selected border, primary marker and labels from real data |
| Display MCP tools | Pass against the running GUI: `list_displays`, `get_overlay_display`, `set_overlay_display`, `get_display_information`, `get_display_status`, `test_overlay_display`, `refresh_displays`; `overlay://displays` read |
| Recording card toggles recording and shows time and bitrate | Pass (`00:00:02 · 1.33 Mb/s`) |
| Screenshot button and hotkey save a PNG | Pass; file opened and checked |
| Hide from capture | Pass; overlay absent from KWin capture while enabled and present when disabled |
| Hotkey change and reset | Pass |
| Shortcut conflict with another Nebula action | Pass; rejected with the other action's name, both bindings unchanged |
| Empty shortcut | Pass; rejected, old binding kept |
| Multi-value settings change with one bad value | Pass; rejected before any field changed |
| Hotkey persists across restart | Pass; `Meta+Shift+F8` was loaded and registered after a new start |
| Saved monitor with a stale index | Pass; the screen name won and the overlay opened on DP-1, not index 0 (HDMI-A-1) |
| KWin helper script on quit | Pass; unloaded and removed after a clean exit |
| MCP show, hide, status, settings, monitor and shortcuts | Pass against the running GUI |
| `overlay://status`, `overlay://displays` | Pass |
| Phase 7 overlay settings | `set_overlay_settings`/`get_overlay_settings` for scale/element visibility, reset section verified through MCP test mode; Profile Manager quick selector present |
| CPU while hidden and while open and idle | 1.9 percent of one core for the whole app in both cases |
| GPU while hidden and while open and idle | About 38 percent in both cases, the desktop baseline; no overlay-specific load |

Not verified in Phase 6:

- The overlay's VR strip was not visually inspected or clicked; its QML and the
  `get_overlay_status` / `vr://capture-settings` exclusion flags were checked only by
  build, `qmllint` and automated tests.

Not verified in Phase 1-5 overlay work:

- A physical cable unplug. Disconnect/reconnect was simulated with the reversible
  `kscreen-doctor output.HDMI-A-1.disable` / `.enable` commands.
- A 4K or 120 Hz display, a physically rotated monitor, or fractional scale values
  other than the tested 2x. KScreen snapped the requested 1.25 value to 2 on this
  desktop; the 2x logical geometry and fit path were verified.
- A physical key press. This Wayland session has no key-injection tool, so the test
  invoked the KGlobalAccel action through D-Bus, which is the path the compositor uses
  when the key is pressed. The recorder field, Escape and mouse clicks were not driven
  by a robot.
- Other desktops and compositors. Only KDE Plasma Wayland was available.
- A 4K or 120 Hz fullscreen game. The reference screens are smaller.
- Hide from capture outside KDE, because it is not implemented there.

## Limits

- **Global shortcuts need KDE.** KGlobalAccel is the only backend. The portal
  `GlobalShortcuts` interface is not implemented, so GNOME and wlroots users can open
  the overlay with MCP or the tray but not with a global key.
- **Layer shell needs KDE Wayland.** Other sessions use a normal top-level window.
- **Hide from capture needs KDE Wayland.** It uses the supported KWin scripting D-Bus
  interface, not private protocols.
- **No in-headset overlay.** The desktop overlay does not appear inside the VR headset;
  an OpenXR overlay is not implemented. VR controls are available on the desktop
  overlay strip, the VR page and MCP.
- **Instant Replay is not implemented.** The card says so and stays disabled.
- **Phase 7 overlay changes were not visually inspected.** The quick profile selector,\n  performance indicator bar, element visibility toggles, scale setting and faster\n  90 ms hide/fade were built and `qmllint`-checked, and the settings/visibility flags\n  were tested through MCP, but live overlay rendering and click-through were not\n  manually reviewed in this phase. See [PHASE7.md](PHASE7.md).\n- **A hotkey cannot be cleared.** An empty value is rejected because the setting would otherwise show the default while no key is registered. Use Reset to return to the default.
- **The overlay tools need the desktop app.** Headless MCP recording still works.
- **Display identity falls back when EDID is missing.** Serial-less identical monitors
  are distinguished by connector. If the connector is renamed by the compositor and
  both monitors have no serial, the saved selection cannot be told apart safely; Nebula
  reports the display as unavailable instead of guessing by resolution.
