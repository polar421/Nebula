#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Real Phase 7 integration test: unified profiles, per-game automatic
switching with a controlled app-state file, profile output protection,
auto-start flags, performance/hardware tools, optimization settings,
real encoder/capture/output/simultaneous benchmarks, diagnostics,
overlay element settings, reset and invalid settings recovery.

Usage: python3 tests/phase7_integration.py [--bin build/nebula] [--keep]
"""
import argparse
import json
import os
import shutil
import sys
import tempfile
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_client import Client, Failure, check, wait_until  # noqa: E402
from audio_integration import init_client, wait_caps  # noqa: E402
from stream_integration import RtmpListener, free_port  # noqa: E402


def write_state(path, apps):
    with open(path, "w") as f:
        json.dump({"running_apps": apps}, f)


def roblox(pid, name="Roblox"):
    return {"name": name, "process": "RobloxPlayer", "exe": "/games/RobloxPlayer.exe",
            "app_id": "com.roblox.Roblox", "pid": pid, "game": True, "vr": False}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join("build", "nebula"))
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    binary = os.path.abspath(args.bin)
    if not os.path.exists(binary):
        raise Failure(f"binary not found: {binary}")

    root = tempfile.mkdtemp(prefix="nebula-phase7-test-")
    config = os.path.join(root, "config")
    state = os.path.join(root, "state")
    data = os.path.join(root, "data")
    cache = os.path.join(root, "cache")
    runtime = os.path.join(root, "runtime")
    out = os.path.join(root, "Videos")
    for d in (config, state, data, cache, out):
        os.makedirs(d, exist_ok=True)
    os.makedirs(runtime, mode=0o700, exist_ok=True)
    os.chmod(runtime, 0o700)
    game_state = os.path.join(root, "game_state.json")
    write_state(game_state, [])
    env = {"XDG_CONFIG_HOME": config, "XDG_STATE_HOME": state, "XDG_DATA_HOME": data,
           "XDG_CACHE_HOME": cache, "XDG_RUNTIME_DIR": runtime,
           "PIPEWIRE_RUNTIME_DIR": f"/run/user/{os.getuid()}",
           "NEBULA_TEST_OVERLAY_IPC": "1",
           "NEBULA_TEST_VR_STATE_FILE": game_state}
    client = None
    listener = None
    recovery_client = None
    try:
        client = Client(binary, ["--permissions", "full", "--trusted"], env)
        init_client(client)
        caps = wait_caps(client)
        check(caps.get("caps_ready") is True, "application starts and reports hardware capabilities")
        client.ok("set_recording_settings", {"destination": out, "width": 1280, "height": 720,
                                             "fps": 30, "codec": "h264",
                                             "bitrate_mode": "quality", "quality": "balanced"})
        client.ok("add_source", {"name": "Phase7 Test Pattern", "kind": "test"})
        client.ok("set_active_scene", {"name": "Phase7 Test Pattern"})

        # ------------------------------------------------ hardware & performance
        hw = client.ok("get_hardware_capabilities")
        for key in ("gpu", "cpu", "encoders", "codecs", "presets", "formats", "resolutions",
                    "frame_rates", "session_limits", "memory_total_mb", "summary", "notes", "ready"):
            check(key in hw, f"hardware capabilities include {key}")
        check(hw["gpu"].get("vendor") and hw["gpu"].get("model"), "GPU vendor and model are detected")
        check(any(e.get("id") == "vaapi" and e.get("kind") == "probe_only" for e in hw["encoders"]),
              "VAAPI is reported honestly as probe-only")
        check(all(e.get("id") not in ("amf", "qsv", "qsv_h264") for e in hw["encoders"]),
              "unimplemented AMF/QSV encoders are not claimed")
        check(any(n.lower().find("amf") >= 0 and n.lower().find("not implemented") >= 0 for n in hw["notes"]),
              "notes explain that AMF/QSV are not implemented")
        enc_caps = client.ok("get_encoder_capabilities")
        check("session_limits" in enc_caps and "vaapi_note" in enc_caps and enc_caps["caps_ready"],
              "encoder capabilities expose limits, VAAPI note and readiness")

        status = client.ok("get_performance_status")
        for key in ("cpu", "gpu", "memory", "recording", "streaming", "capture", "audio", "disk", "network", "vr"):
            check(key in status, f"performance status includes {key}")
        gpu_stats = client.ok("get_gpu_statistics")
        check("name" in gpu_stats and "utilization_percent" in gpu_stats, "GPU statistics are structured")
        cpu_stats = client.ok("get_cpu_statistics")
        check(cpu_stats.get("model") and cpu_stats.get("logical_cores", 0) > 0, "CPU statistics include model and cores")
        mem_stats = client.ok("get_memory_statistics")
        check(mem_stats.get("total_mb", 0) > 0 and "percent" in mem_stats, "memory statistics include totals and usage")
        for tool in ("get_recording_performance", "get_streaming_performance", "get_vr_performance"):
            client.ok(tool)
            check(True, f"{tool} works")
        recs = client.ok("get_performance_recommendations")
        check("recommendations" in recs and "count" in recs, "recommendations are structured")
        analysis = client.ok("analyze_performance")
        check("recommendations" in analysis and "can_record_and_stream" in analysis
              and "encoder_comparison" in analysis, "analyze_performance returns full analysis")

        # ---------------------------------------------------------- profiles
        listing = client.ok("list_profiles")
        by_id = {p["id"]: p for p in listing["profiles"]}
        builtin_ids = {"gaming-4k", "vr-gaming", "vr-streaming", "small-file", "streaming"}
        check(builtin_ids <= set(by_id), "five built-in profiles are listed")
        check(all(by_id[i]["builtin"] for i in builtin_ids), "built-ins are marked as built-in")
        check(all(by_id[i].get("category") for i in builtin_ids), "built-ins have categories")
        g4k = by_id["gaming-4k"]
        check(g4k["recording"]["video"]["width"] == 3840 and g4k["recording"]["video"]["height"] == 2160
              and g4k["recording"]["video"]["fps"] == 60,
              "Gaming 4K stores 4K 60 recording settings")
        check(by_id["small-file"]["recording"]["video"]["quality_key"] == "small",
              "Small File Recording prioritises small-file quality")
        check(by_id["vr-gaming"]["vr"]["preferred_runtime"] and by_id["vr-gaming"]["vr"]["capture_source"] == "mirror",
              "VR Gaming stores VR runtime and mirror capture preferences")
        check(by_id["vr-streaming"]["streaming"]["video"]["width"] == 2560
              and by_id["vr-streaming"]["recording"]["video"]["width"] == 3840,
              "VR Streaming stores separate 4K recording and 1440p streaming configuration")
        check(by_id["streaming"]["streaming"]["video"]["mode_key"] == "cbr",
              "Streaming profile stores streaming bitrate mode")
        check("last_used_at" in g4k and "assigned_applications" in g4k, "profile info includes last used and assignments")
        active = client.ok("get_active_profile")
        check("active_profile" in active and "active_profile_id" in active,
              "active profile state is reported after startup")
        check(client.ok("get_auto_profile_switching")["enabled"] is True, "automatic profile switching is on by default")

        # Create a streaming profile while a key is configured; keys must never appear.
        secret = "phase7-secret-key-" + str(os.getpid())
        dest = client.ok("create_stream_destination", {
            "name": "Phase7 Local", "provider": "custom",
            "server_url": f"rtmp://127.0.0.1:{free_port()}/live",
            "stream_key": secret, "confirm": True})
        client.ok("set_active_stream_destination", {"id": dest["id"]})
        check(client.ok("get_stream_status")["key_configured"] is True, "stream key is configured separately")
        created_stream = client.ok("create_profile", {"name": "Phase 7 Streaming", "type": "streaming",
                                                      "category": "Tests", "note": "streaming profile"})
        spid = created_stream["profile"]["id"]
        exp = client.ok("export_profile", {"id": spid})
        check(exp.get("secrets_omitted") is True and "key_ignored" in exp, "export flags say secrets are omitted")
        exported_text = json.dumps(exp)
        check(secret not in exported_text, "exported profile and settings never contain the live stream key")
        check(exp["format"] == "nebula-profile" and exp["profile"]["type"] == "streaming",
              "export returns a portable nebula-profile object")
        check("settings" in exp, "export keeps the legacy redacted settings snapshot")

        # A custom URL with an embedded secret must not leak into profiles, exports,
        # compatibility snapshots or the saved profile section of settings.json.
        url_secret = f"phase7-url-secret-{os.getpid()}"
        dest_url = client.ok("create_stream_destination", {
            "name": "Phase7 Embedded URL", "provider": "custom",
            "server_url": f"rtmps://127.0.0.1:443/live/{url_secret}",
            "stream_key": "separate-url-dest-key", "confirm": True})
        client.ok("set_active_stream_destination", {"id": dest_url["id"]})
        url_profile = client.ok("create_profile", {"name": "Phase 7 URL Secret", "type": "streaming"})
        url_exp = client.ok("export_profile", {"name": "Phase 7 URL Secret"})
        url_text = json.dumps(url_exp)
        check(url_secret not in url_text, "embedded URL secrets never appear in profile exports")
        check("server_url" not in url_exp["profile"]["streaming"]["stream"],
              "profile stream records carry no server URL")
        check("server_url" not in url_exp["settings"]["stream"],
              "exported compatibility snapshot carries no stream server URL")
        url_profile_text = json.dumps(client.ok("get_profile", {"id": url_profile["profile"]["id"]}))
        check(url_secret not in url_profile_text, "embedded URL secrets never appear in profile details")
        with open(os.path.join(config, "nebula", "settings.json")) as f:
            disk_settings = json.load(f)
        check(url_secret not in json.dumps(disk_settings.get("unified_profiles", [])),
              "saved profile definitions never contain a custom stream URL secret")
        client.ok("delete_profile", {"name": "Phase 7 URL Secret", "confirm": True})
        client.ok("delete_stream_destination", {"id": dest_url["id"], "confirm": True})
        client.ok("set_active_stream_destination", {"id": dest["id"]})

        # Malformed/traversal profile imports are rejected and no key is imported.
        bad = {"name": "Bad Dir", "type": "recording",
               "recording": {"video": {"width": 1920, "height": 1080, "fps": 60},
                             "recordings_dir": "/etc/nebula"}}
        client.error("import_profile", {"profile": bad, "confirm": True}, code="invalid_argument")
        bad2 = {"name": "Bad Type", "type": "shell"}
        client.error("import_profile", {"profile": bad2, "confirm": True}, code="invalid_argument")
        client.error("import_profile", {"profile_json": "{not json", "confirm": True}, code="invalid_argument")
        injected = json.loads(json.dumps(exp["profile"]))
        injected["name"] = "Phase 7 Injected"
        injected["id"] = ""
        injected["streaming"]["stream"]["stream_key"] = "injected-key"
        for d in injected["streaming"]["stream"].get("destinations", []):
            d["stream_key"] = "injected-dest-key"
        imported = client.ok("import_profile", {"profile": injected})
        iid = imported["imported_id"]
        check(imported["key_ignored"] is True and imported["profile"]["name"] == "Phase 7 Injected",
              "valid profile imports and reports keys ignored")
        got_inj = client.ok("get_profile", {"id": iid})
        inj_text = json.dumps(got_inj)
        check("injected-key" not in inj_text and "injected-dest-key" not in inj_text,
              "injected stream keys are stripped during import")
        client.error("import_profile", {"profile": injected}, code="conflict")
        replaced = client.ok("import_profile", {"profile": injected, "confirm": True, "overwrite": True})
        check(replaced["replaced"] is True, "import with overwrite replaces an existing profile")

        # Legacy AppSettings-shaped imports use the same path allowlist and URL
        # stripping as unified profile imports.
        legacy_bad = json.loads(json.dumps(exp["settings"]))
        legacy_bad["recordings_dir"] = "/etc/nebula-legacy"
        client.error("import_profile", {"profile": legacy_bad, "name": "Legacy Evil", "confirm": True},
                     code="invalid_argument")
        check(not any(p["name"] == "Legacy Evil" for p in client.ok("list_profiles")["profiles"]),
              "unsafe legacy profile import is rejected")
        legacy_good = json.loads(json.dumps(exp["settings"]))
        legacy_good["recordings_dir"] = "/run/media/polar/nebula-test-videos"
        legacy_good["stream"]["server_url"] = f"rtmp://example.invalid/live/{url_secret}"
        legacy_ok = client.ok("import_profile", {"profile": legacy_good, "name": "Legacy Safe Media", "confirm": True})
        check(url_secret not in json.dumps(client.ok("get_profile", {"id": legacy_ok["imported_id"]})),
              "legacy profile import strips stream URLs and keys")
        client.ok("delete_profile", {"id": legacy_ok["imported_id"], "confirm": True})

        # CRUD, categories, duplicate, rename, default, last used.
        created = client.ok("create_profile", {"name": "Phase 7 Recording", "type": "recording",
                                               "category": "Tests", "note": "phase7 recording profile"})
        pid = created["profile"]["id"]
        check(created["profile"]["type"] == "recording" and created["profile"]["builtin"] is False,
              "user recording profile is created")
        check(created["profile"]["recording"]["video"]["width"] == 1280, "created profile captures current settings")
        client.error("create_profile", {"name": "Phase 7 Recording"}, code="conflict")
        client.error("update_profile", {"id": "gaming-4k", "category": "x"}, code="conflict")
        upd = client.ok("update_profile", {"id": pid, "new_name": "Phase 7 Renamed", "category": "Updated",
                                           "note": "renamed profile"})
        check(upd["profile"]["name"] == "Phase 7 Renamed" and upd["profile"]["category"] == "Updated",
              "profile rename/category/note update works")
        client.ok("set_video_settings", {"profile": "recording", "width": 1600, "height": 900, "fps": 30})
        client.ok("update_profile", {"id": pid, "from_current": True})
        updated = client.ok("get_profile", {"id": pid})
        check(updated["recording"]["video"]["width"] == 1600 and updated["recording"]["video"]["height"] == 900,
              "update from current settings recaptures recording video")
        client.ok("set_video_settings", {"profile": "recording", "width": 1280, "height": 720, "fps": 30})
        client.ok("update_profile", {"id": pid, "from_current": True})

        # A combined profile without a vr block must not enable VR.
        combined = client.ok("import_profile", {"profile": {"name": "Phase 7 Combined No VR",
                                                           "type": "combined"}, "confirm": True})
        cprof = client.ok("get_profile", {"id": combined["imported_id"]})
        check(cprof.get("has_vr") is False and "vr" not in cprof,
              "combined profile without a vr block does not enable VR")
        client.ok("delete_profile", {"id": combined["imported_id"], "confirm": True})

        # Updating a VR profile from current settings must refresh both the VR video
        # and the mirror recording video used on activation.
        client.ok("set_vr_settings", {"enabled": False, "width": 1280, "height": 720, "fps": 60, "codec": "h264"})
        vrp = client.ok("create_profile", {"name": "Phase 7 VR Update", "type": "vr"})["profile"]["id"]
        client.ok("set_vr_settings", {"enabled": False, "width": 1920, "height": 1080, "fps": 90, "codec": "h264"})
        client.ok("update_profile", {"id": vrp, "from_current": True})
        vinfo = client.ok("get_profile", {"id": vrp})
        vrec = vinfo["profile_json"]["recording"]["video"]
        check(vrec["width"] == 1920 and vrec["height"] == 1080 and vrec["fps"] == 90,
              "update from current refreshes VR profile mirror recording video")
        client.ok("delete_profile", {"id": vrp, "confirm": True})
        client.ok("set_vr_settings", {"enabled": False, "width": 2560, "height": 1440, "fps": 120,
                                      "codec": "h264"})

        dup = client.ok("duplicate_profile", {"id": pid, "new_name": "Phase 7 Copy"})
        did = dup["profile"]["id"]
        check(dup["profile"]["builtin"] is False and dup["profile"]["name"] == "Phase 7 Copy",
              "profile duplication creates a user profile")
        client.ok("set_default_profile", {"profile": "phase-7-copy"})
        check(client.ok("list_profiles")["default_profile_id"] == did, "default profile is saved")
        cats = client.ok("list_profiles")["categories"]
        check("Tests" in cats and "Updated" in cats, "profile categories are listed")
        client.ok("activate_profile", {"id": "small-file"})
        l2 = {p["id"]: p for p in client.ok("list_profiles")["profiles"]}
        check(l2["small-file"]["last_used_at"], "activated profile records last used date")
        check(l2["small-file"]["recording"]["video"]["height"] == 1080
              and l2["small-file"]["recording"]["video"]["fps"] == 30,
              "activating Small File Recording applies its video settings")
        client.ok("activate_profile", {"id": did})
        client.ok("delete_profile", {"id": did})
        check(not any(p["id"] == did for p in client.ok("list_profiles")["profiles"]), "user profile is deleted")
        check(not any(p["id"] == did for p in client.ok("list_profiles")["profiles"])
              and all(p["id"] != "small-file" for p in []), "deleted profile is gone")
        client.error("delete_profile", {"id": "small-file"}, code="conflict")
        client.ok("set_default_profile", {"profile": "gaming-4k"})

        # Activating the streaming profile keeps live destination credentials.
        client.ok("activate_profile", {"id": spid})
        sst = client.ok("get_stream_status")
        check(sst["key_configured"] is True and sst["destination_id"] == dest["id"],
              "streaming profile activation keeps the live key and destination reference")
        client.ok("activate_profile", {"id": "small-file"})
        check(client.ok("get_stream_status")["key_configured"] is True,
              "switching away from a streaming profile does not erase stream credentials")

        # ------------------------------------- active output protection / deferral
        client.ok("activate_profile", {"id": pid})
        cur = client.ok("get_video_settings", {"profile": "recording"})["recording"]
        check(cur["width"] == 1280 and cur["height"] == 720 and cur["fps"] == 30,
              "recording profile applies its saved 720p30 configuration")
        client.ok("start_recording")
        wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                   what="manual recording to start")
        client.ok("activate_profile", {"id": pid})
        check(client.ok("get_recording_status").get("active"), "re-applying the active profile does not interrupt recording")
        err = client.error("activate_profile", {"id": "gaming-4k"}, code="conflict")
        check("Stop recording" in err.get("message", "") and "recording" in err.get("message", "").lower(),
              "incompatible profile switch while recording explains what to stop")
        check(client.ok("get_recording_status").get("active"), "rejected profile switch keeps recording running")
        client.ok("activate_profile", {"id": "streaming"})
        check(client.ok("get_recording_status").get("active"),
              "streaming-only profile switches safely while recording")
        check(client.ok("get_video_settings", {"profile": "streaming"})["streaming"]["fps"] == 60,
              "streaming-only profile applied its streaming settings during recording")

        # Defer an automatic game switch while recording; apply after stop.
        client.ok("activate_profile", {"id": pid})
        client.ok("assign_profile_to_application", {"profile": "gaming-4k", "application": "Roblox",
                                                    "match_type": "name", "pattern": "Roblox"})
        write_state(game_state, [roblox(101)])
        detected = client.ok("list_detected_games")
        check(detected["active_game"] == "Roblox", "running test game is detected")
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "automatic game switch is deferred while recording is active")
        check(client.ok("get_recording_status").get("active"), "deferred automatic switch does not interrupt recording")
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="manual recording to stop")
        wait_until(lambda: client.ok("get_active_profile").get("active_profile_id") == "gaming-4k",
                   timeout=10, interval=0.25, what="pending game profile to apply after stop")
        check(True, "deferred game profile applies after recording stops")
        write_state(game_state, [])
        client.ok("list_detected_games")
        wait_until(lambda: client.ok("get_active_profile").get("active_profile_id") == pid,
                   timeout=10, what="previous profile restore after game closes")
        check(True, "previous profile is restored when the game closes")

        # A deferred switch is cancelled when the game closes before output stops.
        client.ok("activate_profile", {"id": pid})
        client.ok("start_recording")
        wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                   what="manual recording for game-close cancellation")
        write_state(game_state, [roblox(301)])
        client.ok("list_detected_games")
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "game switch is deferred while recording")
        write_state(game_state, [])
        client.ok("list_detected_games")
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="recording to stop after game closed")
        wait_until(lambda: not client.ok("get_app_status").get("busy"), timeout=20,
                   what="recorder to finalize after game-close cancellation")
        time.sleep(1.3)
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "closing the game cancels a deferred switch and keeps the current profile")

        # A deferred switch is cancelled when automatic switching is disabled.
        client.ok("start_recording")
        wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                   what="manual recording for disable cancellation")
        write_state(game_state, [roblox(302)])
        client.ok("list_detected_games")
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "game switch is deferred while recording again")
        client.ok("set_auto_profile_switching", {"enabled": False})
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="recording to stop after disabling switching")
        wait_until(lambda: not client.ok("get_app_status").get("busy"), timeout=20,
                   what="recorder to finalize after disable cancellation")
        time.sleep(1.3)
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "disabling automatic switching cancels a deferred switch")
        write_state(game_state, [])
        client.ok("set_auto_profile_switching", {"enabled": True})
        client.ok("list_detected_games")

        # Manual override, multiple instances, auto-switch off/on.
        client.ok("activate_profile", {"id": pid})
        write_state(game_state, [roblox(201), roblox(202)])
        client.ok("list_detected_games")
        check(client.ok("get_active_profile")["active_profile_id"] == "gaming-4k",
              "assigned profile activates when the game launches")
        check(client.ok("get_app_status")["recording"] is False,
              "automatic switching does not start recording unless explicitly enabled")
        games = client.ok("list_detected_games")["games"]
        check(len([g for g in games if g.get("name") == "Roblox"]) >= 1, "detected games are listed")
        apps = client.ok("list_running_applications")["applications"]
        check(len([a for a in apps if a.get("name") == "Roblox"]) == 2, "multiple game instances are detected")
        write_state(game_state, [roblox(201)])
        client.ok("list_detected_games")
        check(client.ok("get_active_profile")["active_profile_id"] == "gaming-4k",
              "closing one of several game instances keeps the assigned profile")
        client.ok("activate_profile", {"id": spid})
        check(client.ok("get_active_profile")["active_profile_id"] == spid,
              "manual override switches away from the game profile")
        client.ok("list_detected_games")
        check(client.ok("get_active_profile")["active_profile_id"] == spid,
              "manual override persists while the game is still running")
        write_state(game_state, [])
        client.ok("list_detected_games")
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "closing the game after manual override restores the previous profile")

        # Disable automatic switching: no switches and restore previous selection.
        client.ok("activate_profile", {"id": pid})
        write_state(game_state, [roblox(301)])
        client.ok("list_detected_games")
        check(client.ok("get_active_profile")["active_profile_id"] == "gaming-4k",
              "game profile activates before disabling auto switching")
        off = client.ok("set_auto_profile_switching", {"enabled": False})
        check(off["enabled"] is False, "automatic switching can be disabled")
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "disabling automatic switching restores the previous profile")
        write_state(game_state, [roblox(302)])
        client.ok("list_detected_games")
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "no automatic switch happens while disabled")
        client.error("set_auto_profile_switching", {"enabled": "yes"}, code="invalid_argument")
        on = client.ok("set_auto_profile_switching", {"enabled": True})
        check(on["enabled"] is True and client.ok("get_active_profile")["active_profile_id"] == "gaming-4k",
              "re-enabling automatic switching matches the running game")

        # Auto-start recording only when the assignment enables it; stop on close.
        write_state(game_state, [])
        client.ok("list_detected_games")
        client.ok("activate_profile", {"id": pid})
        client.ok("assign_profile_to_application", {"profile": "gaming-4k", "application": "Roblox",
                                                    "auto_start_recording": False, "auto_start_streaming": False})
        ass = client.ok("assign_profile_to_application", {"profile": "phase 7 renamed", "application": "Roblox",
                                                          "auto_start_recording": True, "auto_start_streaming": False})
        check(ass["game_profile"]["auto_start_recording"] is True
              and ass["game_profile"]["auto_start_streaming"] is False,
              "auto-start flags are stored per assignment")
        check(client.ok("get_game_profile", {"application": "Roblox"})["profile"]["id"] == pid,
              "get_game_profile returns the assigned profile")
        client.ok("set_game_profile", {"application": "Roblox", "profile": "gaming-4k"})
        check(client.ok("get_game_profile", {"application": "Roblox"})["profile"]["id"] == "gaming-4k",
              "set_game_profile updates an assignment")
        client.ok("assign_profile_to_application", {"profile": "phase 7 renamed", "application": "Roblox",
                                                    "auto_start_recording": True})
        write_state(game_state, [roblox(401)])
        client.ok("list_detected_games")
        wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                   what="auto-started recording")
        check(client.ok("get_active_profile")["active_profile_id"] == pid,
              "auto-start assignment uses its profile without unnecessary changes")
        check(client.ok("get_recording_status").get("active"), "explicitly enabled auto-start begins recording")
        time.sleep(1.2)
        write_state(game_state, [])
        client.ok("list_detected_games")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="auto-started recording to stop when game closes")
        wait_until(lambda: not client.ok("get_app_status").get("busy"), timeout=20,
                   what="recorder to finalize after auto-stop")
        lib = wait_until(lambda: client.ok("list_recordings", {"limit": 20})
                         if client.ok("list_recordings", {"limit": 20})["count"] else None,
                         timeout=20, what="auto-started recording in library")
        check(lib["count"] >= 1, "auto-started recording was finalised and preserved")
        finish_path = lib["items"][0]["path"]
        info = client.ok("get_recording_info", {"path": finish_path})
        check(info["valid"] and info.get("duration_seconds", 0) > 0.3 and os.path.getsize(finish_path) > 0,
              "auto-started recording is a valid media file")

        # ------------------------------------------------ optimization settings
        opt = client.ok("get_optimization_settings")
        check(opt["automatic"] is False, "automatic optimization is off by default")
        check("game graphics settings" in " ".join(opt["never_changes"]).lower(), "safe scope excludes game settings")
        opt2 = client.ok("set_optimization_settings", {"automatic": True, "allow_bitrate_reduction": True,
                                                       "allow_fps_reduction": False, "cooldown_seconds": 45})
        check(opt2["automatic"] is True and opt2["cooldown_seconds"] == 45, "optimization settings update")
        client.error("set_optimization_settings", {"cooldown_seconds": 2}, code="invalid_argument")
        client.error("set_optimization_settings", {"automatic": "yes"}, code="invalid_argument")
        opt3 = client.ok("set_optimization_settings", {"automatic": False})
        check(opt3["automatic"] is False, "automatic optimization can be disabled again")

        # --------------------------------------------------------- benchmarks
        base = {"seconds": 1.0, "width": 640, "height": 360, "fps": 30, "codec": "h264",
                "encoder": "auto", "bitrate_mode": "cbr", "bitrate_kbps": 2000}
        enc = client.ok("run_encoder_benchmark", dict(base, label="Encoder 360p30"))
        check(enc["ok"] is True and enc["average_fps"] > 30 and enc["encoder"] and enc["file_size_bytes"] > 0,
              "real encoder benchmark produces frames and reports the encoder")
        capb = client.ok("run_capture_benchmark", dict(base, label="Capture 360p30"))
        check(capb["ok"] is True and capb["average_fps"] > 10 and capb["duration_seconds"] >= 0.5,
              "real capture benchmark measures test-pattern FPS")
        outb = client.ok("run_output_benchmark", dict(base, label="Output 360p30"))
        check(outb["ok"] is True and outb["average_fps"] > 10 and outb["file_size_bytes"] > 0
              and outb["recording_kbps"] > 0, "real recording output benchmark measures encode/mux/disk path")
        for b in (enc, capb, outb):
            for key in ("config_summary", "encoder", "average_fps", "minimum_fps", "dropped_frames",
                        "encoder_lag_frames", "cpu_percent", "gpu_percent", "gpu_memory_used_mb",
                        "recording_kbps", "file_size_bytes", "duration_seconds", "errors", "disclaimer"):
                check(key in b, f"benchmark report includes {key}")
            check("not" in b["disclaimer"].lower() or "differently" in b["disclaimer"].lower(),
                  "benchmark report warns that real-game performance is not guaranteed")
        client.error("run_simultaneous_benchmark", {"seconds": 0.5, "stream_url": "rtmp://example.com/live"},
                     code="invalid_argument")
        client.error("run_simultaneous_benchmark", {"seconds": 0.5, "stream_url": ""},
                     code="invalid_argument")
        client.error("run_simultaneous_benchmark", {"seconds": 0.5, "stream_url": "http://127.0.0.1/live"},
                     code="invalid_argument")
        check(client.ok("get_benchmark_results")["count"] >= 3,
              "rejected public/remote simultaneous benchmarks are not run or stored")
        key = "phase7-local-bench-key"
        port = free_port()
        lout = os.path.join(root, "simultaneous.flv")
        listener = RtmpListener(port, lout, key)
        listener.start()
        sim = client.ok("run_simultaneous_benchmark", {
            "seconds": 1.5, "width": 640, "height": 360, "fps": 30, "codec": "h264",
            "encoder": "auto", "bitrate_mode": "cbr", "bitrate_kbps": 2000,
            "stream_url": f"rtmp://127.0.0.1:{port}/live", "stream_key": key,
            "stream_width": 640, "stream_height": 360, "stream_fps": 30,
            "stream_bitrate_kbps": 1500, "label": "Simultaneous local 360p30"}, timeout=60)
        check(sim["ok"] is True and sim["average_fps"] > 5,
              "simultaneous benchmark records and streams to a localhost RTMP endpoint")
        rc, serr = listener.wait_done(timeout=10)
        listener = None
        check(os.path.exists(lout) and os.path.getsize(lout) > 1000,
              "simultaneous benchmark sent FLV data to the local RTMP listener")
        check(client.ok("get_benchmark_results")["count"] >= 4, "benchmark reports are stored")
        results = client.ok("get_benchmark_results")
        comp = results["comparison"]
        check(comp.get("available") is True and "delta" in comp and "summary" in comp,
              "benchmark comparison reports differences between latest runs")
        check("controlled test pattern" in results["disclaimer"],
              "benchmark results state the controlled test source limitation")
        check(client.ok("get_application_diagnostics")["application"] is not None,
              "application diagnostics work")
        comps = client.ok("get_component_status")
        for key in ("capture", "encoder", "audio", "recording", "streaming", "vr", "overlay", "monitor", "mcp"):
            check(key in comps, f"component status includes {key}")
        deps = client.ok("get_dependency_status")
        check("dependencies" in deps or "tools" in deps or "ffmpeg" in json.dumps(deps).lower(),
              "dependency status is reported")
        runtime_info = client.ok("get_runtime_information")
        check(runtime_info.get("pid", 0) > 0 and runtime_info.get("qt_version") and "hostname" in runtime_info,
              "runtime information includes process, Qt version and host")
        errs = client.ok("get_recent_errors", {"limit": 10})
        check("entries" in errs, "recent errors are structured")

        # ------------------------------------------------------ overlay settings
        ov = client.ok("set_overlay_settings", {"overlay_scale": 110, "show_performance": False,
                                                "show_profile_selector": False, "show_quick_actions": True,
                                                "show_screenshot": True})
        ovs = client.ok("get_overlay_settings")
        check(ovs.get("overlay_scale") == 110 and ovs.get("show_performance") is False
              and ovs.get("show_profile_selector") is False,
              "overlay element visibility and scale are saved")
        client.error("set_overlay_settings", {"overlay_scale": 300})
        client.ok("reset_settings_section", {"section": "overlay"})
        ovs = client.ok("get_overlay_settings")
        check(ovs.get("overlay_scale") == 100 and ovs.get("show_performance") is True,
              "reset individual settings restores overlay defaults")
        client.error("reset_settings_section", {"section": "not-a-section"}, code="invalid_argument")

        # --------------------------------------------------------- MCP resources
        for uri in ("profiles://list", "profiles://active", "profiles://assignments",
                    "performance://status", "performance://capabilities",
                    "performance://recommendations", "performance://benchmarks",
                    "diagnostics://status", "diagnostics://errors"):
            res = client.request("resources/read", {"uri": uri})
            check("result" in res and len(res["result"]["contents"][0]["text"]) > 2,
                  f"resource {uri} is readable and synchronized")
        prof_res = json.loads(client.request("resources/read", {"uri": "profiles://list"})
                              ["result"]["contents"][0]["text"])
        check(any(p["id"] == pid for p in prof_res.get("profiles", [])),
              "profiles resource includes the created profile")
        bench_res = json.loads(client.request("resources/read", {"uri": "performance://benchmarks"})
                               ["result"]["contents"][0]["text"])
        check(bench_res.get("count", 0) >= 4, "benchmarks resource reflects stored benchmark results")

        # Reset all settings with confirmation; credentials/destinations stay separate.
        client.error("reset_all_settings", {"confirm": False}, code="confirmation_required")
        reset = client.ok("reset_all_settings", {"confirm": True})
        check(reset["reset"] is True and reset["section"] == "all", "reset all settings works with confirmation")
        after = client.ok("list_profiles")
        check(all(p["builtin"] for p in after["profiles"]), "reset all removes user profiles and assignments")
        check(client.ok("get_stream_status")["key_configured"] is True,
              "reset all keeps stream credentials and destinations separate")
        check(client.ok("get_recording_settings")["video"]["width"] == 1920,
              "reset all restores safe default recording settings")

        # ------------------------------------------- invalid config recovery
        bad_env = dict(env)
        bad_config = os.path.join(root, "badconfig")
        bad_runtime = os.path.join(root, "badruntime")
        bad_env["XDG_CONFIG_HOME"] = bad_config
        bad_env["XDG_RUNTIME_DIR"] = bad_runtime
        os.makedirs(bad_runtime, mode=0o700, exist_ok=True)
        os.makedirs(os.path.join(bad_config, "nebula"), exist_ok=True)
        settings_path = os.path.join(bad_config, "nebula", "settings.json")
        with open(settings_path, "w") as f:
            f.write("{ definitely not valid json")
        recovery_client = Client(binary, ["--permissions", "read-only"], bad_env)
        init_client(recovery_client)
        rec_settings = recovery_client.ok("get_recording_settings")
        check(rec_settings["video"]["width"] == 1920 and rec_settings["video"]["height"] == 1080,
              "invalid settings JSON falls back to safe defaults")
        check(os.path.exists(settings_path + ".invalid"),
              "invalid settings file is backed up as .invalid instead of silently discarded")
        backup = open(settings_path + ".invalid").read()
        check("definitely not valid json" in backup, "invalid configuration backup preserves original content")
        print("ALL PHASE 7 INTEGRATION TESTS PASSED")
    finally:
        if listener:
            listener.kill()
        if client:
            err = client.close()
            if err and "ALL PHASE 7 INTEGRATION TESTS PASSED" not in err and "--keep" in sys.argv:
                print(err[-2000:])
        if recovery_client:
            recovery_client.close()
        if "--keep" in sys.argv:
            print("kept:", root)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    try:
        main()
    except Failure as e:
        print("FAIL", e)
        traceback.print_exc()
        sys.exit(1)
    except Exception as e:
        print("ERROR", e)
        traceback.print_exc()
        sys.exit(2)
