#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Phase 7 sustained recording and optimization measurement test.

Records the test pattern continuously while sampling CPU, GPU, system memory,
process RSS, FPS, dropped frames and encoder lag. Checks that memory stays
bounded, performance does not degrade over the run, the output file is valid
and that repeated start/stop and hardware-vs-software / reduced-load
benchmarks complete. Results are printed for the development report.

Usage: python3 tests/phase7_sustained.py [--bin build/nebula] [--seconds 30]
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

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_client import Client, Failure, check, wait_until  # noqa: E402
from audio_integration import init_client, wait_caps  # noqa: E402
from stream_integration import probe  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join("build", "nebula"))
    parser.add_argument("--seconds", type=float, default=30.0)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    binary = os.path.abspath(args.bin)
    if not os.path.exists(binary):
        raise Failure(f"binary not found: {binary}")

    root = tempfile.mkdtemp(prefix="nebula-phase7-sustained-")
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
    env = {"XDG_CONFIG_HOME": config, "XDG_STATE_HOME": state, "XDG_DATA_HOME": data,
           "XDG_CACHE_HOME": cache, "XDG_RUNTIME_DIR": runtime,
           "PIPEWIRE_RUNTIME_DIR": f"/run/user/{os.getuid()}"}
    client = None
    try:
        client = Client(binary, ["--permissions", "full", "--trusted"], env)
        init_client(client)
        caps = wait_caps(client)
        print("INFO caps:", json.dumps({k: caps.get(k) for k in
              ("gpu", "selected_for_h264", "selected_for_hevc", "x264", "x265",
               "nvenc_h264", "nvenc_hevc", "session_limits")}))
        client.ok("add_source", {"name": "Sustained Test Pattern", "kind": "test"})
        client.ok("set_active_scene", {"name": "Sustained Test Pattern"})
        client.ok("set_recording_settings", {
            "destination": out, "container": "mkv", "width": 1920, "height": 1080,
            "fps": 60, "codec": "h264", "encoder": "auto", "bitrate_mode": "quality",
            "quality": "balanced"})
        idle = client.ok("get_runtime_information")
        idle_status = client.ok("get_performance_status")
        idle_rss = idle["process_rss_mb"]
        print(f"INFO idle: rss_mb={idle_rss:.1f} cpu={idle_status['cpu']['percent']:.1f}% "
              f"gpu={idle_status['gpu']['percent']}% mem={idle_status['memory']['percent']:.1f}%")

        client.ok("start_recording")
        wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                   what="sustained recording to start")
        samples = []
        started = time.monotonic()
        next_sample = 4.0
        while time.monotonic() - started < args.seconds:
            time.sleep(1.0)
            elapsed = time.monotonic() - started
            if elapsed < next_sample:
                continue
            next_sample += 5.0
            rs = client.ok("get_recording_status")
            st = client.ok("get_performance_status")
            rt = client.ok("get_runtime_information")
            sample = {
                "t": round(elapsed, 1),
                "rss_mb": rt["process_rss_mb"],
                "cpu": st["cpu"]["percent"],
                "gpu": st["gpu"]["percent"],
                "mem_percent": st["memory"]["percent"],
                "rec_fps": rs.get("fps", 0),
                "dropped": rs.get("dropped_frames", 0),
                "lag": rs.get("encoder_dropped_frames", 0) if "encoder_dropped_frames" in rs else st["recording"]["encoder_lag_frames"],
                "kbps": rs.get("kbps", 0),
                "bytes": rs.get("bytes", 0),
                "duration": rs.get("duration_seconds", 0),
                "encoder": rs.get("encoder", ""),
            }
            samples.append(sample)
            print("SAMPLE", json.dumps(sample))
        rs = client.ok("get_recording_status")
        path = rs.get("path")
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=25,
                   what="sustained recording to stop")
        wait_until(lambda: not client.ok("get_app_status").get("busy"), timeout=25,
                   what="sustained recording to finalize")
        time.sleep(1.0)
        after = client.ok("get_runtime_information")
        print("INFO samples:", json.dumps(samples))
        check(len(samples) >= max(2, int(args.seconds // 5) - 1),
              "sustained recording produced periodic measurements")
        check(os.path.exists(path) and os.path.getsize(path) > 100_000,
              "sustained recording file exists with data")
        info = client.ok("get_recording_info", {"path": path})
        check(info["valid"] and info["duration_seconds"] >= args.seconds * 0.8,
              "sustained recording probes as valid media with the expected duration")
        encoded = [float(s["rec_fps"]) for s in samples if s["rec_fps"]]
        check(encoded and sum(encoded) / len(encoded) >= 50.0,
              "sustained recording keeps average FPS near 60")
        # Mild warm-up growth is allowed; a steadily leaking pipeline would
        # grow by many megabytes over 30+ seconds of 1080p60 frames.
        rss_values = [float(s["rss_mb"]) for s in samples]
        growth = rss_values[-1] - rss_values[0] if len(rss_values) >= 2 else 0.0
        print(f"INFO rss start={rss_values[0]:.1f} end={rss_values[-1]:.1f} "
              f"max={max(rss_values):.1f} growth={growth:.1f} MB "
              f"after_stop={after['process_rss_mb']:.1f} MB")
        check(growth < 60.0, "process memory growth stays bounded during sustained recording")
        check(after["process_rss_mb"] < rss_values[0] + 80.0,
              "process memory is released/bounded after recording stops")
        lag = max(int(s["lag"]) for s in samples)
        dropped = max(int(s["dropped"]) for s in samples)
        check(dropped <= 2, "sustained recording has at most a tiny number of dropped frames")
        check(lag <= 2, "encoder lag stays low during sustained recording")
        # Early vs late FPS: no gradual degradation.
        if len(encoded) >= 4:
            early = sum(encoded[:2]) / 2.0
            late = sum(encoded[-2:]) / 2.0
            print(f"INFO fps early={early:.1f} late={late:.1f} "
                  f"cpu_avg={sum(float(s['cpu']) for s in samples)/len(samples):.1f}% "
                  f"gpu_avg={sum(float(s['gpu']) for s in samples)/len(samples):.1f}% "
                  f"mem_avg={sum(float(s['mem_percent']) for s in samples)/len(samples):.1f}%")
            check(late >= early * 0.9, "sustained recording shows no gradual FPS degradation")
        proj = probe(path)
        vstreams = [s for s in proj["streams"] if s.get("codec_type") == "video"]
        check(vstreams and vstreams[0].get("codec_name") == "h264",
              "sustained recording is H.264 media")

        # Repeated start/stop cycles must not leak or wedge the recorder.
        before_cycles = client.ok("get_runtime_information")["process_rss_mb"]
        for i in range(2):
            client.ok("start_recording")
            wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                       what=f"cycle {i} recording start")
            time.sleep(2.0)
            client.ok("stop_recording")
            wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                       what=f"cycle {i} recording stop")
            wait_until(lambda: not client.ok("get_app_status").get("busy"), timeout=20,
                       what=f"cycle {i} finalize")
        after_cycles = client.ok("get_runtime_information")["process_rss_mb"]
        print(f"INFO start/stop cycles rss before={before_cycles:.1f} after={after_cycles:.1f} MB")
        check(after_cycles < before_cycles + 60.0,
              "repeated start/stop cycles keep memory bounded")

        # Hardware-vs-software and reduced-load measurements for optimization.
        base = {"seconds": 1.0, "width": 1920, "height": 1080, "fps": 60,
                "codec": "h264", "bitrate_mode": "cbr", "bitrate_kbps": 12000}
        benches = {}
        for label, opts in [
            ("software_1080p60", dict(base, encoder="software", label="CPU x264 1080p60")),
            ("hardware_1080p60", dict(base, encoder="hardware", label="Hardware 1080p60")),
            ("hardware_1080p30", dict(base, encoder="hardware", fps=30, bitrate_kbps=6000,
                                      label="Hardware 1080p30 reduced load")),
        ]:
            res = client.ok("run_output_benchmark", opts)
            benches[label] = {k: res.get(k) for k in
                              ("ok", "encoder", "average_fps", "dropped_frames",
                               "encoder_lag_frames", "cpu_percent", "gpu_percent",
                               "gpu_encoder_percent", "gpu_memory_used_mb", "file_size_bytes",
                               "errors")}
            print("BENCH", label, json.dumps(benches[label]))
            check(res.get("average_fps", 0) > 5, f"{label} benchmark produced frames")
        hw = benches["hardware_1080p60"]
        sw = benches["software_1080p60"]
        if sw["cpu_percent"] >= 0 and hw["cpu_percent"] >= 0:
            print(f"INFO optimization comparison: CPU x264={sw['cpu_percent']:.1f}% vs "
                  f"hardware={hw['cpu_percent']:.1f}%; GPU encoder load "
                  f"software={sw['gpu_encoder_percent']} vs hardware={hw['gpu_encoder_percent']}; "
                  f"VRAM used software={sw['gpu_memory_used_mb']} MB vs hardware={hw['gpu_memory_used_mb']} MB")
        print("ALL PHASE 7 SUSTAINED TESTS PASSED")
    finally:
        if client:
            client.close()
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
