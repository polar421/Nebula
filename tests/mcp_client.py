#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""External MCP client test for Nebula.

Starts the installed-style binary in MCP mode against a temporary config,
speaks MCP over stdio, and exercises the real controller. It needs no Python
packages: only the standard library.

Usage: python3 tests/mcp_client.py [--bin build/nebula] [--keep]
"""

import argparse
import json
import os
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import traceback

REQUIRED_TOOLS = {
    "start_recording", "stop_recording", "pause_recording", "resume_recording",
    "get_recording_status", "get_recording_settings", "set_recording_settings",
    "list_recordings", "get_recording_info", "rename_recording", "delete_recording",
    "start_streaming", "stop_streaming", "get_stream_status", "get_stream_settings",
    "set_stream_settings", "get_stream_health", "test_stream_connection",
    "get_stream_statistics", "get_stream_network_status", "get_stream_dropped_frames",
    "get_stream_encoder_status", "get_stream_connection_status", "get_stream_errors",
    "get_stream_encoder_capabilities", "list_stream_destinations", "get_stream_destination",
    "create_stream_destination", "update_stream_destination", "delete_stream_destination",
    "set_active_stream_destination", "set_stream_bitrate", "set_stream_resolution",
    "set_stream_fps", "set_stream_codec", "set_stream_bitrate_mode",
    "set_stream_audio_source", "set_stream_audio_volume", "set_stream_audio_exclusions",
    "list_stream_presets", "apply_stream_preset", "save_stream_preset", "delete_stream_preset",
    "list_audio_devices", "get_audio_device", "set_audio_input_device",
    "set_audio_output_device", "refresh_audio_devices", "list_audio_applications",
    "get_application_audio", "set_application_audio", "set_application_volume",
    "set_application_mute", "set_audio_exclusions", "get_audio_settings",
    "set_audio_settings", "set_microphone", "get_recording_audio_mix",
    "set_recording_audio_mix", "get_streaming_audio_mix", "set_streaming_audio_mix",
    "set_audio_source_volume", "set_audio_source_enabled", "get_microphone_settings",
    "set_microphone_settings", "set_microphone_mute", "set_microphone_gain",
    "get_audio_tracks", "set_audio_tracks", "create_audio_track", "delete_audio_track",
    "assign_audio_source_to_track", "get_audio_levels", "get_audio_routing",
    "get_audio_diagnostics", "get_video_settings", "set_video_settings",
    "get_encoder_capabilities", "list_video_presets", "set_video_preset",
    "create_video_preset", "update_video_preset", "delete_video_preset",
    "get_recording_directory", "set_recording_directory", "estimate_recording_size",
    "get_vr_status", "list_vr_sources", "set_vr_source", "get_vr_settings",
    "set_vr_settings", "get_vr_runtime", "get_vr_session", "get_vr_application",
    "get_wivrn_status", "get_headset_status", "get_vr_capture_source",
    "set_vr_capture_source", "get_vr_capture_settings", "set_vr_capture_settings",
    "start_vr_capture", "stop_vr_capture", "get_vr_capture_status", "refresh_vr_sources",
    "list_vr_profiles", "get_vr_profile", "create_vr_profile", "update_vr_profile",
    "delete_vr_profile", "activate_vr_profile", "list_vr_audio_devices",
    "get_vr_audio_settings", "set_vr_audio_settings", "get_vr_diagnostics",
    "get_openxr_status", "get_wivrn_diagnostics", "get_vr_performance",
    "list_sources", "add_source", "remove_source",
    "update_source", "set_source_enabled", "list_scenes", "set_active_scene",
    "list_profiles", "create_profile", "update_profile", "delete_profile", "activate_profile",
    "export_profile", "import_profile", "get_app_status", "get_system_stats",
    "get_audio_status", "get_capture_status", "get_diagnostics", "get_recent_errors",
    "show_overlay", "hide_overlay", "toggle_overlay", "get_overlay_status",
    "get_overlay_settings", "set_overlay_settings", "get_global_shortcuts",
    "set_global_shortcut", "reset_global_shortcut", "get_overlay_monitor",
    "set_overlay_monitor", "list_displays", "get_overlay_display",
    "set_overlay_display", "get_display_information", "get_display_status",
    "test_overlay_display", "refresh_displays",
    "start_recording_and_streaming", "get_output_status", "get_output_statistics",
    "get_resource_usage", "get_encoder_status", "get_recording_errors",
    "get_output_profiles", "set_recording_profile", "set_streaming_profile",
    "set_combined_profile", "check_output_feasibility", "get_output_diagnostics",
    # Phase 7 unified profiles, per-game detection, performance and diagnostics
    "get_profile", "duplicate_profile", "set_default_profile", "get_active_profile", "assign_profile_to_application",
    "remove_profile_assignment",
    "list_running_applications", "list_detected_games", "get_game_profile", "set_game_profile",
    "get_auto_profile_switching", "set_auto_profile_switching",
    "get_performance_status", "get_hardware_capabilities", "get_gpu_statistics",
    "get_cpu_statistics", "get_memory_statistics", "get_recording_performance",
    "get_streaming_performance", "get_performance_recommendations", "analyze_performance",
    "get_optimization_settings", "set_optimization_settings", "run_encoder_benchmark",
    "run_capture_benchmark", "run_output_benchmark", "get_benchmark_results",
    "get_application_diagnostics", "get_component_status", "get_dependency_status",
    "get_runtime_information",
}

OPTIONAL_TOOLS = set()


class Failure(Exception):
    pass


class ApprovalBridge:
    """Test-host approval endpoint for the overlay Unix socket."""

    def __init__(self, runtime_dir):
        self.path = os.path.join(runtime_dir, f"nebula-overlay-{os.getuid()}.sock")
        if os.path.exists(self.path):
            os.unlink(self.path)
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.bind(self.path)
        os.chmod(self.path, 0o600)
        self.sock.listen(8)
        self.stop = False
        self.approve = True
        self.requests = []
        self.thread = threading.Thread(target=self._loop, daemon=True)
        self.thread.start()

    def _loop(self):
        self.sock.settimeout(0.2)
        while not self.stop:
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with conn:
                buf = b""
                conn.settimeout(2)
                try:
                    while b"\n" not in buf:
                        chunk = conn.recv(65536)
                        if not chunk:
                            break
                        buf += chunk
                    req = json.loads(buf.split(b"\n", 1)[0].decode() or "{}")
                    self.requests.append(req)
                    if req.get("method") == "approve_recording_action":
                        resp = {"ok": True, "result": {"approved": bool(self.approve)}}
                    else:
                        resp = {"ok": False, "error": "unsupported test host method"}
                    conn.sendall((json.dumps(resp) + "\n").encode())
                except Exception:
                    pass

    def close(self):
        self.stop = True
        try:
            self.sock.close()
        except OSError:
            pass
        try:
            os.unlink(self.path)
        except OSError:
            pass


class Client:
    def __init__(self, binary, extra_args=None, env_overrides=None):
        self.binary = binary
        self.env = dict(os.environ)
        self.env["QT_QPA_PLATFORM"] = "offscreen"
        self.env.update(env_overrides or {})
        self.proc = subprocess.Popen(
            [binary, "mcp", *(extra_args or [])],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            env=self.env,
        )
        self.next_id = 1
        self.notifications = []
        self.stderr_lines = []
        self.rbuf = b""

    def send(self, method, params=None, notify=False):
        msg = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            msg["params"] = params
        if not notify:
            msg["id"] = self.next_id
            self.next_id += 1
        self.proc.stdin.write((json.dumps(msg) + "\n").encode())
        self.proc.stdin.flush()
        return None if notify else msg["id"]

    def _readline(self, timeout):
        end = time.monotonic() + timeout
        fd = self.proc.stdout.fileno()
        while b"\n" not in self.rbuf:
            left = end - time.monotonic()
            if left <= 0:
                raise TimeoutError("no MCP response")
            ready, _, _ = select.select([fd], [], [], left)
            if not ready:
                raise TimeoutError("no MCP response")
            chunk = os.read(fd, 65536)
            if not chunk:
                raise Failure("server closed stdout; stderr:\n" + self.stderr_text())
            self.rbuf += chunk
        line, self.rbuf = self.rbuf.split(b"\n", 1)
        line = line.strip()
        if not line:
            return self._readline(max(0.0, end - time.monotonic()))
        try:
            return json.loads(line.decode())
        except (UnicodeDecodeError, json.JSONDecodeError):
            raise Failure("non-JSON line on stdout: " + line[:500].decode(errors="replace"))

    def wait(self, request_id, timeout=30.0):
        end = time.monotonic() + timeout
        while True:
            left = end - time.monotonic()
            if left <= 0:
                raise TimeoutError("timed out waiting for MCP response")
            msg = self._readline(left)
            if msg.get("id") == request_id:
                return msg
            self.notifications.append(msg)

    def request(self, method, params=None, timeout=30.0):
        return self.wait(self.send(method, params), timeout)

    def notify(self, method, params=None):
        self.send(method, params, notify=True)

    def tool(self, name, arguments=None, timeout=60.0):
        response = self.request("tools/call", {"name": name, "arguments": arguments or {}}, timeout)
        if "error" in response:
            raise Failure(f"protocol error from {name}: {response['error']}")
        return response["result"]

    def ok(self, name, arguments=None, timeout=60.0):
        result = self.tool(name, arguments, timeout)
        if result.get("isError"):
            raise Failure(f"{name} failed: {result.get('structuredContent')}")
        return result.get("structuredContent", {})

    def error(self, name, arguments=None, code=None):
        result = self.tool(name, arguments)
        if not result.get("isError"):
            raise Failure(f"{name} should have failed but succeeded: {result}")
        err = result.get("structuredContent", {}).get("error", {})
        if code and err.get("code") != code:
            raise Failure(f"{name} returned {err} instead of code {code}")
        return err

    def stderr_text(self):
        try:
            return self.proc.stderr.read().decode(errors="replace")
        except Exception:
            return ""

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        return self.stderr_text()


def check(condition, message):
    if not condition:
        raise Failure(message)
    print("PASS", message)


def wait_until(fn, timeout=15.0, interval=0.25, what="condition"):
    end = time.monotonic() + timeout
    last = None
    while time.monotonic() < end:
        last = fn()
        if last:
            return last
        time.sleep(interval)
    raise Failure(f"timed out waiting for {what}; last={last}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join("build", "nebula"))
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    binary = os.path.abspath(args.bin)
    if not os.path.exists(binary):
        raise Failure(f"binary not found: {binary}")

    root = tempfile.mkdtemp(prefix="nebula-mcp-test-")
    config = os.path.join(root, "config")
    state = os.path.join(root, "state")
    data = os.path.join(root, "data")
    out = os.path.join(root, "Videos")
    runtime = os.path.join(root, "runtime")
    for d in (config, state, data, out, runtime):
        os.makedirs(d, exist_ok=True)
    os.chmod(runtime, 0o700)
    approval = ApprovalBridge(runtime)
    env = {"XDG_CONFIG_HOME": config, "XDG_STATE_HOME": state, "XDG_DATA_HOME": data,
           "XDG_CACHE_HOME": os.path.join(root, "cache"), "XDG_RUNTIME_DIR": runtime}
    client = Client(binary, ["--permissions", "full"], env)
    read_only = None
    trusted = None
    reduced = None
    try:
        init = client.request("initialize", {
            "protocolVersion": "2025-06-18",
            "capabilities": {},
            "clientInfo": {"name": "nebula-mcp-test", "version": "1.0"},
        })
        check("error" not in init, "initialize succeeds")
        info = init["result"]
        check(info["serverInfo"]["name"] == "nebula", "server identifies as nebula")
        check(info["protocolVersion"] in ("2025-11-25", "2025-06-18"), "protocol negotiated")
        client.notify("notifications/initialized")

        tools = client.request("tools/list")["result"]["tools"]
        names = {t["name"] for t in tools}
        missing = (REQUIRED_TOOLS | OPTIONAL_TOOLS) - names
        check(not missing, f"tool discovery returns {len(tools)} tools (missing: {sorted(missing)})")
        check(all("inputSchema" in t for t in tools), "every tool has an input schema")

        resources = client.request("resources/list")["result"]["resources"]
        uris = {r["uri"] for r in resources}
        required_resources = {"recorder://status", "recorder://capabilities", "recorder://settings",
                              "recording://status", "recording://recent", "streaming://status",
                              "streaming://settings", "streaming://destinations", "streaming://statistics",
                              "streaming://audio", "streaming://network", "streaming://errors",
                              "audio://devices", "audio://applications", "audio://routing",
                              "audio://recording-mix", "audio://streaming-mix", "audio://microphone",
                              "audio://tracks", "audio://status",
                              "video://settings", "video://capabilities", "video://presets",
                              "recording://library", "recording://storage",
                              "vr://status", "vr://runtime", "vr://session", "vr://application",
                              "vr://sources", "vr://capture-settings", "vr://audio",
                              "vr://performance", "vr://diagnostics", "wivrn://status",
                              "system://statistics", "profiles://list",
                              "overlay://status", "overlay://displays",
                              "output://status", "output://recording", "output://streaming",
                              "output://statistics", "output://resources", "output://errors",
                              "profiles://active", "profiles://assignments", "performance://status",
                              "performance://capabilities", "performance://recommendations",
                              "performance://benchmarks", "diagnostics://status", "diagnostics://errors"}
        check(required_resources <= uris, f"resource discovery returns {len(resources)} resources")

        prompts = client.request("prompts/list")["result"]["prompts"]
        prompt_names = {p["name"] for p in prompts}
        check({"optimize_recording", "prepare_vr_recording", "prepare_streaming",
               "diagnose_audio", "performance_check"} <= prompt_names,
              "prompt discovery returns the workflow prompts")
        prompt = client.request("prompts/get", {"name": "prepare_streaming", "arguments": {}})
        check(prompt["result"]["messages"][0]["role"] == "user", "prompt returns a user message")

        status = client.request("resources/read", {"uri": "recorder://status"})
        check(status["result"]["contents"][0]["mimeType"] == "application/json", "status resource is JSON")
        # Reading through the tool interface must agree with the resource.
        app_status = client.ok("get_app_status")
        check(app_status["app"] == "Nebula" and "recording" in app_status, "get_app_status returns state")
        overlay = client.ok("get_overlay_status")
        check(isinstance(overlay.get("available"), bool) and isinstance(overlay.get("visible"), bool),
              "overlay status reports availability and visibility")
        check("desktop_app_running" in overlay, "overlay status reports whether the GUI is running")
        overlay_settings = client.ok("get_overlay_settings")
        check(overlay_settings.get("enabled") is True and "toggle_overlay" in overlay_settings,
              "overlay settings expose enable state and hotkeys")
        shortcuts = client.ok("get_global_shortcuts")
        check({s["id"] for s in shortcuts["shortcuts"]} ==
              {"toggle_overlay", "toggle_recording", "toggle_streaming", "screenshot", "toggle_replay"},
              "global shortcut discovery returns all overlay actions")
        out_status = client.ok("get_output_status")
        check("recording" in out_status and "streaming" in out_status and out_status.get("isolated") is True,
              "output status reports recording and streaming separately")
        check("streaming" in client.ok("get_output_statistics") and "recording" in client.ok("get_output_statistics"),
              "output statistics keep recording and streaming counters separate")
        resources_now = client.ok("get_resource_usage")
        check("cpu" in resources_now and "gpu" in resources_now and "assessment" in resources_now,
              "resource usage returns CPU, GPU and feasibility assessment")
        encoders = client.ok("get_encoder_status")
        check("recording" in encoders and "streaming" in encoders,
              "encoder status lists both output pipelines")
        profiles_out = client.ok("get_output_profiles")
        rec_ids = {p["id"] for p in profiles_out["recording_profiles"]}
        stream_ids = {p["id"] for p in profiles_out["streaming_profiles"]}
        combined_ids = {p["id"] for p in profiles_out["combined_profiles"]}
        check({"rec-4k120-hevc", "rec-4k60-hevc", "rec-1080p60", "rec-small-file"} <= rec_ids,
              "built-in recording profiles are listed")
        check({"stream-youtube-1080p60", "stream-youtube-1440p60", "stream-twitch-1080p60",
               "stream-low-bandwidth"} <= stream_ids, "built-in streaming profiles are listed")
        check("vr-youtube-streaming" in combined_ids, "combined profile VR Recording + YouTube Streaming is listed")
        feas = client.ok("check_output_feasibility", {"recording_width": 3840, "recording_height": 2160,
                                                      "recording_fps": 120, "recording_codec": "hevc",
                                                      "streaming_width": 1920, "streaming_height": 1080,
                                                      "streaming_fps": 60, "streaming_codec": "h264"})
        check(feas.get("settings_unchanged") is True and feas.get("supported") is True,
              "feasibility check accepts 4K120 HEVC plus 1080p60 H.264 without changing settings")
        bad = client.ok("check_output_feasibility", {"recording_width": 7680, "recording_height": 4320,
                                                     "recording_fps": 240, "recording_codec": "hevc"})
        check(bad.get("supported") is False, "feasibility check rejects unsupported combos")
        check("entries" in client.ok("get_recording_errors") and "count" in client.ok("get_recording_errors"), "recording errors are reported separately")
        check("errors" in client.ok("get_output_diagnostics"), "output diagnostics include separate errors")
        for uri in ("output://status", "output://recording", "output://streaming",
                    "output://statistics", "output://resources", "output://errors"):
            body = client.request("resources/read", {"uri": uri})["result"]["contents"][0]["text"]
            check(len(body) > 10, f"resource {uri} is readable")

        monitor = client.ok("get_overlay_monitor")
        check("labels" in monitor and "index" in monitor, "overlay monitor discovery works")
        displays = client.ok("list_displays")
        check(isinstance(displays.get("displays"), list) and "selected_id" in displays
              and "primary_id" in displays, "list_displays returns displays and selection state")
        overlay_display = client.ok("get_overlay_display")
        check("selected" in overlay_display and isinstance(overlay_display.get("available"), bool),
              "get_overlay_display returns the saved display and availability")
        display_status = client.ok("get_display_status")
        check("overlay_screen" in display_status and "connected_count" in display_status,
              "get_display_status returns the real overlay screen and display count")
        display_info = client.ok("get_display_information")
        check(isinstance(display_info.get("displays"), list),
              "get_display_information returns display details")
        refreshed = client.ok("refresh_displays")
        check(isinstance(refreshed.get("displays"), list) and "count" in refreshed,
              "refresh_displays rescans the display list")
        if not overlay["desktop_app_running"]:
            client.error("show_overlay", code="overlay_unavailable")
            client.error("set_overlay_settings", {"dim_opacity": 80}, code="overlay_unavailable")
            client.error("set_overlay_display", {"id": "primary"}, code="overlay_unavailable")
            client.error("test_overlay_display", code="overlay_unavailable")
        overlay_resource = client.request("resources/read", {"uri": "overlay://status"})
        check(overlay_resource["result"]["contents"][0]["mimeType"] == "application/json",
              "overlay resource is JSON")
        displays_resource = client.request("resources/read", {"uri": "overlay://displays"})
        displays_json = json.loads(displays_resource["result"]["contents"][0]["text"])
        check(displays_resource["result"]["contents"][0]["mimeType"] == "application/json"
              and isinstance(displays_json.get("displays"), list),
              "overlay://displays resource is JSON with the display list")

        # Service and destination changes must not wait for the asynchronous GPU probe.
        client.ok("set_stream_settings", {"provider": "custom"})
        client.ok("set_recording_settings", {"destination": out, "confirm": True})

        def caps_ready():
            c = client.ok("get_encoder_capabilities")
            return c if c.get("caps_ready") else None
        caps = wait_until(caps_ready, timeout=15, what="hardware capabilities")
        check("gpu" in caps and ("h264" in caps or "x264" in caps), "capability detection completed")
        check("limits" in caps and "rate_control" in caps and "color_formats" in caps,
              "encoder capabilities list real limits and rate control modes")
        print("INFO capabilities:", {k: caps.get(k) for k in ("gpu", "h264", "hevc", "tenbit", "x264", "x265")})

        stats = client.ok("get_system_stats")
        check("cpu" in stats and "disk" in stats and "gpu" in stats, "system statistics are structured")

        recordings = client.ok("get_recording_settings")
        check(recordings["video"]["fps"] > 0, "recording settings are readable")
        client.ok("set_recording_settings", {
            "width": 1280, "height": 720, "fps": 30, "codec": "h264",
            "bitrate_mode": "quality", "destination": out, "confirm": True,
        })
        updated = client.ok("get_recording_settings")
        check(updated["video"]["width"] == 1280 and updated["video"]["height"] == 720,
              "recording settings change and persist")
        check(updated["video"]["color_format"] == "yuv420p", "colour format is reported")
        check(os.path.isabs(updated["destination"]) and updated["destination"] == out,
              "recording destination changed")
        if caps.get("tenbit"):
            client.ok("set_video_settings", {"profile": "vr", "codec": "hevc",
                                             "color_format": "p010le"})
            check(client.ok("get_video_settings", {"profile": "vr"})["vr"]["color_format"] == "p010le",
                  "colour format changes to 10-bit")
            client.ok("set_video_settings", {"profile": "vr", "color_format": "yuv420p"})

        bad = client.error("set_video_settings", {"profile": "recording", "width": 7, "height": 720})
        check(bad["code"] == "invalid_argument", "unsupported video settings return a useful error")

        # Advanced video controls: scaling, encoder preset, custom options, rate control.
        client.ok("set_video_settings", {"profile": "recording", "scaling": "bicubic",
                                         "encoder_preset": "p5" if caps.get("h264") else "faster",
                                         "custom_options": "aq-strength=7;rc=bad"})
        advanced = client.ok("get_video_settings", {"profile": "recording"})["recording"]
        check(advanced["scaling"] == "bicubic" and advanced["encoder_preset"] != "auto",
              "scaling and encoder preset are saved")
        check("rc=bad" not in advanced["custom_options"], "unsafe custom encoder options are dropped")
        client.ok("set_video_settings", {"profile": "recording", "bitrate_mode": "cbr",
                                         "bitrate_kbps": 8000})
        cbr = client.ok("get_video_settings", {"profile": "recording"})["recording"]
        check(cbr["bitrate_mode"] == "cbr" and cbr["bitrate_kbps"] == 8000,
              "constant bitrate mode is saved")
        client.ok("set_video_settings", {"profile": "recording", "bitrate_mode": "vbr",
                                         "bitrate_kbps": 10000, "max_bitrate_kbps": 16000})
        vbr = client.ok("get_video_settings", {"profile": "recording"})["recording"]
        check(vbr["bitrate_mode"] == "vbr" and vbr["max_bitrate_kbps"] == 16000,
              "variable bitrate target and maximum are saved")
        client.ok("set_video_settings", {"profile": "recording", "bitrate_mode": "quality",
                                         "quality": "maximum"})
        check(client.ok("get_video_settings", {"profile": "recording"})["recording"]["quality"] == "maximum",
              "maximum quality preset is saved")

        # Recording presets: built-ins are fixed, user copies can be edited.
        presets = client.ok("list_video_presets")["presets"]
        ids = {p["id"] for p in presets}
        check({"small-files", "balanced", "high-quality", "4k60", "4k120"} <= ids,
              "five built-in video presets are listed")
        client.ok("set_video_preset", {"profile": "recording", "preset": "balanced"})
        check(client.ok("get_video_settings", {"profile": "recording"})["recording"]["width"] == 1920,
              "a built-in preset applies to recording")
        created = client.ok("create_video_preset", {"name": "MCP Custom", "based_on": "balanced",
                                                    "fps": 30, "bitrate_mode": "vbr",
                                                    "bitrate_kbps": 9000, "max_bitrate_kbps": 14000})
        check(created["id"].startswith("custom-"), "user preset created as a copy")
        client.ok("update_video_preset", {"id": created["id"], "fps": 60, "quality": "high"})
        custom = next(p for p in client.ok("list_video_presets")["presets"] if p["id"] == created["id"])
        check(custom["video"]["fps"] == 60 and custom["video"]["quality"] == "high",
              "user preset updated without touching the built-in")
        client.ok("set_video_preset", {"profile": "recording", "preset": created["id"]})
        client.ok("set_video_settings", {"profile": "recording", "width": 1280, "height": 720,
                                         "fps": 30})
        defaults = client.ok("create_video_preset", {"name": "MCP Defaults",
                                                     "copy_current": False})
        check(defaults["video"]["width"] == 1920 and defaults["video"]["height"] == 1080,
              "copy_current=false starts from defaults")
        client.ok("delete_video_preset", {"id": defaults["id"]})
        client.ok("set_video_settings", {"profile": "recording", "width": 1920, "height": 1080,
                                         "fps": 60, "codec": "h264",
                                         "bitrate_mode": "quality", "quality": "high"})
        check(client.ok("get_video_settings", {"profile": "recording"})["recording"]["fps"] == 60,
              "user preset applies")
        client.error("delete_video_preset", {"id": "balanced"}, "conflict")
        client.ok("delete_video_preset", {"id": created["id"]})
        check(not any(p["id"] == created["id"] for p in client.ok("list_video_presets")["presets"]),
              "user preset deleted")

        # Recording destination, filename rules and size estimation.
        storage = client.ok("get_recording_directory")
        check(storage["directory"] == out and "free_bytes" in storage,
              "recording directory and free space are readable")
        alt = os.path.join(root, "Videos2")
        client.ok("set_recording_directory", {"directory": alt, "confirm": True,
                                              "filename_template": "{date}_{time}_{codec}_{fps}",
                                              "low_space_warning_gb": 5})
        storage = client.ok("get_recording_directory")
        check(storage["directory"] == alt and storage["low_space_warning_gb"] == 5,
              "recording directory and filename rules change")
        check("{codec}" not in storage["filename_example"] and storage["filename_example"].endswith(".mkv"),
              "filename template renders an example")
        client.ok("set_recording_directory", {"directory": out, "confirm": True,
                                              "filename_template": "{date}_{time}"})
        client.ok("set_audio_settings", {"profile": "recording", "track_count": 2})
        estimate = client.ok("estimate_recording_size", {"duration_seconds": 600,
                                                         "width": 1920, "height": 1080, "fps": 60,
                                                         "codec": "h264", "bitrate_mode": "cbr",
                                                         "bitrate_kbps": 12000})
        check(estimate["estimated_bytes"] > 0 and estimate["quality_driven"] is False,
              "constant bitrate size estimate is computed")
        check(estimate["audio_kbps"] == 384,
              "size estimate counts both audio tracks")
        quality_estimate = client.ok("estimate_recording_size", {"duration_minutes": 10,
                                                                 "bitrate_mode": "quality"})
        check(quality_estimate["quality_driven"] is True and "estimate" in quality_estimate["note"].lower(),
              "quality mode estimate is marked as an estimate")
        for uri in ("video://settings", "video://presets", "recording://storage", "recording://library"):
            body = client.request("resources/read", {"uri": uri})["result"]["contents"][0]["text"]
            check(len(body) > 10, f"resource {uri} is readable")
        client.ok("set_video_settings", {"profile": "recording", "width": 1920, "height": 1080,
                                         "fps": 60, "codec": "h264", "bitrate_mode": "quality",
                                         "quality": "balanced", "scaling": "bilinear",
                                         "encoder_preset": "auto", "custom_options": ""})

        audio = client.ok("get_audio_settings")
        check("recording" in audio and "streaming" in audio, "both audio mixes are independent")
        devices = client.ok("list_audio_devices")
        if devices["microphones"]:
            original_mic = audio["recording"]["mic_node"]
            candidate = devices["microphones"][0]
            value = candidate.get("value") if isinstance(candidate, dict) else candidate
            client.ok("set_microphone", {"profile": "recording", "device": value, "enabled": True})
            check(client.ok("get_audio_settings")["recording"]["mic_node"] == value,
                  "microphone selection changes the recording mix")
            client.ok("set_audio_settings", {"profile": "recording", "mic_node": original_mic})
        client.ok("set_audio_settings", {"profile": "recording", "track_count": 3})
        check(client.ok("get_recording_audio_mix")["apps"]["enabled"] is True,
              "recording mixes expose application bus state")
        check(client.ok("get_audio_settings")["recording"]["track_count"] == 3,
              "recording track count changes")
        client.ok("set_audio_settings", {"profile": "recording", "track_count": 2})
        apps = client.ok("list_audio_applications")["applications"]
        print("INFO audio applications:", [a["app"] for a in apps])
        if len(apps) >= 2:
            first, second = apps[0]["app"], apps[1]["app"]
            client.ok("set_application_audio", {"app": first, "profile": "recording", "enabled": False})
            client.ok("set_application_audio", {"app": second, "profile": "streaming", "enabled": False})
            rec_mix = client.ok("get_recording_audio_mix")
            stream_mix = client.ok("get_streaming_audio_mix")
            rec_app = next((a for a in rec_mix["included_applications"] if a["app"] == first), None)
            stream_app = next((a for a in stream_mix["included_applications"] if a["app"] == second), None)
            check(rec_app is not None and rec_app["enabled"] is False,
                  f"{first} is excluded from recording")
            check(stream_app is not None and stream_app["enabled"] is False,
                  f"{second} is excluded from streaming")
            client.ok("set_application_audio", {"app": first, "profile": "recording", "enabled": True})
            client.ok("set_application_audio", {"app": second, "profile": "streaming", "enabled": True})
        else:
            print("SKIP application exclusion: fewer than two running audio applications")

        client.ok("create_profile", {"name": "MCP Test", "description": "created by mcp_client.py"})
        profiles = client.ok("list_profiles")["profiles"]
        check(any(p["name"] == "MCP Test" and not p["builtin"] for p in profiles), "profile created")
        exported = client.ok("export_profile", {"name": "MCP Test"})
        check("stream" in exported["settings"], "profile exports settings")
        check("stream_key" not in exported["settings"].get("stream", {}), "export never contains a stream key")
        client.ok("activate_profile", {"name": "MCP Test"})
        client.ok("import_profile", {"name": "MCP Import", "profile": exported["settings"], "confirm": True})
        check(any(p["name"] == "MCP Import" for p in client.ok("list_profiles")["profiles"]),
              "profile imported")
        client.error("delete_profile", {"name": "MCP Import"}, "confirmation_required")
        client.ok("delete_profile", {"name": "MCP Import", "confirm": True})
        client.ok("delete_profile", {"name": "MCP Test", "confirm": True})

        vr = client.ok("get_vr_status")
        check("runtime" in vr and "mirror" in vr, "VR status is readable")
        vr_sources = client.ok("list_vr_sources")
        check("sources" in vr_sources and vr_sources["runtime_detected"] is not None,
              "VR mirror sources are discovered")
        client.ok("set_vr_source", {"kind": "vr", "label": "WiVRn mirror"})
        client.ok("set_vr_settings", {"enabled": True, "fps": 120, "width": 2560, "height": 1440,
                                      "codec": "hevc" if caps.get("hevc") or caps.get("x265") else "h264"})
        vr = client.ok("get_vr_settings")
        check(vr["mirror"]["kind"] == "vr" and vr["video"]["fps"] == 120,
              "VR mirror source and 120 FPS profile set")
        # The VR profile would take over the next recording, so return to desktop mode.
        client.ok("set_vr_settings", {"enabled": False})
        check("session" in client.ok("get_vr_session") and "application" in client.ok("get_vr_application"),
              "VR session and application tools answer")
        check("runtimes" in client.ok("get_vr_runtime") and "headset" in client.ok("get_headset_status"),
              "VR runtime and headset tools answer")
        check("diagnostics" in client.ok("get_wivrn_diagnostics") and "checks" in client.ok("get_vr_diagnostics"),
              "VR and WiVRn diagnostics tools answer")
        check(isinstance(client.ok("get_vr_performance").get("headset_refresh_rate"), (int, float)),
              "VR performance reports headset refresh separately")
        for uri in ("vr://runtime", "vr://session", "vr://application", "vr://sources",
                    "vr://capture-settings", "vr://audio", "vr://performance", "vr://diagnostics",
                    "wivrn://status"):
            res = client.request("resources/read", {"uri": uri})
            check("result" in res and res["result"]["contents"][0]["mimeType"] == "application/json",
                  f"{uri} resource is readable")

        client.ok("add_source", {"name": "MCP Test Pattern", "kind": "test"})
        scenes = client.ok("list_scenes")["scenes"]
        check(any(s["name"] == "MCP Test Pattern" for s in scenes), "source scene added")
        client.ok("set_active_scene", {"name": "MCP Test Pattern"})
        check(client.ok("get_capture_status")["source_settings"]["kind"] == "test",
              "test pattern scene is the active source")

        client.request("resources/subscribe", {"uri": "recorder://status"})
        print("INFO pre-start status:", json.dumps(client.ok("get_app_status")))
        started = client.ok("start_recording")
        print("INFO start response:", json.dumps(started))
        def active_recording():
            state = client.ok("get_recording_status")
            return state if state.get("active") else None
        recording = wait_until(active_recording, timeout=20, what="recording to start")
        check(recording["active"], "recording starts with the real engine")
        time.sleep(2.0)
        during = client.ok("get_recording_status")
        check(during["bytes"] > 0 and during["duration_seconds"] > 0, "recording produces bytes and time")
        def recording_bitrate():
            state = client.ok("get_recording_status")
            return state if state.get("kbps", 0) > 0 else None
        during = wait_until(recording_bitrate, timeout=10, what="recording bitrate")
        print("INFO recording status:", json.dumps(during))
        check(during["kbps"] > 0, "recording reports a bitrate")
        check(during.get("encode_ms", -1) >= 0, "recording reports encoder time")
        if during.get("path"):
            client.error("delete_recording", {"path": during["path"], "confirm": True},
                         "not_removable")
            check(os.path.exists(during["path"]), "active recording cannot be deleted")
        client.ok("pause_recording")
        check(client.ok("get_recording_status")["paused"] is True, "recording pauses")
        time.sleep(0.5)
        client.ok("resume_recording")
        check(client.ok("get_recording_status")["paused"] is False, "recording resumes")
        time.sleep(1.0)
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="recording to stop")
        time.sleep(1.0)
        listing = wait_until(
            lambda: client.ok("list_recordings", {"limit": 10}) if client.ok("list_recordings", {"limit": 10})["count"] else None,
            timeout=20, what="recording to appear in the library")
        check(listing["count"] > 0, "recording appears in the library")
        item = listing["items"][0]
        check(os.path.exists(item["path"]), "recording file exists on disk")
        info = client.ok("get_recording_info", {"path": item["path"]})
        check(info["valid"] and info["duration_seconds"] > 1, "recording probes as valid media")
        check(info["width"] == 1920 and info["height"] == 1080 and info["fps"] >= 55,
              "the application records 1080p60 through MCP")
        check(info["width"] > 0 and info["fps"] > 0 and info["location"],
              "recording metadata includes resolution, frame rate and location")
        search = client.ok("list_recordings", {"search": "no-such-recording-xyz"})
        check(search["count"] == 0 and search["items"] == [], "recording search filters the library")
        by_size = client.ok("list_recordings", {"sort": "size", "descending": True})
        check(by_size["sort"] == "size" and by_size["descending"] is True,
              "recording library sorts by size")

        def stream_span(path, spec):
            out = subprocess.check_output(
                ["ffprobe", "-v", "error", "-select_streams", spec,
                 "-show_entries", "packet=pts_time,duration_time", "-of", "csv=p=0", path],
                text=True)
            rows = [line.split(",") for line in out.strip().splitlines() if line.strip()]
            if not rows:
                return 0.0
            return float(rows[-1][0]) + float(rows[-1][1] or 0) - float(rows[0][0])

        video_span = stream_span(item["path"], "v:0")
        audio_spans = [stream_span(item["path"], f"a:{i}") for i in range(2)]
        print(f"INFO spans: video={video_span:.3f} audio={audio_spans}")
        check(video_span > 1 and all(abs(span - video_span) < 0.2 for span in audio_spans),
              "both audio tracks match the video length")
        check(any(n.get("method") == "notifications/resources/updated"
                  for n in client.notifications), "resource update notification received")
        base = os.path.splitext(os.path.basename(item["path"]))[0]
        client.ok("rename_recording", {"path": item["path"], "new_name": base + "-renamed"})
        renamed = [i for i in client.ok("list_recordings", {"limit": 10})["items"]
                   if i["name"].startswith(base + "-renamed")]
        check(renamed, "recording renamed")
        client.error("delete_recording", {"path": renamed[0]["path"]}, "confirmation_required")
        client.ok("delete_recording", {"path": renamed[0]["path"], "confirm": True})
        check(not os.path.exists(renamed[0]["path"]), "recording deleted after confirmation")

        stream = client.ok("set_stream_settings", {
            "provider": "custom", "server_url": "rtmp://127.0.0.1:1935/live",
            "stream_key": "test-key-never-return", "confirm": True,
            "width": 1280, "height": 720, "fps": 30, "codec": "h264",
        })
        check(stream["key_configured"] is True, "streaming configured with a key")
        shown = json.dumps(client.ok("get_stream_settings"))
        check("test-key-never-return" not in shown and "stream_key" not in shown,
              "stream key is never returned")
        status_text = json.dumps(client.ok("get_stream_status"))
        app_text = json.dumps(client.ok("get_app_status"))
        check("test-key-never-return" not in status_text and "test-key-never-return" not in app_text
              and "rtmp://" not in app_text,
              "stream status never exposes the URL with the key")
        settings_text = client.request("resources/read", {"uri": "recorder://settings"})["result"]["contents"][0]["text"]
        check("test-key-never-return" not in settings_text, "settings resource redacts the key")
        health = client.ok("get_stream_health")
        check(health["health"] == "offline" and "dropped_percent" in health,
              "stream health works while offline")
        probe = client.ok("test_stream_connection")
        check(probe["key_sent"] is False and "reachable" in probe,
              "connection test never sends the stream key")
        start_attempt = client.tool("start_streaming")
        check(start_attempt.get("isError") or start_attempt["structuredContent"].get("started") is False,
              "streaming reports an error with no reachable RTMP server")
        if client.ok("get_stream_status").get("live"):
            client.ok("stop_streaming")
        client.ok("set_stream_settings", {"clear_stream_key": True, "confirm": True})
        check(client.ok("get_stream_settings")["key_configured"] is False, "stream key cleared")

        client.ok("set_stream_settings", {"provider": "custom",
                                          "server_url": "rtmps://127.0.0.1/live/SECRETURL999"})
        url_shown = json.dumps(client.ok("get_stream_settings"))
        url_settings = client.request("resources/read", {"uri": "recorder://settings"})["result"]["contents"][0]["text"]
        check("SECRETURL999" not in url_shown and "SECRETURL999" not in url_settings,
              "a key embedded in the custom URL is not returned")
        tls = client.ok("test_stream_connection")
        check(tls["tls"] is True and "tls_handshake" in tls and tls["key_sent"] is False,
              "RTMPS connection test performs a TLS handshake")
        client.ok("set_stream_settings", {"server_url": ""})

        diag = client.ok("get_diagnostics")
        check("capabilities" in diag and diag["mcp"]["permissions"] == "full", "diagnostics includes MCP state")
        errors = client.ok("get_recent_errors", {"limit": 5})
        check("entries" in errors, "recent errors are structured")

        read_only = Client(binary, ["--permissions", "read-only"], env)
        read_only.request("initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                                         "clientInfo": {"name": "read-only-test", "version": "1"}})
        read_only.notify("notifications/initialized")
        check(read_only.ok("get_app_status")["permissions"] == "read-only", "read-only status works")
        err = read_only.error("set_video_settings", {"profile": "recording", "fps": 30}, "permission_denied")
        check("permission" in err["message"].lower(), "read-only mode refuses changes")
        check("channel_count" in read_only.ok("get_audio_status"), "get_audio_status returns channels")

        trusted = Client(binary, ["--permissions", "full", "--trusted"], env)
        trusted.request("initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                                       "clientInfo": {"name": "trusted-test", "version": "1"}})
        trusted.notify("notifications/initialized")
        trusted.ok("create_profile", {"name": "Trusted Profile"})
        trusted.ok("delete_profile", {"name": "Trusted Profile"})
        check(True, "trusted local automation skips the confirmation prompt")

        runtime = f"/run/user/{os.getuid()}"
        if os.path.isdir(runtime) and os.path.exists(os.path.join(runtime, "pipewire-0")):
            # Freebuff starts the server without the session variables. The binary
            # must derive them, or the engine sees no audio devices.
            reduced_env = dict(env)
            reduced_env["XDG_RUNTIME_DIR"] = ""
            reduced_env["DBUS_SESSION_BUS_ADDRESS"] = ""
            reduced = Client(binary, ["--permissions", "read-only"], reduced_env)
            reduced.request("initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                                           "clientInfo": {"name": "reduced-env-test", "version": "1"}})
            reduced.notify("notifications/initialized")

            def reduced_caps():
                caps = reduced.ok("get_encoder_capabilities")
                return caps if caps.get("caps_ready") else None
            caps = wait_until(reduced_caps, timeout=20, what="reduced-environment capabilities")
            check(caps.get("audio", 0) > 0,
                  "audio devices work without a launcher-supplied XDG_RUNTIME_DIR")
        else:
            print("SKIP reduced environment: no PipeWire socket in", runtime)

        print("ALL MCP TESTS PASSED")
    finally:
        for c in (client, read_only, trusted, reduced):
            if c is None:
                continue
            stderr = c.close()
            if os.environ.get("NEBULA_MCP_TEST_VERBOSE"):
                sys.stderr.write(stderr[-4000:])
        approval.close()
        if args.keep:
            print("kept", root)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print("FAIL", exc, file=sys.stderr)
        traceback.print_exc()
        sys.exit(1)
