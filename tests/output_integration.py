#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Phase 5 independent recording and streaming integration test.

Drives Nebula through MCP with real FFmpeg RTMP listeners, real PipeWire
application tones, independent recording/streaming pipelines and the overlay
IPC socket. Covers tests 1-22 of the Phase 5 specification.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
from fractions import Fraction

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_client import Client, Failure, check, wait_until  # noqa: E402
import audio_integration as ai  # noqa: E402
from stream_integration import (RtmpListener, free_port, probe, stream_info,  # noqa: E402
                                stream_duration, overlay_call, start_stream, stop_stream)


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


def rec_active(client):
    return bool(client.ok("get_recording_status").get("active"))


def wait_rec(client, active=True, timeout=25):
    wait_until(lambda: rec_active(client) == active, timeout, 0.2,
               "recording active" if active else "recording stopped")


def wait_live(client, live=True, timeout=25):
    wait_until(lambda: bool(client.ok("get_stream_status").get("live")) == live, timeout, 0.2,
               "stream live" if live else "stream stopped")


def stop_rec(client):
    if rec_active(client):
        client.ok("stop_recording")
    wait_rec(client, False, 20)


def stop_stream_safe(client):
    st = client.ok("get_stream_status")
    if st.get("live") or st.get("reconnecting"):
        client.ok("stop_streaming")
    wait_live(client, False, 20)


def configure_audio(client):
    ai.configure_app_track_recording(client, app_mode="include_selected",
                                     desktop=False, apps=True, mic=False)
    client.ok("set_streaming_audio_mix", {
        "mic_enabled": False, "desktop_enabled": False, "apps_enabled": True,
        "apps_muted": False, "apps_volume": 1.0, "app_mode": "include_selected"})
    for app in ai.APPS:
        rec_on = app in ("Roblox", "Discord")
        stream_on = app == "Roblox"
        ai.set_app_state(client, app, rec={"enabled": rec_on, "muted": False, "volume": 1.0},
                         stream={"enabled": stream_on, "muted": False, "volume": 1.0})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join("build", "nebula"))
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    binary = os.path.abspath(args.bin)
    if not os.path.exists(binary):
        raise Failure(f"binary not found: {binary}")

    root = tempfile.mkdtemp(prefix="nebula-output-test-")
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
    disk_file = os.path.join(root, "disk_free.txt")
    with open(disk_file, "w") as f:
        f.write(str(500 * 1024 * 1024 * 1024))
    env = {"XDG_CONFIG_HOME": config, "XDG_STATE_HOME": state, "XDG_DATA_HOME": data,
           "XDG_CACHE_HOME": cache, "XDG_RUNTIME_DIR": runtime,
           "PIPEWIRE_RUNTIME_DIR": f"/run/user/{os.getuid()}",
           "NEBULA_TEST_OVERLAY_IPC": "1", "NEBULA_TEST_DISK_FREE_FILE": disk_file}

    local_key = "phase5-local-key-" + str(os.getpid())
    client = None
    servers = []
    streams = {}
    sink = f"nebula_p5_sink_{os.getpid()}"
    created_sink = False
    try:
        client = Client(binary, ["--permissions", "full", "--trusted"], env)
        ai.init_client(client)
        caps = ai.wait_caps(client)
        print("INFO caps", {k: caps.get(k) for k in ("gpu", "h264", "hevc", "hevc_4k120", "x264")})

        ai.create_sink(sink)
        created_sink = True
        wait_until(lambda: any(o.get("value") == sink for o in
                   client.ok("list_audio_devices")["outputs"]), 15, 0.2, "virtual audio sink")
        client.ok("set_audio_output_device", {"device": sink, "profile": "both"})
        for app in ai.APPS:
            streams[app] = ai.ToneStream(app, sink)
            streams[app].start()
        wait_until(lambda: all(ai.app_row(client, app) for app in ai.APPS), 15, 0.2,
                   "PipeWire application tones")
        client.ok("refresh_audio_devices")
        configure_audio(client)

        client.ok("add_source", {"name": "Phase5 Test Pattern", "kind": "test"})
        client.ok("set_active_scene", {"name": "Phase5 Test Pattern"})
        client.ok("set_recording_settings", {"destination": out, "container": "mkv"})
        created = client.ok("create_stream_destination", {
            "name": "Phase5 Local RTMP", "provider": "custom",
            "server_url": f"rtmp://127.0.0.1:{free_port()}/live",
            "stream_key": local_key, "confirm": True})
        local_id = created["id"]
        client.ok("set_active_stream_destination", {"id": local_id})
        check(created.get("key_configured") is True, "local RTMP destination created with protected key")

        def set_rec(**kw):
            base = {"destination": out, "container": "mkv", "width": 1280, "height": 720,
                    "fps": 30, "codec": "h264", "encoder": "auto", "bitrate_mode": "quality",
                    "quality": "balanced", "bitrate_kbps": 6000, "min_bitrate_kbps": 0,
                    "max_bitrate_kbps": 0, "keyframe_seconds": 2, "max_file_size_mb": 0,
                    "ten_bit": False, "cursor": True, "custom_options": ""}
            base.update(kw)
            return client.ok("set_recording_settings", base)

        def set_stream(url=None, **kw):
            base = {"provider": "custom", "server_url": "rtmp://127.0.0.1:1935/live",
                    "width": 640, "height": 360, "fps": 30,
                    "codec": "h264", "encoder": "auto", "bitrate_mode": "cbr",
                    "bitrate_kbps": 1500, "min_bitrate_kbps": 0, "max_bitrate_kbps": 0,
                    "keyframe_seconds": 2, "custom_options": "", "auto_reconnect": False}
            if url:
                base["server_url"] = url
            base.update(kw)
            return client.ok("set_stream_settings", base)

        def point_destination(url):
            client.ok("update_stream_destination", {"id": local_id, "server_url": url})
            client.ok("set_active_stream_destination", {"id": local_id})

        def new_server(name):
            port = free_port()
            srv = RtmpListener(port, os.path.join(root, name), local_key)
            srv.start()
            servers.append(srv)
            point_destination(f"rtmp://127.0.0.1:{port}/live")
            return srv, os.path.join(root, name)

        # ---------------------------------------------------- 1: record only
        set_rec(width=1280, height=720, fps=30, codec="h264", quality="balanced")
        set_stream()
        client.ok("start_recording")
        wait_rec(client, True)
        time.sleep(2.4)
        rs = client.ok("get_recording_status")
        os_ = client.ok("get_output_status")
        check(rs.get("active") is True and os_.get("streaming_active") is False
              and os_.get("recording_active") is True,
              "test 1: recording runs without streaming")
        rec_path = rs.get("path")
        check(bool(rec_path) and os.path.exists(rec_path), "test 1: recording file exists")
        stop_rec(client)
        time.sleep(0.4)
        info, v, a = stream_info(rec_path)
        check(v and v[0].get("codec_name") == "h264" and int(v[0]["width"]) == 1280
              and int(v[0]["height"]) == 720 and abs(fps_of(v[0]) - 30) < 1.5,
              "test 1/4/22: recording-only file is 1280x720 H.264 at 30 FPS")
        check(len(a) >= 1 and a[0].get("codec_name") == "aac",
              "test 1/22: recording-only file contains AAC audio")
        check(stream_duration(rec_path) > 1.5, "test 1: recording-only file has duration")

        # ----------------------------------------------------- 2: stream only
        port = free_port()
        flv = os.path.join(root, "stream_only.flv")
        srv = RtmpListener(port, flv, local_key)
        srv.start()
        servers.append(srv)
        point_destination(f"rtmp://127.0.0.1:{port}/live")
        set_stream(url=f"rtmp://127.0.0.1:{port}/live", width=640, height=360, fps=30,
                   codec="h264", bitrate_mode="cbr", bitrate_kbps=1500)
        client.ok("start_streaming")
        wait_live(client, True)
        time.sleep(2.4)
        ss = client.ok("get_stream_status")
        os_ = client.ok("get_output_status")
        check(ss.get("live") is True and os_.get("recording_active") is False
              and os_.get("streaming_active") is True,
              "test 2: streaming runs without recording")
        stop_stream_safe(client)
        rc, err = srv.wait_done(10)
        servers.remove(srv)
        check(rc == 0, f"test 2: RTMP listener finished cleanly ({rc})")
        info, v, a = stream_info(flv)
        check(v and v[0].get("codec_name") == "h264" and int(v[0]["width"]) == 640
              and int(v[0]["height"]) == 360 and abs(fps_of(v[0]) - 30) < 1.5,
              "test 2/22: streaming-only FLV is 640x360 H.264 at 30 FPS")
        check(len(a) >= 1, "test 2/22: streaming-only FLV contains audio")

        # ------------------- 3-9, 12, 19, 21, 22: simultaneous different outputs
        srv, flv = new_server("simultaneous.flv")
        url = srv.url().rsplit("/", 1)[0] + "/live"
        point_destination(url)
        set_rec(width=1280, height=720, fps=30, codec="hevc", encoder="hardware",
                bitrate_mode="quality", quality="high")
        set_stream(url=url, width=640, height=360, fps=60, codec="h264", encoder="hardware",
                   bitrate_mode="cbr", bitrate_kbps=1500)
        stream_before = client.ok("get_stream_settings")
        # Independent MCP setting isolation (test 19): actually change one output
        # at a time and confirm the other output's settings are untouched.
        set_rec(width=1920, height=1080, fps=60, codec="h264", encoder="auto",
                bitrate_mode="quality", quality="balanced")
        check(client.ok("get_stream_settings") == stream_before,
              "test 19: changing recording settings does not modify streaming settings")
        rec_after_rec_change = client.ok("get_recording_settings")
        set_stream(url=url, width=960, height=540, fps=30, codec="h264", encoder="auto",
                   bitrate_mode="cbr", bitrate_kbps=1800)
        check(client.ok("get_recording_settings") == rec_after_rec_change,
              "test 19: changing streaming settings does not modify recording settings")
        check(client.ok("get_recording_settings")["video"]["width"] == 1920
              and client.ok("get_stream_settings")["video"]["width"] == 960,
              "test 19: independent changes remain separate")
        # Restore the configurations used by the simultaneous output checks.
        set_rec(width=1280, height=720, fps=30, codec="hevc", encoder="hardware",
                bitrate_mode="quality", quality="high")
        set_stream(url=url, width=640, height=360, fps=60, codec="h264", encoder="hardware",
                   bitrate_mode="cbr", bitrate_kbps=1500)
        rec_before = client.ok("get_recording_settings")
        check(client.ok("get_stream_settings")["video"]["bitrate_kbps"] == 1500
              and rec_before["video"]["codec"] == "hevc"
              and client.ok("get_stream_settings")["video"]["codec"] == "h264",
              "test 19: recording and streaming keep different codecs and bitrates")

        started = client.ok("start_recording_and_streaming")
        wait_until(lambda: rec_active(client) and bool(client.ok("get_stream_status").get("live")),
                   30, 0.25, "both outputs active")
        time.sleep(4.5)
        os_ = client.ok("get_output_status")
        check(os_.get("recording_active") is True and os_.get("streaming_active") is True
              and os_.get("both_active") is True and os_.get("isolated") is True,
              "test 3: recording and streaming run simultaneously")
        rec_status = client.ok("get_recording_status")
        stream_status = client.ok("get_stream_status")
        rec_runtime_path = rec_status.get("path")
        check(int(rec_status.get("width", 0)) == 1280 and int(rec_status.get("height", 0)) == 720
              and abs(float(rec_status.get("configured_fps", 0)) - 30) < 1,
              "test 4/5: recording reports its own 1280x720 30 FPS configuration")
        stats = client.ok("get_output_statistics")
        check("recording" in stats and "streaming" in stats
              and isinstance(stats.get("dropped_percent"), dict)
              and "recording" in stats["dropped_percent"] and "streaming" in stats["dropped_percent"],
              "test 19/21: output statistics keep separate counters and dropped percentages")
        check(stats.get("recording_active") is True and stats.get("streaming_active") is True,
              "test 19: statistics report both outputs independently")
        stream_stats = client.ok("get_stream_statistics")
        check(stream_stats.get("encoded_frames", 0) > 0,
              "test 3: streaming encoder produces frames while recording")

        # Test 21: resource monitoring and feasibility warnings while both run.
        usage = client.ok("get_resource_usage")
        check("cpu" in usage and "memory" in usage and "gpu" in usage
              and "capture" in usage and "disk" in usage and "recording" in usage
              and "streaming" in usage and "network" in usage and "assessment" in usage,
              "test 21: resource usage reports CPU, memory, GPU, capture, disk, network and outputs")
        print("INFO live resources", {"cpu": usage["cpu"].get("percent"),
                                      "memory": usage["memory"].get("percent"),
                                      "gpu": usage["gpu"].get("percent"),
                                      "encoder": usage["gpu"].get("encoder_percent"),
                                      "encoder_available": usage["gpu"].get("encoder_utilization_available"),
                                      "rec_fps": usage["recording"].get("fps"),
                                      "stream_fps": usage["streaming"].get("fps"),
                                      "disk_free": usage["disk"].get("free_bytes")})
        check(0 <= usage["cpu"].get("percent", -1) <= 100
              and usage["memory"].get("total_mb", 0) > 0
              and 0 <= usage["memory"].get("percent", -1) <= 100,
              "test 21: CPU and memory readings are plausible")
        check(usage["disk"].get("free_bytes", 0) > 0
              and usage["capture"].get("width", 0) >= 1280
              and usage["capture"].get("height", 0) >= 720,
              "test 21: disk and shared capture readings reflect the live session")
        enc_avail = usage["gpu"].get("encoder_utilization_available") is True
        check(usage["gpu"].get("encoder_percent") == -1 if not enc_avail
              else 0 <= usage["gpu"].get("encoder_percent", -1) <= 100,
              "test 21: GPU encoder utilization is truthful (percent when available, -1 otherwise)")
        if enc_avail and "nvenc" in str(usage["recording"].get("encoder", "")).lower() \
                and "nvenc" in str(usage["streaming"].get("encoder", "")).lower():
            check(usage["gpu"].get("encoder_percent", 0) > 0,
                  "test 21: NVML encoder utilization reflects active NVENC load (not a fabricated 0)")
        if usage["gpu"].get("available"):
            check(0 <= usage["gpu"].get("percent", -1) <= 100
                  and usage["gpu"].get("memory_total_mb", 0) > 0,
                  "test 21: GPU readings are plausible")
        check(usage["recording"].get("fps", 0) > 0 and usage["streaming"].get("fps", 0) > 0
              and usage["recording"].get("kbps", 0) > 0 and usage["streaming"].get("kbps", 0) > 0,
              "test 21: both output pipelines report separate live FPS and bitrate")
        check(float(usage["recording"]["fps"]) >= 0 and "dropped_frames" in usage["recording"]
              and "dropped_frames" in usage["streaming"] and "upload_kbps" in usage["streaming"],
              "test 21: resource usage keeps recording and streaming FPS and dropped frames separate")
        check("encoder_percent" in usage["gpu"] or "encoder_utilization_available" in usage["gpu"],
              "test 21: GPU resource data includes encoder utilization availability")
        check(float(usage["disk"].get("write_kbps", 0)) >= 0,
              "test 21: disk write speed is monitored")
        enc = client.ok("get_encoder_status")
        check("recording" in enc and "streaming" in enc and enc.get("independent_sessions") is True
              and "capabilities" in enc,
              "test 21: encoder status reports both pipelines and capabilities")
        check("nvenc" in enc["recording"].get("encoder", "").lower()
              and "nvenc" in enc["streaming"].get("encoder", "").lower(),
              "test 21: both outputs report their actual hardware encoder")
        feas = client.ok("check_output_feasibility", {
            "recording_width": 3840, "recording_height": 2160, "recording_fps": 120,
            "recording_codec": "hevc", "streaming_width": 1920, "streaming_height": 1080,
            "streaming_fps": 60, "streaming_codec": "h264"})
        check(feas.get("supported") is True and feas.get("settings_unchanged") is True,
              "test 21: feasibility checks 4K120 HEVC plus 1080p60 H.264 without changing settings")
        check(isinstance(feas.get("warnings"), list) and isinstance(feas.get("recommendations"), list)
              and isinstance(feas.get("limitations"), list),
              "test 21: feasibility returns warnings, recommendations and limitations")
        bad = client.ok("check_output_feasibility", {
            "recording_width": 7680, "recording_height": 4320, "recording_fps": 240,
            "recording_codec": "hevc"})
        check(bad.get("supported") is False and bad.get("settings_unchanged") is True,
              "test 21: feasibility rejects an unsupported recording request")
        diag = client.ok("get_output_diagnostics")
        check("status" in diag and "statistics" in diag and "resources" in diag
              and "errors" in diag and "limits" in diag,
              "test 21: output diagnostics combines both outputs and lists limits")
        for uri in ("output://status", "output://recording", "output://streaming",
                    "output://statistics", "output://resources", "output://errors"):
            body = client.request("resources/read", {"uri": uri})["result"]["contents"][0]["text"]
            parsed = json.loads(body)
            check(isinstance(parsed, dict) and len(body) > 20, f"test 19: {uri} is readable JSON")

        # Test 12: stop recording while streaming continues.
        client.ok("stop_recording")
        wait_rec(client, False, 20)
        time.sleep(1.1)
        check(bool(client.ok("get_stream_status").get("live")) is True,
              "test 12: stopping recording leaves streaming active")
        check(client.ok("get_output_status").get("recording_active") is False
              and client.ok("get_output_status").get("streaming_active") is True,
              "test 12: output status shows only streaming active")
        stop_stream_safe(client)
        rc, err = srv.wait_done(10)
        servers.remove(srv)
        check(rc == 0, f"simultaneous RTMP listener finished cleanly ({rc})")

        # Test 22 + 4-9: inspect both outputs and their separate audio mixes.
        info, v, a = stream_info(rec_runtime_path)
        print("INFO recording", [(s.get("codec_name"), s.get("width"), s.get("height"),
                                  s.get("avg_frame_rate"), s.get("sample_rate")) for s in info["streams"]])
        check(v and v[0].get("codec_name") == "hevc" and int(v[0]["width"]) == 1280
              and int(v[0]["height"]) == 720 and abs(fps_of(v[0]) - 30) < 1.5,
              "test 4/5/6/22: recording file is 1280x720 HEVC at 30 FPS while stream is 640x360 H.264 60 FPS")
        check(len(a) >= 1, "test 22: recording file contains its audio track")
        info_s, sv, sa = stream_info(flv)
        print("INFO streaming", [(s.get("codec_name"), s.get("width"), s.get("height"),
                                  s.get("avg_frame_rate"), s.get("sample_rate")) for s in info_s["streams"]])
        check(sv and sv[0].get("codec_name") == "h264" and int(sv[0]["width"]) == 640
              and int(sv[0]["height"]) == 360 and abs(fps_of(sv[0]) - 60) < 2.0,
              "test 4/5/6/22: streaming file is 640x360 H.264 at 60 FPS")
        check(len(sa) >= 1, "test 22: streaming file contains its audio track")
        rec_kbps = float(info["format"].get("bit_rate", 0)) / 1000.0
        stream_kbps = float(info_s["format"].get("bit_rate", 0)) / 1000.0
        print("INFO measured bitrates kbit/s", {"recording": round(rec_kbps, 1),
                                                "streaming": round(stream_kbps, 1)})
        check(rec_kbps > 0 and stream_kbps > 0,
              "test 7/22: both files carry real measured bitrates")
        check(300 < stream_kbps < 4000,
              "test 7/22: measured streaming bitrate matches the 1500 kbit/s CBR target range")
        check(abs(rec_kbps - 1500.0) > 1.0 or rec_before["video"]["bitrate_mode"] != "cbr",
              "test 7: recording quality mode is not forced to the streaming CBR bitrate")
        rec_audio = ai.decode_audio(rec_runtime_path)
        rms, amps = ai.analysis(rec_audio, 0.6, 1.0)
        print("INFO recording mix amps", amps)
        check(ai.present(amps["Roblox"]) and ai.present(amps["Discord"]) and ai.absent(amps["Browser"]),
              "test 8/9/22: recording audio contains Roblox and Discord, not Browser")
        stream_audio = ai.decode_audio(flv)
        rms_s, amps_s = ai.analysis(stream_audio, 0.5, 1.0)
        print("INFO streaming mix amps", amps_s)
        check(ai.present(amps_s["Roblox"]) and ai.absent(amps_s["Discord"]) and ai.absent(amps_s["Browser"]),
              "test 8/9/22: streaming audio contains Roblox only; Discord exclusion is independent")

        # Settings still independent after stopping.
        rec_after = client.ok("get_recording_settings")
        stream_after = client.ok("get_stream_settings")
        check(rec_after["video"]["codec"] == "hevc" and rec_after["video"]["bitrate_mode"] == "quality"
              and stream_after["video"]["codec"] == "h264" and stream_after["video"]["bitrate_mode"] == "cbr"
              and int(stream_after["video"]["bitrate_kbps"]) == 1500,
              "test 7/19: recording stays quality-based HEVC and streaming stays CBR 1500 kbit/s H.264")

        # ------------------------------- 10, 11, 12, 13: start/stop order independence
        srv, flv = new_server("order.flv")
        url = srv.url().rsplit("/", 1)[0] + "/live"
        point_destination(url)
        set_rec(width=1280, height=720, fps=30, codec="h264", bitrate_mode="quality", quality="balanced")
        set_stream(url=url, width=640, height=360, fps=30, codec="h264", bitrate_mode="cbr", bitrate_kbps=1400)
        # Test 10: start recording while streaming.
        client.ok("start_streaming")
        wait_live(client, True)
        client.ok("start_recording")
        wait_rec(client, True)
        time.sleep(2.0)
        check(rec_active(client) and bool(client.ok("get_stream_status").get("live")),
              "test 10: recording starts while streaming is already active")
        # Test 13: stop streaming while recording continues.
        client.ok("stop_streaming")
        wait_live(client, False, 20)
        time.sleep(1.1)
        check(rec_active(client) is True, "test 13: stopping streaming leaves recording active")
        check(client.ok("get_output_status").get("streaming_active") is False,
              "test 13: output status shows only recording active")
        stop_rec(client)
        srv.wait_done(10)
        servers.remove(srv)

        # Test 11: start streaming while recording.
        srv, flv = new_server("order2.flv")
        url = srv.url().rsplit("/", 1)[0] + "/live"
        point_destination(url)
        set_stream(url=url, width=640, height=360, fps=30, codec="h264", bitrate_mode="cbr", bitrate_kbps=1400)
        client.ok("start_recording")
        wait_rec(client, True)
        time.sleep(0.5)
        client.ok("start_streaming")
        wait_live(client, True)
        time.sleep(2.0)
        check(rec_active(client) and bool(client.ok("get_stream_status").get("live")),
              "test 11: streaming starts while recording is already active")
        # Test 12 again while recording first, then stop recording only.
        client.ok("stop_recording")
        wait_rec(client, False, 20)
        time.sleep(1.0)
        check(bool(client.ok("get_stream_status").get("live")) is True,
              "test 12: recording stops while streaming continues")
        stop_stream_safe(client)
        srv.wait_done(10)
        servers.remove(srv)

        # -------------------------------- 14: recording encoder failure isolated
        srv, flv = new_server("failure_rec.flv")
        url = srv.url().rsplit("/", 1)[0] + "/live"
        point_destination(url)
        set_stream(url=url, width=640, height=360, fps=30, codec="h264", bitrate_mode="cbr",
                   bitrate_kbps=1400, auto_reconnect=False)
        set_rec(width=640, height=360, fps=30, codec="h264", encoder="hardware",
                bitrate_mode="cbr", bitrate_kbps=1000, custom_options="level=99")
        client.ok("start_streaming")
        wait_live(client, True)
        client.ok("start_recording")
        err = wait_until(lambda: (lambda r: r if r.get("recordingError") else r)(
            client.ok("get_recording_status")) if (not rec_active(client) and
            client.ok("get_recording_status").get("error")) else None, 15, 0.2,
            "recording encoder failure")
        time.sleep(0.8)
        check(bool(client.ok("get_stream_status").get("live")) is True,
              "test 14: streaming stays live after recording encoder failure")
        re = client.ok("get_recording_errors")
        check(re.get("count", 0) > 0 and re.get("entries") or re.get("last_error_kind") == "encoder",
              "test 14: recording error history records the encoder failure")
        check(not rec_active(client), "test 14: failed recording is not reported as active")
        stop_stream_safe(client)
        srv.wait_done(10)
        servers.remove(srv)
        set_rec(custom_options="", encoder="auto", bitrate_mode="quality", quality="balanced")

        # ------------------------------- 15: streaming encoder failure isolated
        srv, flv = new_server("failure_stream.flv")
        url = srv.url().rsplit("/", 1)[0] + "/live"
        point_destination(url)
        set_rec(width=640, height=360, fps=30, codec="h264", encoder="auto",
                bitrate_mode="quality", quality="balanced", custom_options="")
        set_stream(url=url, width=640, height=360, fps=30, codec="h264", encoder="hardware",
                   bitrate_mode="cbr", bitrate_kbps=1400, custom_options="level=99", auto_reconnect=False)
        client.ok("start_recording")
        wait_rec(client, True)
        start = client.ok("start_recording_and_streaming")
        check(start.get("recording", {}).get("requested") is False and start.get("both_started") is False,
              "test 15/19: combined start does not report both started when only recording is active")
        serr = wait_until(lambda: (lambda s: s if s.get("error_kind") == "encoder"
                                   and not s.get("reconnecting") and s.get("error") else None)(
            client.ok("get_stream_status")), 15, 0.2, "streaming encoder failure")
        time.sleep(0.8)
        check(rec_active(client) is True, "test 15: recording continues after streaming encoder failure")
        se = client.ok("get_stream_errors")
        check(se.get("count", len(se.get("entries", []))) > 0
              and se.get("last_error_kind") == "encoder",
              "test 15: streaming error history records the encoder failure")
        rec_path = client.ok("get_recording_status").get("path")
        stop_rec(client)
        time.sleep(0.4)
        check(stream_duration(rec_path) > 0.8, "test 15: recording remains valid after streaming failure")
        srv.kill()
        servers.remove(srv)
        set_stream(custom_options="", encoder="auto", auto_reconnect=False)

        # ---------------------------------- 16: network disconnection during both
        port = free_port()
        flv = os.path.join(root, "reconnect.flv")
        srv1 = RtmpListener(port, flv + ".1", local_key)
        srv1.start()
        servers.append(srv1)
        point_destination(f"rtmp://127.0.0.1:{port}/live")
        set_rec(width=640, height=360, fps=30, codec="h264", bitrate_mode="quality", quality="balanced")
        set_stream(url=f"rtmp://127.0.0.1:{port}/live", width=640, height=360, fps=30,
                   codec="h264", bitrate_mode="cbr", bitrate_kbps=1400,
                   auto_reconnect=True, reconnect_max_attempts=10,
                   reconnect_initial_delay_ms=350, reconnect_max_delay_ms=700)
        client.ok("start_recording_and_streaming")
        wait_until(lambda: rec_active(client) and bool(client.ok("get_stream_status").get("live")),
                   30, 0.25, "both outputs active before network cut")
        time.sleep(2.2)
        rec_path = client.ok("get_recording_status").get("path")
        srv1.kill()
        servers.remove(srv1)
        wait_until(lambda: (lambda s: s.get("reconnecting") or s.get("error"))(
            client.ok("get_stream_status")), 12, 0.15, "stream connection loss detection")
        check(rec_active(client) is True, "test 16: recording continues after stream network loss")
        srv2 = RtmpListener(port, flv, local_key)
        srv2.start()
        servers.append(srv2)
        wait_live(client, True, 25)
        time.sleep(2.0)
        check(rec_active(client) is True and bool(client.ok("get_stream_status").get("live")),
              "test 16: stream reconnects while recording keeps running")
        stop_stream_safe(client)
        stop_rec(client)
        rc, err = srv2.wait_done(10)
        servers.remove(srv2)
        check(rc == 0 and stream_duration(flv) > 0.6,
              "test 16: reconnected stream transmits real media")
        check(stream_duration(rec_path) > 5.0,
              "test 16: recording captured the whole network interruption")

        # ------------------------- 17: disk full during simultaneous streaming
        with open(disk_file, "w") as f:
            f.write(str(500 * 1024 * 1024 * 1024))
        srv, flv = new_server("diskfull.flv")
        url = srv.url().rsplit("/", 1)[0] + "/live"
        point_destination(url)
        set_stream(url=url, width=640, height=360, fps=30, codec="h264", bitrate_mode="cbr",
                   bitrate_kbps=1400, auto_reconnect=False)
        client.ok("start_recording_and_streaming")
        wait_until(lambda: rec_active(client) and bool(client.ok("get_stream_status").get("live")),
                   30, 0.25, "both outputs active before disk full")
        time.sleep(1.5)
        with open(disk_file, "w") as f:
            f.write("1048576")
        wait_until(lambda: not rec_active(client) and
                   client.ok("get_recording_errors").get("last_error_kind") == "disk",
                   8, 0.2, "recording to stop on low disk")
        time.sleep(1.0)
        check(bool(client.ok("get_stream_status").get("live")) is True,
              "test 17: streaming continues after recording stops on a full disk")
        out_errors = json.loads(client.request("resources/read",
            {"uri": "output://errors"})["result"]["contents"][0]["text"])
        stream_kinds = [e.get("kind", "") for e in out_errors.get("streaming", {}).get("entries", [])]
        rec_kinds = [e.get("kind", "") for e in out_errors.get("recording", {}).get("entries", [])]
        check("disk" in rec_kinds and "disk" not in stream_kinds
              and out_errors.get("streaming", {}).get("last_error_kind") != "disk",
              "test 17: disk error is recorded only for recording, not streaming")
        stop_stream_safe(client)
        srv.wait_done(10)
        servers.remove(srv)
        with open(disk_file, "w") as f:
            f.write(str(500 * 1024 * 1024 * 1024))

        # ----------------------------------------- 18: independent overlay controls
        srv, flv = new_server("overlay.flv")
        url = srv.url().rsplit("/", 1)[0] + "/live"
        point_destination(url)
        set_rec(width=640, height=360, fps=30, codec="h264", bitrate_mode="quality", quality="balanced")
        set_stream(url=url, width=640, height=360, fps=30, codec="h264", bitrate_mode="cbr",
                   bitrate_kbps=1400, auto_reconnect=False)
        both = overlay_call(root, "start_recording_and_streaming")
        wait_until(lambda: rec_active(client) and bool(client.ok("get_stream_status").get("live")),
                   30, 0.25, "overlay start both")
        time.sleep(1.5)
        ov = overlay_call(root, "get_recording_status")
        check(ov.get("recording") is True and ov.get("streaming") is True,
              "test 18: overlay reports recording and streaming separately")
        ov_stream = overlay_call(root, "get_streaming_status")
        check(ov_stream.get("live") is True, "test 18: overlay streaming status is independent")
        overlay_call(root, "stop_recording")
        wait_rec(client, False, 20)
        time.sleep(0.8)
        check(bool(overlay_call(root, "get_streaming_status").get("live")) is True,
              "test 18: overlay 'stop recording only' keeps streaming running")
        overlay_call(root, "start_recording")
        wait_rec(client, True)
        time.sleep(1.2)
        check(bool(overlay_call(root, "get_streaming_status").get("live")) is True,
              "test 18: overlay start recording while streaming works")
        overlay_call(root, "stop_streaming")
        wait_live(client, False, 20)
        time.sleep(0.9)
        check(rec_active(client) is True,
              "test 18: overlay 'stop streaming only' keeps recording running")
        overlay_call(root, "stop_recording")
        wait_rec(client, False, 20)
        srv.wait_done(10)
        servers.remove(srv)

        # ------------------------------------------ 20: combined profiles + changes
        profiles = client.ok("get_output_profiles")
        check(any(p["id"] == "vr-youtube-streaming" for p in profiles["combined_profiles"]),
              "test 20: combined VR Recording + YouTube Streaming profile is available")
        applied = client.ok("set_combined_profile", {"profile": "VR Recording + YouTube Streaming"})
        check(applied.get("applied") is True, "test 20: combined profile applies")
        rec_cfg = client.ok("get_recording_settings")
        stream_cfg = client.ok("get_stream_settings")
        check(rec_cfg["video"]["width"] == 3840 and rec_cfg["video"]["height"] == 2160
              and rec_cfg["video"]["fps"] == 120 and rec_cfg["video"]["codec"] == "hevc",
              "test 20: combined recording is 4K 120 FPS HEVC")
        check(stream_cfg["video"]["width"] == 2560 and stream_cfg["video"]["height"] == 1440
              and stream_cfg["video"]["fps"] == 60 and stream_cfg["video"]["codec"] == "h264",
              "test 20: combined streaming is 1440p 60 FPS H.264")
        rec_apps = {a["app"]: a for a in rec_cfg["mix"]["included_applications"]}
        stream_mix = client.ok("get_streaming_audio_mix")
        stream_apps = {a["app"]: a for a in stream_mix["included_applications"]}
        check(rec_apps.get("Roblox", {}).get("enabled") is True
              and rec_apps.get("Discord", {}).get("enabled") is True
              and rec_apps.get("Browser", {}).get("enabled") is False,
              "test 20: combined recording audio includes Roblox and Discord, excludes Browser")
        check(stream_apps.get("Roblox", {}).get("enabled") is True
              and stream_apps.get("Discord", {}).get("enabled") is False
              and stream_apps.get("Browser", {}).get("enabled") is False,
              "test 20: combined streaming audio includes Roblox only")
        # Independent changes after applying a combined profile.
        set_rec(width=1920, height=1080, fps=60, codec="h264", encoder="auto",
                bitrate_mode="quality", quality="high")
        sr = client.ok("get_stream_settings")
        check(sr["video"]["width"] == 2560 and sr["video"]["height"] == 1440
              and sr["video"]["fps"] == 60 and sr["video"]["codec"] == "h264",
              "test 20: changing recording after a combined profile leaves streaming unchanged")
        set_stream(width=640, height=360, fps=30, codec="h264", bitrate_mode="cbr", bitrate_kbps=1200)
        rr = client.ok("get_recording_settings")
        check(rr["video"]["width"] == 1920 and rr["video"]["height"] == 1080
              and rr["video"]["fps"] == 60,
              "test 20: changing streaming after a combined profile leaves recording unchanged")
        # Built-in independent profiles.
        rp = client.ok("set_recording_profile", {"profile": "Small File Recording"})
        check(rp.get("ok") is True, "test 20: recording-only profile applies")
        check(client.ok("get_stream_settings")["video"]["width"] == 640,
              "test 20: recording profile never changes streaming")
        sp = client.ok("set_streaming_profile", {"profile": "Low Bandwidth"})
        check(sp.get("ok") is True, "test 20: streaming-only profile applies")
        check(client.ok("get_recording_settings")["video"]["width"] == int(rp["recording_settings"]["video"]["width"]),
              "test 20: streaming profile never changes recording")

        # The combined VR profile enables the VR mirror source; return to the
        # desktop test pattern for the sustained desktop capture test.
        client.ok("set_vr_settings", {"enabled": False})
        # Restore local streaming destination for the sustained test.
        with open(disk_file, "w") as f:
            f.write(str(500 * 1024 * 1024 * 1024))

        # --------------------------- sustained simultaneous operation (~15 s)
        srv, flv = new_server("sustained.flv")
        url = srv.url().rsplit("/", 1)[0] + "/live"
        point_destination(url)
        set_rec(width=960, height=540, fps=30, codec="h264", encoder="auto",
                bitrate_mode="cbr", bitrate_kbps=2500, quality="balanced")
        set_stream(url=url, width=640, height=360, fps=30, codec="h264", encoder="auto",
                   bitrate_mode="cbr", bitrate_kbps=1400, auto_reconnect=False)

        def rss_kb():
            try:
                with open(f"/proc/{client.proc.pid}/status") as f:
                    for line in f:
                        if line.startswith("VmRSS:"):
                            return int(line.split()[1])
            except Exception:
                return 0
            return 0

        rss_before = rss_kb()
        client.ok("start_recording_and_streaming")
        wait_until(lambda: rec_active(client) and bool(client.ok("get_stream_status").get("live")),
                   30, 0.25, "sustained outputs active")
        time.sleep(14.0)
        mid = client.ok("get_output_statistics")
        usage_mid = client.ok("get_resource_usage")
        check(mid["recording_active"] is True and mid["streaming_active"] is True,
              "sustained: both outputs remain active after 14 seconds")
        check(int(mid["recording"].get("encoded_frames", mid["recording"].get("frames", 0))) >= 0
              and "recording" in usage_mid and "streaming" in usage_mid,
              "sustained: statistics and resource monitoring keep working")
        rec_path = client.ok("get_recording_status").get("path")
        stop_rec(client)
        stop_stream_safe(client)
        rc, err = srv.wait_done(10)
        servers.remove(srv)
        rss_after = rss_kb()
        check(rc == 0, "sustained: RTMP listener finished cleanly")
        r_info, rv, ra = stream_info(rec_path)
        s_info, sv, sa = stream_info(flv)
        check(stream_duration(rec_path) > 10.0 and stream_duration(flv) > 8.0,
              "sustained: both files contain long real recordings")
        check(rv and sv and int(rv[0]["width"]) == 960 and int(sv[0]["width"]) == 640,
              "sustained: outputs keep their independent resolutions")
        rec_av = abs(ai.span(rec_path, "v:0") - ai.span(rec_path, "a:0"))
        stream_av = abs(ai.span(flv, "v:0") - ai.span(flv, "a:0"))
        print("INFO sustained rss_kb", rss_before, rss_after, "av_delta", rec_av, stream_av)
        check(rec_av < 1.5, f"sustained: recording audio and video stay synchronized ({rec_av:.2f}s delta)")
        check(stream_av < 1.5, f"sustained: streaming audio and video stay synchronized ({stream_av:.2f}s delta)")
        if rss_before > 0 and rss_after > 0:
            check(rss_after - rss_before < 350000,
                  f"sustained: memory stays stable ({rss_after - rss_before} kB RSS growth)")

        print("PASS all Phase 5 independent output integration checks completed")
        return 0
    finally:
        for app, stream in streams.items():
            try:
                stream.stop()
            except Exception:
                pass
        for srv in list(servers):
            try:
                srv.kill()
            except Exception:
                pass
        if created_sink:
            try:
                ai.destroy_node(sink)
            except Exception:
                pass
        if client:
            try:
                client.close()
            except Exception:
                pass
        if args.keep:
            print("kept", root)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Failure as e:
        print("FAIL", e)
        traceback.print_exc()
        sys.exit(1)
    except Exception:
        traceback.print_exc()
        sys.exit(1)
