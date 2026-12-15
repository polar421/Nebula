#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Phase 6 VR and WiVRn integration test.

Drives Nebula through MCP using the documented NEBULA_TEST_VR_STATE_FILE hook
to simulate WiVRn/OpenXR/headset/application/window transitions, real PipeWire
virtual WiVRn audio nodes and tones, the real capture/encode/record/stream
pipelines with the synthetic VR test pattern, and a local RTMP listener.

This test verifies detection, state management, VR recording/streaming, audio
routing, profiles, diagnostics, performance data, recovery and MCP resources.
It does not verify a physical headset or a real desktop mirror portal capture.
"""
import argparse
import copy
import json
import os
import shutil
import sys
import tempfile
import time
import traceback
from fractions import Fraction

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_client import Client, Failure, check, wait_until  # noqa: E402
import audio_integration as ai  # noqa: E402
from stream_integration import RtmpListener, free_port  # noqa: E402


def fps_of(stream):
    for key in ("avg_frame_rate", "r_frame_rate"):
        value = stream.get(key, "0/0")
        try:
            rate = Fraction(value)
            if rate > 0:
                return float(rate)
        except Exception:
            pass
    return 0.0


def video_stream(path):
    info = ai.probe(path)
    videos = [s for s in info["streams"] if s.get("codec_type") == "video"]
    if not videos:
        raise Failure(f"no video stream in {path}: {info.get('streams')}")
    return info, videos[0]


def rec_active(client):
    return bool(client.ok("get_recording_status").get("active"))


def wait_rec(client, active=True, timeout=25):
    wait_until(lambda: rec_active(client) == active, timeout, 0.2,
               "recording active" if active else "recording stopped")


def wait_live(client, live=True, timeout=25):
    wait_until(lambda: bool(client.ok("get_stream_status").get("live")) == live, timeout, 0.2,
               "stream live" if live else "stream stopped")


def stop_all(client):
    st = client.ok("get_recording_status")
    stream = client.ok("get_stream_status")
    if st.get("active") or stream.get("live") or stream.get("reconnecting"):
        client.ok("stop_vr_capture", {"stop_recording": bool(st.get("active")),
                                      "stop_streaming": bool(stream.get("live")
                                                             or stream.get("reconnecting"))})
    wait_until(lambda: not rec_active(client), 20, 0.2, "VR recording stopped")
    wait_until(lambda: not client.ok("get_stream_status").get("live"), 20, 0.2,
               "VR streaming stopped")


def make_state(root, *, installed=True, server=True, headset=False, session=False,
               apps=None, windows=None, app_fps=None, openxr_name="WiVRn",
               openxr_active=None, openxr_lib=None, openxr_runtimes=None,
               xrizer=True, config_found=True):
    if openxr_active is None:
        openxr_active = os.path.join(root, "active_runtime.json")
    if openxr_lib is None:
        openxr_lib = os.path.join(root, "libopenxr_wivrn.so")
    if openxr_runtimes is None:
        openxr_runtimes = [
            {"name": openxr_name, "library_path": openxr_lib, "file_path": openxr_active,
             "source": "user config", "available": True, "active": True},
            {"name": "Monado", "library_path": "/opt/monado/libopenxr_monado.so",
             "file_path": "/etc/xdg/openxr/1/api_layers/explicit.d/monado.json",
             "source": "system config", "available": False, "active": False},
        ]
    return {
        "wivrn": {
            "installed": installed,
            "server_running": server,
            "headset_connected": headset,
            "session_running": session,
            "system_name": "Meta Quest 3",
            "headset_name": "Oculus Quest 3S",
            "version": "26.11",
            "bitrate": 50000000,
            "refresh_rate": 90.0,
            "available_refresh_rates": [72, 80, 90, 120],
            "supported_codecs": "h265",
            "encoder": "nvenc",
            "openvr_compat_path": "/opt/xrizer" if xrizer else "",
            "openvr_compat_kind": "xrizer" if xrizer else "",
        },
        "apps": apps or [],
        "windows": windows or [],
        "openvr": {
            "config_found": config_found, "available": config_found, "xrizer": xrizer,
            "opencomposite": False, "steamvr": False,
            "runtime_path": "/opt/xrizer" if xrizer else "",
            "config_path": "/home/user/.config/openvr/openvrpaths.vrpath" if config_found else "",
        },
        "openxr": {
            "name": openxr_name, "active_runtime": openxr_active,
            "library_path": openxr_lib, "source": "user config", "loader_available": True,
            "runtimes": openxr_runtimes,
        },
        "app_fps": app_fps if app_fps is not None else 88.5,
        "processes": "wivrn-server, wivrn-dashboard",
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join("build", "nebula"))
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    binary = os.path.abspath(args.bin)
    if not os.path.exists(binary):
        raise Failure(f"binary not found: {binary}")

    root = tempfile.mkdtemp(prefix="nebula-vr-test-")
    config = os.path.join(root, "config")
    state_dir = os.path.join(root, "state")
    data = os.path.join(root, "data")
    cache = os.path.join(root, "cache")
    runtime = os.path.join(root, "runtime")
    out = os.path.join(root, "Videos")
    for d in (config, state_dir, data, cache, out):
        os.makedirs(d, exist_ok=True)
    os.makedirs(runtime, mode=0o700, exist_ok=True)
    os.chmod(runtime, 0o700)
    state_path = os.path.join(root, "vr_state.json")
    # Runtime files exist so diagnostic presence checks see them.
    for name in ("active_runtime.json", "libopenxr_wivrn.so", "libopenxr_monado.so"):
        open(os.path.join(root, name), "w").close()

    def write_state(obj):
        tmp = state_path + ".tmp"
        with open(tmp, "w") as f:
            json.dump(obj, f)
        os.replace(tmp, state_path)

    def refresh(client):
        return client.ok("refresh_vr_sources")

    def get_vr(client):
        return client.ok("get_vr_status")

    env = {
        "XDG_CONFIG_HOME": config, "XDG_STATE_HOME": state_dir, "XDG_DATA_HOME": data,
        "XDG_CACHE_HOME": cache, "XDG_RUNTIME_DIR": runtime,
        "PIPEWIRE_RUNTIME_DIR": f"/run/user/{os.getuid()}",
        "NEBULA_TEST_OVERLAY_IPC": "1",
        "NEBULA_TEST_VR_STATE_FILE": state_path,
    }

    pid = os.getpid()
    vr_sink = f"wivrn_vr_sink_{pid}"
    vr_mic = f"wivrn_vr_mic_{pid}"
    other_mic = f"nebula_other_mic_{pid}"
    local_key = "vr-local-key-" + str(pid)
    client = None
    servers = []
    streams = {}
    vmic = None
    other_vmic = None
    created_sink = False
    created_vr_mic = False
    created_other_mic = False
    caps = {}

    try:
        disconnect_state = make_state(root)
        write_state(disconnect_state)
        client = Client(binary, ["--permissions", "full", "--trusted"], env)
        ai.init_client(client)
        caps = ai.wait_caps(client)
        print("INFO caps", {k: caps.get(k) for k in
                           ("gpu", "h264", "hevc", "hevc_4k120", "x264", "x265")})

        # ------------------------------------------------ 1, 2, 3: disconnected
        refresh(client)
        vr = get_vr(client)
        check(vr.get("runtime_detected") is True and vr.get("runtime") == "WiVRn",
              "test 1: OpenXR runtime detection reports WiVRn without a headset")
        check(vr.get("active") is False and vr.get("headset_connected") is False
              and vr.get("session_running") is False,
              "test 3: disconnected headset is reported honestly")
        wivrn = client.ok("get_wivrn_status")
        check(wivrn.get("installed") is True and wivrn.get("server_running") is True
              and wivrn.get("dbus_service") is True and wivrn.get("headset_connected") is False,
              "test 2: installed WiVRn server and D-Bus service are detected")
        check("connection_transport_note" in wivrn and "wired" in wivrn["connection_transport_note"].lower(),
              "test 2: WiVRn reports wired and wireless support are treated the same")
        headset = client.ok("get_headset_status")
        check(headset.get("connected") is False
              and headset.get("headset", {}).get("connected") is False,
              "test 3: headset status is disconnected before a session")
        session = client.ok("get_vr_session")
        check(session.get("session_running") is False and session.get("vr_active") is False
              and session.get("session_state") != "session_running",
              "test 3: VR session state is idle before a headset connects")
        app = client.ok("get_vr_application")
        check(app.get("application") == {} and app.get("applications") == []
              and app.get("windows") == [],
              "test 4: no VR application or window is reported while idle")

        ox = client.ok("get_openxr_status")
        check(ox.get("runtime_name") == "WiVRn" and ox.get("runtime_selected") is True
              and ox.get("loader_available") is True
              and ox.get("runtime_library_present") is True,
              "test 1: OpenXR loader and selected runtime manifest are detected")
        check("WiVRn" in ox.get("available_runtimes", [])
              and len(ox.get("runtimes", [])) == 2,
              "test 1: installed OpenXR runtime list is reported")
        check(ox.get("openvr", {}).get("xrizer") is True
              and ox.get("compatibility_layer") == "xrizer"
              and ox.get("openvr", {}).get("steamvr") is False,
              "test 1: xrizer OpenVR compatibility is detected without SteamVR")
        check(ox.get("direct_capture_supported") is False
              and ox.get("eye_buffer_capture", {}).get("supported") is False
              and ox.get("eye_buffer_capture", {}).get("status") == "unsupported",
              "test 24: direct OpenXR eye-buffer capture is reported unsupported")
        wi = client.ok("get_wivrn_diagnostics")
        check(wi.get("installed") is True and "log_path" in wi,
              "test 23: WiVRn diagnostics include install/server/log information")
        diag = client.ok("get_vr_diagnostics")
        check(isinstance(diag.get("checks"), list) and diag["checks"],
              "test 23: VR diagnostics return structured checks")
        check_ids = {c.get("id") for c in diag["checks"]}
        check({"openxr_loader", "openxr_runtime", "wivrn_service", "headset", "mirror_window",
               "direct_capture", "overlay_exclusion", "audio"} <= check_ids,
              "test 23: VR diagnostics cover runtime, WiVRn, headset, mirror and capture")
        sources = client.ok("list_vr_sources")
        kinds = {s.get("kind") for s in sources.get("sources", [])}
        check("test" in kinds and "direct" in kinds and "stereo" in kinds,
              "test 5: VR sources include test pattern and list unsupported direct/stereo")
        unsupported = [s for s in sources["sources"] if s.get("kind") in ("direct", "stereo")]
        check(all(s.get("available") is False and s.get("status") == "unsupported"
                  for s in unsupported),
              "test 24: direct and stereo sources are unavailable and unsupported")
        perf = client.ok("get_vr_performance")
        check(perf.get("headset_refresh_rate") == 90.0
              and perf.get("recording_fps") == 0.0
              and "never used as recording" in perf.get("headset_refresh_note", ""),
              "headset refresh rate is reported separately from recording FPS")
        check(perf.get("vr_application_fps", {}).get("available") is True
              and perf["vr_application_fps"].get("value") == 88.5
              and perf["vr_application_fps"].get("source") == "test_state",
              "VR application FPS is reported independently from recording FPS")
        check(perf.get("headset_refresh_rate") == 90.0
              and perf.get("recording_fps") != perf.get("headset_refresh_rate"),
              "headset refresh is kept separate from recording FPS")

        # --------------------------------------- 4, 5, 6: active VR app and mirror
        roblox_app = {"name": "Roblox", "process": "RobloxPlayer",
                      "exe": "/opt/roblox/RobloxPlayer", "api": "OpenXR",
                      "runtime": "WiVRn", "pid": 4242}
        roblox_win = {"id": "win-1", "caption": "Roblox", "resource_class": "RobloxPlayer",
                      "pid": 4242, "x": 30, "y": 40, "width": 1920, "height": 1080,
                      "minimized": False}
        active_state = make_state(root, headset=True, session=True, apps=[roblox_app],
                                  windows=[roblox_win])
        write_state(active_state)
        refresh(client)
        vr = get_vr(client)
        check(vr.get("active") is True and vr.get("headset_connected") is True
              and vr.get("session_running") is True,
              "test 3: headset connection and active VR session are detected")
        check(vr.get("application_name") == "Roblox"
              and vr.get("application", {}).get("pid") == 4242
              and vr.get("application", {}).get("runtime") == "WiVRn",
              "test 4: running VR application name, pid and runtime are detected")
        headset = client.ok("get_headset_status")
        check(headset.get("connected") is True
              and headset.get("system_name") == "Meta Quest 3"
              and headset.get("headset_name") == "Oculus Quest 3S",
              "test 3: connected headset reports system and headset name")
        session = client.ok("get_vr_session")
        check(session.get("session_running") is True and session.get("vr_active") is True
              and session.get("session_state") == "session_running",
              "test 3: active session state is reported")
        app = client.ok("get_vr_application")
        check(app.get("application", {}).get("name") == "Roblox"
              and app.get("applications", [{}])[0].get("process") == "RobloxPlayer",
              "test 4: get_vr_application returns the application and process info")
        wins = app.get("windows", [])
        check(len(wins) == 1 and wins[0].get("id") == "win-1"
              and wins[0].get("mirror_candidate") is True
              and wins[0].get("vr_candidate") is True
              and wins[0].get("width") == 1920 and wins[0].get("height") == 1080,
              "test 5: VR mirror window candidate is identified with geometry")
        check(vr.get("mirror_window_present") is True
              and vr.get("selected_source", {}).get("window_id") == "win-1"
              and "Roblox" in vr.get("mirror_note", ""),
              "test 5: mirror window is auto-selected as the VR capture source")
        sources = client.ok("list_vr_sources")
        mirrors = [s for s in sources["sources"] if s.get("kind") == "mirror"]
        check(len(mirrors) == 1 and mirrors[0].get("window_id") == "win-1"
              and mirrors[0].get("suggested") is True and mirrors[0].get("available") is True
              and mirrors[0].get("width") == 1920 and mirrors[0].get("height") == 1080,
              "test 5: list_vr_sources exposes the detected mirror window")
        src_text = (sources.get("note", "") + " " + sources.get("mirror_note", "")).lower()
        check("does not create a mirror window" in src_text
              and "game's desktop window" in src_text,
              "test 5: sources explain WiVRn mirror windows come from the game/desktop")

        # ------------------------ unsupported capture modes and source validation
        for bad in ({"kind": "direct"}, {"kind": "stereo"}, {"capture_mode": "direct"},
                    {"capture_mode": "stereo"}):
            tool = "set_vr_capture_settings" if "capture_mode" in bad else "set_vr_capture_source"
            client.error(tool, bad, "unsupported")
        check(client.ok("list_vr_profiles")["default_profile_id"] == "vr-1440p60-hevc",
              "default VR profile is reported")
        client.error("set_vr_capture_source", {"kind": "mirror", "window_id": "win-missing"},
                     "source_unavailable")
        selected = client.ok("set_vr_capture_source", {"kind": "mirror", "window_id": "win-1"})
        check(selected.get("selected") is True
              and selected.get("assessment", {}).get("source_resolution") == "1920x1080",
              "test 5: manual mirror selection reports the source resolution")

        # 4K from a 1080p mirror must be reported as upscaling, not native detail.
        up = client.ok("set_vr_capture_settings", {
            "width": 3840, "height": 2160, "fps": 120, "codec": "hevc",
            "bitrate_mode": "quality", "quality": "high"})
        a = up.get("assessment", {})
        check(a.get("source_resolution") == "1920x1080" and a.get("output_resolution") == "3840x2160"
              and a.get("upscaling") is True and a.get("native_detail") is False
              and abs(a.get("upscale_factor", 0) - 2.0) < 0.05,
              "4K output from a 1080p mirror reports 2x upscaling, not native 4K detail")
        warns = " ".join(up.get("warnings", [])).lower()
        check("upscaling" in warns and "adds no native detail" in warns,
              "upscaling warning clearly distinguishes source and output resolution")
        check("headset refresh" in warns and "not recording fps" in warns,
              "120 FPS request warns that the 90 Hz headset refresh is not recording FPS")
        check(up.get("capture", {}).get("video", {}).get("width", 0) in (0, 3840),
              "capture settings return structured capture state")

        # crop and aspect fields are accepted and evaluated in the source assessment.
        crop = client.ok("set_vr_capture_settings", {
            "crop_left": 10, "crop_right": 10, "crop_top": 0, "crop_bottom": 0,
            "aspect_ratio": "16:9", "scaling": "lanczos"})
        check(crop.get("video", {}).get("crop_left") == 10
              and crop.get("video", {}).get("crop_right") == 10
              and crop.get("video", {}).get("aspect_ratio") == "16:9"
              and crop.get("video", {}).get("scaling") == "lanczos",
              "VR video settings store crop, aspect ratio and scaling")
        check(crop.get("assessment", {}).get("cropped") is True
              and any("crop" in w.lower() for w in crop.get("warnings", [])),
              "source assessment reports crop trimming")

        # ---------------------------------------------------------- VR profiles
        listed = client.ok("list_vr_profiles")
        builtin_ids = {p["id"] for p in listed["profiles"] if p.get("builtin")}
        check({"vr-1080p60-h264", "vr-1440p60-hevc", "vr-4k60-hevc", "vr-4k120-hevc"} <= builtin_ids,
              "built-in VR profiles include 1080p60 H.264 and 1440p/4K HEVC presets")
        check(listed["active_profile_id"] == "vr-1440p60-hevc",
              "list_vr_profiles reports the active profile")
        one = client.ok("get_vr_profile", {"id": "vr-4k120-hevc"})["profile"]
        check(one["video"]["width"] == 3840 and one["video"]["height"] == 2160
              and one["video"]["fps"] == 120 and "hevc" in one["video"]["codec"].lower(),
              "get_vr_profile returns the real profile data")
        client.error("delete_vr_profile", {"id": "vr-4k120-hevc"}, "conflict")
        client.error("update_vr_profile", {"id": "vr-4k120-hevc", "fps": 60}, "conflict")
        client.error("create_vr_profile", {"name": "VR 4K120 HEVC"}, "conflict")
        created = client.ok("create_vr_profile", {
            "name": "Roblox VR 4K120", "application": "Roblox",
            "width": 3840, "height": 2160, "fps": 120, "codec": "hevc",
            "bitrate_mode": "quality", "quality": "high", "cursor": True,
            "keyframe_seconds": 2})
        prof = created["profile"]
        pid_profile = prof["id"]
        check(created.get("created") is True and prof.get("builtin") is False
              and prof.get("application") == "Roblox"
              and prof.get("application_running") is True
              and prof["video"]["fps"] == 120 and "hevc" in prof["video"]["codec"].lower(),
              "create_vr_profile stores a per-game VR preference that matches Roblox")
        updated = client.ok("update_vr_profile", {
            "id": pid_profile, "quality": "balanced", "fps": 120, "codec": "hevc",
            "width": 3840, "height": 2160, "cursor": False})["profile"]
        check(updated["video"]["quality"] == "Balanced"
              and updated["video"]["record_cursor"] is False
              and updated["video"]["fps"] == 120,
              "update_vr_profile changes the user profile")

        # Auto-apply per-game profile on the next application start.
        running_no_app = make_state(root, headset=True, session=True, apps=[], windows=[])
        write_state(running_no_app)
        refresh(client)
        check(client.ok("get_vr_application").get("application") == {},
              "application stop transition clears the active VR app")
        write_state(active_state)
        refresh(client)
        vr = get_vr(client)
        check(vr.get("active_profile_id") == pid_profile
              and vr.get("profile_name") == "Roblox VR 4K120"
              and vr.get("vr_mode") is True,
              "test 4: launching Roblox auto-applies the Roblox VR 4K120 profile")
        settings = client.ok("get_vr_capture_settings")
        check(settings["video"]["width"] == 3840 and settings["video"]["height"] == 2160
              and settings["video"]["fps"] == 120 and settings["video"]["codec"] == "hevc",
              "per-game profile applies 4K 120 FPS HEVC without manual registration")
        # Select the mirror again after the app relaunch and check auto-selection.
        client.ok("set_vr_capture_source", {"kind": "mirror", "window_id": "win-1"})

        # ------------------------ 20: mirror window disappearing and reappearing
        no_window = copy.deepcopy(active_state)
        no_window["windows"] = []
        write_state(no_window)
        refresh(client)
        vr = get_vr(client)
        check(vr.get("mirror_missing") is True and vr.get("mirror_window_present") is False,
              "test 20: removing the mirror window marks it missing")
        cap = client.ok("get_vr_capture_status")
        check(cap.get("source", {}).get("available") is False
              and "not present" in cap.get("source", {}).get("reason", ""),
              "test 20: capture assessment reports the selected mirror window is absent")
        src = client.ok("get_vr_capture_source")
        check(src.get("available") is False and src.get("reason"),
              "test 20: get_vr_capture_source reports the unavailable mirror")
        check(client.ok("get_vr_diagnostics").get("checks") is not None,
              "test 23: diagnostics answer while the mirror is missing")
        write_state(active_state)
        refresh(client)
        vr = get_vr(client)
        check(vr.get("mirror_missing") is False and vr.get("mirror_window_present") is True,
              "test 20: the mirror window is detected again when it reappears")
        cap = client.ok("get_vr_capture_status")
        check(cap.get("source", {}).get("available") is True
              and cap.get("recovery", {}).get("capture_lost") is False,
              "test 20: capture source becomes available again after recovery check")

        # Same mirror window reappears with a new KWin window ID.
        write_state(no_window)
        refresh(client)
        new_id_win = dict(roblox_win)
        new_id_win["id"] = "win-2"
        new_id_state = copy.deepcopy(active_state)
        new_id_state["windows"] = [new_id_win]
        write_state(new_id_state)
        refresh(client)
        vr = get_vr(client)
        sources = client.ok("list_vr_sources")
        check(vr.get("mirror_missing") is False and vr.get("mirror_window_present") is True
              and vr.get("selected_source", {}).get("window_id") == "win-2",
              "test 20: a mirror window that reappears with a new window ID is recovered")
        mirrors = [s for s in sources.get("sources", []) if s.get("kind") == "mirror"]
        check(any(s.get("window_id") == "win-2" for s in mirrors),
              "test 20: refreshed source list reports the reappeared mirror window")
        write_state(active_state)
        refresh(client)
        client.ok("set_vr_capture_source", {"kind": "mirror", "window_id": "win-1"})

        # Runtime change handling: active OpenXR runtime switches to another manifest.
        monado_state = make_state(root, headset=True, session=True, apps=[roblox_app],
                                  windows=[roblox_win], openxr_name="Monado",
                                  openxr_active=os.path.join(root, "monado_runtime.json"),
                                  openxr_lib=os.path.join(root, "libopenxr_monado.so"),
                                  openxr_runtimes=[
                                      {"name": "WiVRn", "library_path": os.path.join(root, "libopenxr_wivrn.so"),
                                       "file_path": os.path.join(root, "active_runtime.json"),
                                       "source": "user config", "available": True, "active": False},
                                      {"name": "Monado", "library_path": os.path.join(root, "libopenxr_monado.so"),
                                       "file_path": os.path.join(root, "monado_runtime.json"),
                                       "source": "system config", "available": True, "active": True}])
        write_state(monado_state)
        refresh(client)
        ox2 = client.ok("get_openxr_status")
        check(ox2.get("runtime_name") == "Monado" and ox2.get("active_runtime", "").endswith("monado_runtime.json")
              and "WiVRn" in ox2.get("available_runtimes", [])
              and "Monado" in ox2.get("available_runtimes", []),
              "test 1: OpenXR runtime changes are handled and all runtimes stay listed")
        write_state(active_state)
        refresh(client)

        # Delete the user profile after auto-apply test; active falls back to a built-in.
        deleted = client.ok("delete_vr_profile", {"id": pid_profile})
        check(deleted.get("deleted") is True
              and all(p["id"] != pid_profile for p in deleted.get("profiles", [])),
              "delete_vr_profile removes the user profile")
        active_after = client.ok("list_vr_profiles")["active_profile_id"]
        check(active_after != pid_profile, "deleting the active user profile selects a fallback")

        # Keep a second user profile for profile activation tests.
        created2 = client.ok("create_vr_profile", {
            "name": "VR Test 1080p60", "width": 1920, "height": 1080, "fps": 60,
            "codec": "h264", "bitrate_mode": "quality", "quality": "balanced"})
        test_profile_id = created2["profile"]["id"]
        activated = client.ok("activate_vr_profile", {"id": "vr-1080p60-h264"})
        check(activated.get("active_profile_id") == "vr-1080p60-h264"
              and activated.get("video", {}).get("fps") == 60,
              "activate_vr_profile applies a built-in profile")
        activated = client.ok("activate_vr_profile", {"id": test_profile_id})
        check(activated.get("active_profile_id") == test_profile_id,
              "activate_vr_profile applies a user profile")

        # --------------------------------------- VR audio devices and routing
        client.ok("set_vr_settings", {"enabled": True})
        client.ok("add_source", {"name": "Phase6 Test Pattern", "kind": "test"})
        client.ok("set_active_scene", {"name": "Phase6 Test Pattern"})
        client.ok("set_recording_settings", {"destination": out, "container": "mkv"})
        client.ok("set_vr_capture_source", {"kind": "test"})

        ai.create_sink(vr_sink)
        created_sink = True
        vmic = ai.VirtualMic(vr_mic)
        vmic.start()
        created_vr_mic = True
        other_vmic = ai.VirtualMic(other_mic)
        other_vmic.start()
        created_other_mic = True
        wait_until(lambda: any(o.get("value") == vr_sink for o in
                               client.ok("list_audio_devices")["outputs"]), 15, 0.2,
                   "VR virtual sink")
        client.ok("refresh_audio_devices")

        # Base mixes before VR overrides: recording apps + mic enabled, streaming apps only.
        ai.configure_app_track_recording(client, app_mode="include_selected",
                                         desktop=False, apps=True, mic=False)
        ai.set_track_config(client, ai.one_track(apps=True, desktop=False, mic=True))
        client.ok("set_streaming_audio_mix", {
            "mic_enabled": False, "desktop_enabled": False, "apps_enabled": True,
            "apps_muted": False, "apps_volume": 1.0, "app_mode": "include_selected"})
        client.ok("set_audio_input_device", {"device": other_mic, "profile": "recording"})
        client.ok("set_microphone_settings", {
            "profile": "recording", "device": other_mic, "enabled": True, "muted": False,
            "volume": 1.0, "gain_db": 0.0, "noise_suppression": False,
            "noise_gate_enabled": False, "compressor_enabled": False, "channel": "stereo"})

        # Independent VR audio flags: game -> recording only, headset mic -> recording only.
        audio = client.ok("set_vr_audio_settings", {
            "game_audio_recording": True, "game_audio_streaming": False,
            "headset_mic_recording": True, "headset_mic_streaming": False,
            "virtual_speaker_recording": False, "virtual_speaker_streaming": False})
        check(audio.get("game_audio_recording") is True and audio.get("game_audio_streaming") is False
              and audio.get("headset_mic_recording") is True
              and audio.get("headset_mic_streaming") is False
              and audio.get("virtual_speaker_recording") is False
              and audio.get("virtual_speaker_streaming") is False,
              "test 15: VR audio flags are stored independently for recording and streaming")
        rec_eff = audio.get("recording_effective", {})
        stream_eff = audio.get("streaming_effective", {})
        check(vr_mic in rec_eff.get("extra_mics", []) and rec_eff.get("mic_node") == other_mic,
              "test 14: headset microphone is added to the recording mix as an extra mic")

        # Headset microphone works even when the desktop microphone is disabled.
        client.ok("set_microphone_settings", {
            "profile": "recording", "device": other_mic, "enabled": False, "muted": False,
            "volume": 1.0, "gain_db": 0.0, "noise_suppression": False,
            "noise_gate_enabled": False, "compressor_enabled": False, "channel": "stereo"})
        client.ok("set_vr_audio_settings", {"headset_mic_recording": False})
        audio = client.ok("set_vr_audio_settings", {"headset_mic_recording": True})
        rec_eff = audio.get("recording_effective", {})
        check(rec_eff.get("mic_enabled") is True and vr_mic in rec_eff.get("extra_mics", []),
              "test 14: headset microphone recording works with the desktop microphone disabled")
        mic_rows = [d for d in client.ok("list_vr_audio_devices")["devices"]
                    if d.get("role") == "headset_microphone" and d.get("node") == vr_mic]
        check(len(mic_rows) == 1 and mic_rows[0].get("recording_included") is True,
              "test 14: headset microphone device row stays included without a desktop mic")
        client.ok("set_microphone_settings", {
            "profile": "recording", "device": other_mic, "enabled": True, "muted": False,
            "volume": 1.0, "gain_db": 0.0, "noise_suppression": False,
            "noise_gate_enabled": False, "compressor_enabled": False, "channel": "stereo"})
        check(vr_mic not in stream_eff.get("extra_mics", [])
              and stream_eff.get("mic_enabled") is False,
              "test 15: headset microphone stays excluded from streaming")
        check("twice" in audio.get("double_capture_guard", "").lower()
              and "wivrn" in audio.get("double_capture_guard", "").lower(),
              "test 13: VR audio reports the application/virtual-sink double-capture guard")
        check(audio.get("warnings") == [] or all("no wivrn/monado" not in w.lower()
                                                for w in audio.get("warnings", [])),
              "test 14: no missing-device warning while WiVRn audio nodes exist")

        # Virtual speaker routing uses the WiVRn sink when desktop audio is enabled.
        client.ok("set_recording_audio_mix", {"desktop_enabled": True, "apps_enabled": True})
        audio = client.ok("set_vr_audio_settings", {"virtual_speaker_recording": True})
        check(audio["recording_effective"].get("desktop_sink") == vr_sink,
              "test 13: virtual speaker routing selects the WiVRn sink for desktop audio")
        devs = client.ok("list_vr_audio_devices")["devices"]
        sink_rows = [d for d in devs if d.get("role") == "wivrn_virtual_speaker"
                     and d.get("node") == vr_sink]
        check(len(sink_rows) == 1 and sink_rows[0].get("available") is True
              and sink_rows[0].get("recording_included") is True
              and sink_rows[0].get("streaming_included") is False,
              "test 13: WiVRn virtual speaker device is listed with per-mix routing")
        mic_rows = [d for d in devs if d.get("role") == "headset_microphone"
                    and d.get("node") == vr_mic]
        check(len(mic_rows) == 1 and mic_rows[0].get("available") is True
              and mic_rows[0].get("recording_included") is True
              and mic_rows[0].get("streaming_included") is False,
              "test 14: WiVRn headset microphone device is listed with per-mix routing")
        client.ok("set_recording_audio_mix", {"desktop_enabled": False})

        # Audio device disappearing and reappearing during a VR session.
        ai.destroy_node(vr_sink)
        created_sink = False
        wait_until(lambda: not any(o.get("value") == vr_sink for o in
                                   client.ok("list_audio_devices")["outputs"]), 8, 0.2,
                   "VR sink removal")
        client.ok("refresh_audio_devices")
        time.sleep(0.3)
        audio = client.ok("get_vr_audio_settings")
        check(any("virtual speaker is enabled" in w.lower()
                  and "no wivrn/monado sink" in w.lower() for w in audio.get("warnings", [])),
              "test 13: removing the WiVRn sink raises a clear audio warning")
        devs = client.ok("list_vr_audio_devices")["devices"]
        check(not any(d.get("role") == "wivrn_virtual_speaker" and d.get("available") is True
                      and d.get("node") == vr_sink for d in devs),
              "test 13: removed WiVRn sink is no longer listed as available")
        ai.create_sink(vr_sink)
        created_sink = True
        wait_until(lambda: any(o.get("value") == vr_sink for o in
                               client.ok("list_audio_devices")["outputs"]), 15, 0.2,
                   "VR sink re-creation")
        client.ok("refresh_audio_devices")
        time.sleep(0.3)
        audio = client.ok("set_vr_audio_settings", {"virtual_speaker_recording": False})
        check(all("no wivrn/monado sink" not in w.lower() for w in audio.get("warnings", [])),
              "test 13: audio warning clears when the WiVRn sink reappears")
        devs = client.ok("list_vr_audio_devices")["devices"]
        check(any(d.get("role") == "wivrn_virtual_speaker" and d.get("node") == vr_sink
                  and d.get("available") is True for d in devs),
              "test 13: re-created WiVRn sink is detected again")

        # Real application audio streams: Roblox is the VR game, Discord is a voice app.
        for app_name in ("Roblox", "Discord"):
            streams[app_name] = ai.ToneStream(app_name, vr_sink)
            streams[app_name].start()
        wait_until(lambda: all(ai.app_row(client, a) for a in ("Roblox", "Discord")),
                   15, 0.2, "VR PipeWire application tones")
        ai.set_app_state(client, "Roblox",
                         rec={"enabled": True, "muted": False, "volume": 1.0},
                         stream={"enabled": True, "muted": False, "volume": 1.0})
        ai.set_app_state(client, "Discord",
                         rec={"enabled": False, "muted": False, "volume": 1.0},
                         stream={"enabled": True, "muted": False, "volume": 1.0})
        audio = client.ok("set_vr_audio_settings", {"game_audio_recording": True,
                                                     "game_audio_streaming": False})
        devs = client.ok("list_vr_audio_devices")["devices"]
        game_rows = [d for d in devs if d.get("role") == "vr_game_audio"
                     and d.get("app_name") == "Roblox"]
        check(len(game_rows) == 1 and game_rows[0].get("available") is True
              and game_rows[0].get("recording_included") is True
              and game_rows[0].get("streaming_included") is False,
              "test 13: VR game audio stream is detected and routed to recording only")

        # --------------------------- 6-12: VR record H.264 1080p60
        base_video = {"encoder": "auto", "bitrate_mode": "quality", "quality": "balanced",
                      "keyframe_seconds": 2, "cursor": True, "scaling": "bilinear",
                      "crop_left": 0, "crop_top": 0, "crop_right": 0, "crop_bottom": 0,
                      "aspect_ratio": "source"}

        def set_vr_video(**kw):
            payload = dict(base_video)
            payload.update(kw)
            return client.ok("set_vr_capture_settings", payload)

        def vr_record(label, seconds, expect_codec, expect_w, expect_h):
            res = client.ok("start_vr_capture", {"start_recording": True})
            check(res.get("started") is True
                  and (res.get("recording") is True or res.get("recording_requested") is True),
                  f"{label}: start_vr_capture starts VR recording")
            wait_rec(client, True)
            path = wait_until(lambda: client.ok("get_recording_status").get("path"), 20, 0.2,
                              f"{label}: recording path")
            wait_until(lambda: client.ok("get_vr_capture_status").get("active") is True,
                       15, 0.2, f"{label}: VR capture active")
            time.sleep(seconds)
            d = client.ok("get_vr_capture_status")
            check(d.get("recording_active") is True and d.get("vr_mode") is True,
                  f"{label}: VR capture reports active VR mode recording")
            p = client.ok("get_vr_performance")
            check(p.get("recording_active") is True and p.get("requested_recording_fps", 0) > 0,
                  f"{label}: VR performance reports recording state and requested FPS")
            client.ok("stop_vr_capture", {"stop_recording": True})
            wait_rec(client, False)
            wait_until(lambda: client.ok("get_vr_capture_status").get("active") is False,
                       10, 0.2, f"{label}: VR capture stopped")
            time.sleep(0.35)
            if not os.path.exists(path):
                raise Failure(f"{label}: recording file missing: {path}")
            info, v = video_stream(path)
            codec_name = "hevc" if expect_codec == "hevc" else "h264"
            check(v.get("codec_name") == codec_name, f"{label}: codec is {codec_name}")
            check(int(v["width"]) == expect_w and int(v["height"]) == expect_h,
                  f"{label}: output resolution is {expect_w}x{expect_h}")
            check(len([s for s in info["streams"] if s.get("codec_type") == "audio"]) >= 1,
                  f"{label}: recording includes an audio track")
            return path, v, p

        set_vr_video(width=1920, height=1080, fps=60, codec="h264")
        path60, v60, perf60 = vr_record("test 6/7/8/11", 2.6, "h264", 1920, 1080)
        fps60 = fps_of(v60)
        check(abs(fps60 - 60.0) < 2.0, f"test 8: recorded file is 60 FPS (measured {fps60:.2f})")
        check(perf60.get("recording_fps", 0) > 25.0,
              "test 8: performance monitor reports real recording FPS > 25")
        check(perf60.get("requested_recording_fps") == 60
              and perf60.get("headset_refresh_rate") == 90.0
              and abs(perf60.get("recording_fps", 0) - 90.0) > 0.01,
              "performance keeps recording FPS separate from the 90 Hz headset refresh")
        check(perf60.get("vr_application_fps", {}).get("available") is True
              and perf60["vr_application_fps"].get("value") == 88.5,
              "performance reports VR application FPS independently")
        check(perf60.get("capture_running") is True or perf60.get("frames_captured", 0) > 0,
              "performance reports captured frame count")
        check("dropped_capture_frames" in perf60 and "encoder_lag_frames" in perf60
              and "capture_latency_ms" in perf60 and "gpu_percent" in perf60
              and "cpu_percent" in perf60 and "gpu_memory_used_mb" in perf60,
              "performance exposes dropped frames, encoder lag, latency, GPU and CPU metrics")
        check(perf60.get("vr_capture_fps", 0) > 10.0 and perf60.get("capture_latency_ms", 0) >= 0,
              "performance reports capture FPS and latency")

        # 90 FPS and 120 FPS where the encoder supports them.
        have_hevc = bool(caps.get("hevc") or caps.get("x265"))
        set_vr_video(width=1920, height=1080, fps=90, codec="h264")
        try:
            set_vr_video(width=1920, height=1080, fps=90, codec="h264")
            path90, v90, _ = vr_record("test 9/90", 2.2, "h264", 1920, 1080)
            fps90 = fps_of(v90)
            check(abs(fps90 - 90.0) < 2.0, f"test 9: recorded file is 90 FPS (measured {fps90:.2f})")
        except Failure as exc:
            if "invalid" in str(exc).lower() or "unsupported" in str(exc).lower():
                print("INFO 90 FPS not supported by this encoder:", exc)
            else:
                raise
        set_vr_video(width=1920, height=1080, fps=120, codec="h264")
        try:
            path120, v120, perf120 = vr_record("test 9/120", 2.2, "h264", 1920, 1080)
            fps120 = fps_of(v120)
            check(fps120 > 90.0, f"test 9: 120 FPS recording is above 90 FPS (measured {fps120:.2f})")
            check(perf120.get("requested_recording_fps") == 120,
                  "test 9: 120 FPS request is reported by performance")
        except Failure as exc:
            if "invalid" in str(exc).lower() or "unsupported" in str(exc).lower():
                print("INFO 120 FPS not supported by this encoder:", exc)
            else:
                raise

        # 12: HEVC encoding (hardware NVENC HEVC or CPU x265).
        if have_hevc:
            set_vr_video(width=1920, height=1080, fps=60, codec="hevc")
            path_hevc, v_hevc, _ = vr_record("test 12 HEVC", 2.4, "hevc", 1920, 1080)
            check(fps_of(v_hevc) > 30.0, "test 12: HEVC recording runs at real capture FPS")
        else:
            print("INFO HEVC encoder not available; HEVC file test skipped")

        # 10: 4K capture where supported.
        can_4k = have_hevc and caps.get("limits", {}).get("hevc_max_width", 8192) >= 3840
        if can_4k:
            set_vr_video(width=3840, height=2160, fps=60, codec="hevc", quality="high")
            path4k, v4k, perf4k = vr_record("test 10 4K", 2.4, "hevc", 3840, 2160)
            check(fps_of(v4k) > 25.0, "test 10: 4K HEVC capture records real frames")
            cap4 = client.ok("get_vr_capture_status")
            check(cap4.get("captured_resolution") == "3840x2160"
                  and cap4.get("source", {}).get("output_resolution") == "3840x2160"
                  and cap4.get("recording_output", {}).get("width") == 3840,
                  "test 10: 4K recording output resolution is 3840x2160")
            check(cap4.get("source", {}).get("available") is True
                  and "test pattern is synthetic" in " ".join(cap4.get("warnings", [])).lower(),
                  "test 10: synthetic test pattern warning is reported for the 4K pipeline check")
        else:
            print("INFO 4K HEVC encoder not available; 4K file test skipped")

        # --------------- 15, 16, 17, 18, 21: simultaneous VR recording + streaming
        client.ok("set_streaming_audio_mix", {
            "mic_enabled": False, "desktop_enabled": False, "apps_enabled": True,
            "apps_muted": False, "apps_volume": 1.0, "app_mode": "include_selected"})
        client.ok("set_recording_audio_mix", {
            "mic_enabled": True, "mic_muted": False, "desktop_enabled": False,
            "apps_enabled": True, "apps_muted": False, "apps_volume": 1.0,
            "app_mode": "include_selected"})
        ai.set_track_config(client, ai.one_track(apps=True, desktop=False, mic=True))
        client.ok("set_vr_audio_settings", {
            "game_audio_recording": True, "game_audio_streaming": False,
            "headset_mic_recording": True, "headset_mic_streaming": False,
            "virtual_speaker_recording": False, "virtual_speaker_streaming": False})

        port = free_port()
        flv = os.path.join(root, "vr_stream.flv")
        srv = RtmpListener(port, flv, local_key)
        srv.start()
        servers.append(srv)
        dest = client.ok("create_stream_destination", {
            "name": "VR Local RTMP", "provider": "custom",
            "server_url": f"rtmp://127.0.0.1:{port}/live", "stream_key": local_key,
            "confirm": True})
        client.ok("set_active_stream_destination", {"id": dest["id"]})
        client.ok("set_stream_settings", {
            "provider": "custom", "server_url": f"rtmp://127.0.0.1:{port}/live",
            "width": 1280, "height": 720, "fps": 60, "codec": "h264",
            "encoder": "auto", "bitrate_mode": "cbr", "bitrate_kbps": 2500,
            "min_bitrate_kbps": 0, "max_bitrate_kbps": 0, "keyframe_seconds": 2,
            "custom_options": "", "auto_reconnect": False})
        rec_codec = "hevc" if have_hevc else "h264"
        set_vr_video(width=1920, height=1080, fps=60, codec=rec_codec, quality="balanced")
        cfg = client.ok("get_vr_capture_settings")
        check(cfg["video"]["width"] == 1920 and cfg["video"]["fps"] == 60
              and cfg["streaming_video"]["width"] == 1280
              and cfg["streaming_video"]["height"] == 720
              and cfg["streaming_video"]["fps"] == 60,
              "test 16: VR recording and streaming keep independent video configurations")
        check(cfg["capture"].get("overlay_excluded") is True
              and "not implemented" in cfg["capture"].get("overlay_note", "").lower(),
              "test 21: overlay capture exclusion is enabled and in-headset overlay is clearly separate")
        ovs = client.ok("get_overlay_status")
        check(ovs.get("hide_from_capture") is True,
              "test 21: overlay status reports hide_from_capture enabled")

        start = client.ok("start_vr_capture", {"start_recording": True, "start_streaming": True})
        check(start.get("started") is True and start.get("recording_requested") is True
              and start.get("streaming_requested") is True,
              "test 16: start_vr_capture starts VR recording and streaming together")
        wait_rec(client, True)
        wait_live(client, True)
        vr_path = wait_until(lambda: client.ok("get_recording_status").get("path"), 20, 0.2,
                             "simultaneous VR recording path")
        time.sleep(1.0)
        wait_until(lambda: ("mic:" + vr_mic) in client.ok("get_audio_levels").get("channels", []),
                   6, 0.2, "headset microphone capture channel")
        time.sleep(2.4)
        ovs = client.ok("get_overlay_status")
        check(ovs.get("recording") is True and ovs.get("streaming") is True,
              "test 16: overlay status reports VR recording and streaming active")
        # Overlay IPC read path still answers during VR outputs.
        from stream_integration import overlay_call
        ipc = overlay_call(root, "get_overlay_status")
        check(ipc.get("recording") is True and ipc.get("hide_from_capture") is True,
              "test 21: overlay IPC reports recording and hide_from_capture")
        perf = client.ok("get_vr_performance")
        check(perf.get("recording_active") is True and perf.get("streaming_active") is True
              and perf.get("recording_fps", 0) > 15.0 and perf.get("streaming_fps", 0) > 15.0,
              "test 16: performance reports real FPS for both VR outputs")
        check(perf.get("requested_recording_fps") == 60
              and perf.get("requested_stream_fps") == 60
              and perf.get("headset_refresh_rate") == 90.0,
              "test 16: recording and streaming FPS stay separate from headset refresh")
        check("recording_encoder_lag_frames" in perf and "streaming_encoder_lag_frames" in perf
              and "recording_dropped_frames" in perf and "streaming_dropped_frames" in perf,
              "test 16: performance separates recording and streaming lag/drop metrics")
        cap = client.ok("get_vr_capture_status")
        check(cap.get("recording_active") is True and cap.get("streaming_active") is True
              and cap.get("recording_output", {}).get("width") == 1920
              and cap.get("streaming_output", {}).get("width") == 1280,
              "test 16: capture status reports independent recording and streaming outputs")
        res = client.request("resources/read", {"uri": "vr://performance"})
        json.loads(res["result"]["contents"][0]["text"])
        ws = client.ok("get_vr_capture_status")
        check(ws.get("active") is True, "VR capture remains active while both outputs run")

        stop_all(client)
        wait_until(lambda: not client.ok("get_vr_capture_status").get("active"), 10, 0.2,
                   "VR capture stopped after outputs")
        rc, err = srv.wait_done(10)
        servers.remove(srv)
        if rc != 0:
            raise Failure(f"test 16: RTMP listener ended with rc={rc}: {err[-400:]}")
        time.sleep(0.35)
        if not os.path.exists(vr_path) or not os.path.exists(flv):
            raise Failure("test 16: recording or stream output missing")
        rinfo, rv = video_stream(vr_path)
        check(rv.get("codec_name") == ("hevc" if rec_codec == "hevc" else "h264")
              and int(rv["width"]) == 1920 and int(rv["height"]) == 1080
              and abs(fps_of(rv) - 60.0) < 3.0,
              "test 16: simultaneous recording keeps its own 1080p60 codec/settings")
        sinfo = json.loads(__import__("subprocess").check_output(
            ["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", flv],
            text=True))
        sv = [s for s in sinfo["streams"] if s.get("codec_type") == "video"][0]
        check(sv.get("codec_name") == "h264" and int(sv["width"]) == 1280
              and int(sv["height"]) == 720 and abs(fps_of(sv) - 60.0) < 4.0,
              "test 16: simultaneous stream keeps its own 720p60 H.264 settings")

        # test 13/15: audio mixes are independent in real recorded and streamed files.
        rec_audio = ai.decode_audio(vr_path)
        _, rec_amps = ai.analysis(rec_audio, 0.7, 0.8)
        print("INFO VR recording amps", {k: round(v, 3) for k, v in rec_amps.items()})
        check(ai.present(rec_amps["Roblox"]) and ai.absent(rec_amps["Discord"]),
              "test 13/15: recording contains VR game audio and excludes the other app")
        stream_audio = ai.decode_audio(flv)
        _, stream_amps = ai.analysis(stream_audio, 0.7, 0.8)
        print("INFO VR streaming amps", {k: round(v, 3) for k, v in stream_amps.items()})
        check(ai.present(stream_amps["Discord"]) and ai.absent(stream_amps["Roblox"]),
              "test 15: streaming contains the non-VR app and excludes VR game audio")
        check(ai.present(rec_amps["Roblox"]) != ai.present(stream_amps["Roblox"]),
              "test 15: VR game audio can be included in recording and excluded from streaming")

        # 17/18: headset disconnect and VR application close stop active VR outputs.
        for label, end_state in (
            ("test 17 headset disconnect",
             make_state(root, headset=False, session=False, apps=[], windows=[])),
            ("test 18 application close",
             make_state(root, headset=True, session=True, apps=[], windows=[roblox_win])),
        ):
            write_state(active_state)
            refresh(client)
            set_vr_video(width=1280, height=720, fps=60, codec="h264")
            res = client.ok("start_vr_capture", {"start_recording": True})
            check(res.get("started") is True
                  and (res.get("recording") is True or res.get("recording_requested") is True),
                  f"{label}: VR recording starts before the transition")
            wait_rec(client, True)
            time.sleep(0.8)
            write_state(end_state)
            refresh(client)
            wait_rec(client, False, 15)
            wait_until(lambda: client.ok("get_vr_capture_status").get("active") is False,
                       10, 0.2, f"{label}: VR capture stops")
            vr_status = get_vr(client)
            if "headset" in label:
                check(vr_status.get("headset_connected") is False
                      and vr_status.get("session_running") is False,
                      f"{label}: disconnect state is reported")
            else:
                check(vr_status.get("application_name", "") == ""
                      and vr_status.get("headset_connected") is True,
                      f"{label}: application close is reported while headset stays connected")

        # stop_on_session_end disabled: VR capture continues across a disconnect.
        client.ok("set_vr_capture_settings", {"stop_on_session_end": False})
        write_state(active_state)
        refresh(client)
        res = client.ok("start_vr_capture", {"start_recording": True})
        check(res.get("started") is True
              and (res.get("recording") is True or res.get("recording_requested") is True),
              "VR recording starts with stop_on_session_end off")
        wait_rec(client, True)
        time.sleep(0.7)
        write_state(make_state(root, headset=False, session=False, apps=[], windows=[]))
        refresh(client)
        time.sleep(1.1)
        check(rec_active(client) is True,
              "stop_on_session_end=false keeps VR recording running after disconnect")
        stop_all(client)
        client.ok("set_vr_capture_settings", {"stop_on_session_end": True})

        # 19: WiVRn server stop and restart transitions.
        write_state(active_state)
        refresh(client)
        stopped = make_state(root, installed=True, server=False, headset=False, session=False,
                             apps=[], windows=[])
        write_state(stopped)
        refresh(client)
        wi = client.ok("get_wivrn_status")
        check(wi.get("installed") is True and wi.get("server_running") is False
              and wi.get("dbus_service") is False and wi.get("headset_connected") is False,
              "test 19: stopping the WiVRn server is detected")
        restarted = make_state(root, installed=True, server=True, headset=False, session=False,
                               apps=[], windows=[])
        write_state(restarted)
        refresh(client)
        wi = client.ok("get_wivrn_status")
        check(wi.get("server_running") is True and wi.get("dbus_service") is True
              and wi.get("installed") is True and wi.get("headset_connected") is False,
              "test 19: restarting the WiVRn server is detected without a stale session")
        write_state(active_state)
        refresh(client)
        vr = get_vr(client)
        check(vr.get("active") is True and vr.get("vr_mode") is True
              and vr.get("application_name") == "Roblox",
              "test 19: VR state recovers after the WiVRn server restarts")

        # ------------------------------------------------ 22, 23: MCP surface
        for tool in ("get_vr_status", "get_vr_runtime", "get_vr_session", "get_vr_application",
                     "get_wivrn_status", "get_headset_status", "list_vr_sources",
                     "get_vr_capture_source", "get_vr_capture_settings", "get_vr_capture_status",
                     "refresh_vr_sources", "list_vr_profiles", "list_vr_audio_devices",
                     "get_vr_audio_settings", "get_vr_diagnostics", "get_openxr_status",
                     "get_wivrn_diagnostics", "get_vr_performance"):
            check("result" in client.request("tools/call", {"name": tool, "arguments": {}}),
                  f"test 22: MCP tool {tool} returns a structured result")
        for uri in ("vr://status", "vr://runtime", "vr://session", "vr://application",
                    "vr://sources", "vr://capture-settings", "vr://audio", "vr://performance",
                    "vr://diagnostics", "wivrn://status"):
            res = client.request("resources/read", {"uri": uri})
            data = json.loads(res["result"]["contents"][0]["text"])
            check(isinstance(data, (dict, list)), f"test 22: resource {uri} is valid JSON")
            if uri == "vr://status":
                check("runtime" in data and "headset_connected" in data and "application" in data,
                      "test 22: vr://status includes current VR state")
            if uri == "vr://performance":
                check("headset_refresh_rate" in data and "recording_fps" in data,
                      "test 22: vr://performance includes separate refresh and recording FPS")
            if uri == "vr://diagnostics":
                check("checks" in data, "test 23: vr://diagnostics exposes structured checks")
            if uri == "wivrn://status":
                check("installed" in data and "connection_transport_note" in data,
                      "test 22: wivrn://status exposes WiVRn details")
        res = client.request("prompts/get", {"name": "prepare_vr_recording", "arguments": {}})
        prompt_text = json.dumps(res)
        check("mirror" in prompt_text.lower() and "unsupported" in prompt_text.lower(),
              "test 22: prepare_vr_recording prompt describes mirror capture and unsupported modes")

        # ------------------------------------------------ desktop recording still works
        client.ok("set_vr_settings", {"enabled": False})
        client.ok("set_recording_settings", {
            "destination": out, "container": "mkv", "width": 1280, "height": 720,
            "fps": 30, "codec": "h264", "encoder": "auto", "bitrate_mode": "quality",
            "quality": "balanced", "keyframe_seconds": 2})
        client.ok("start_recording")
        wait_rec(client, True)
        desktop_path = wait_until(lambda: client.ok("get_recording_status").get("path"), 20, 0.2,
                                  "desktop recording path")
        time.sleep(1.8)
        check(rec_active(client) is True, "desktop recording still starts after VR mode is off")
        client.ok("stop_recording")
        wait_rec(client, False)
        time.sleep(0.35)
        _, dv = video_stream(desktop_path)
        check(int(dv["width"]) == 1280 and int(dv["height"]) == 720
              and abs(fps_of(dv) - 30.0) < 2.0,
              "desktop recording still uses its own 720p30 configuration")
        check(get_vr(client).get("vr_mode") is False,
              "VR mode is inactive after VR is disabled for desktop recording")

        # ------------------------------------------------------------ final state
        client.ok("set_vr_capture_settings", {"auto_recover_capture": True,
                                               "stop_on_session_end": True})
        vr = get_vr(client)
        check(vr.get("active") is True and vr.get("vr_enabled") is False,
              "VR state remains visible while VR mode is disabled")
        print("PASS: Phase 6 VR integration checks passed (simulated WiVRn state + real capture/audio pipelines)")
        print("INFO: physical headset, real desktop mirror portal capture and visual overlay exclusion "
              "were not tested by this automated run.")
    except Exception:
        traceback.print_exc()
        raise
    finally:
        for s in streams.values():
            try:
                s.stop()
            except Exception:
                pass
        if vmic:
            try:
                vmic.stop()
            except Exception:
                pass
        if other_vmic:
            try:
                other_vmic.stop()
            except Exception:
                pass
        for srv in servers:
            try:
                srv.kill()
            except Exception:
                pass
        try:
            if created_other_mic:
                ai.destroy_node(other_mic)
            if created_vr_mic:
                ai.destroy_node(vr_mic)
            if created_sink:
                ai.destroy_node(vr_sink)
        except Exception:
            pass
        if client:
            try:
                client.close()
            except Exception:
                pass
        if args.keep:
            print("INFO kept", root)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    try:
        main()
    except Failure as exc:
        print("FAIL:", exc)
        sys.exit(1)
    except Exception:
        sys.exit(1)
