#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Real PipeWire audio-routing integration test for Phase 3.

Creates a temporary virtual output, plays real synthetic application streams
into it, drives Nebula through its external MCP stdio client, records with the
test-pattern video source, and decodes the resulting MKV files to verify which
application tones reached each track.  It also tests independent recording and
streaming engine buses, live routing changes, device disconnection, routing
persistence across an application restart and application reopen.

Usage: python3 tests/audio_integration.py [--bin build/nebula] [--keep]
"""
import argparse
import array
import json
import math
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_client import Client, Failure, check, wait_until  # noqa: E402

RATE = 48000
APPS = {
    "Roblox": {"app_id": "com.roblox.Roblox", "freq": 440.0, "icon": "applications-games"},
    "Discord": {"app_id": "com.discordapp.Discord", "freq": 880.0, "icon": "discord"},
    "Browser": {"app_id": "org.mozilla.firefox", "freq": 1320.0, "icon": "firefox"},
}
TONE_AMP = 0.28


def wait_for(fn, timeout=15.0, interval=0.2, what="condition"):
    end = time.monotonic() + timeout
    last = None
    while time.monotonic() < end:
        last = fn()
        if last:
            return last
        time.sleep(interval)
    raise Failure(f"timed out waiting for {what}; last={last}")


def make_tone_bytes(freq):
    buf = bytearray()
    for i in range(RATE):
        s = TONE_AMP * math.sin(2.0 * math.pi * freq * i / RATE)
        buf += array.array("f", [s, s]).tobytes()
    return bytes(buf)


class ToneStream:
    def __init__(self, app, sink, node_name=None):
        self.app = app
        self.sink = sink
        self.node_name = node_name or app
        self.proc = None
        self.thread = None
        self.stop_event = threading.Event()
        self._tone = make_tone_bytes(APPS[app]["freq"])

    def start(self):
        props = (f"{{ application.name={self.app} application.id={APPS[self.app]['app_id']} "
                 f"application.icon-name={APPS[self.app]['icon']} node.name={self.node_name} "
                 f"media.name={self.app} }}")
        self.proc = subprocess.Popen(
            ["pw-cat", "--playback", "--target", self.sink, "--rate", str(RATE),
             "--channels", "2", "--format", "f32", "--raw", "--properties", props, "-"],
            stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.stop_event.clear()

        def feed():
            step = 4800 * 2 * 4  # 100 ms of stereo float32
            while not self.stop_event.is_set():
                try:
                    for off in range(0, len(self._tone), step):
                        if self.stop_event.is_set():
                            return
                        block = self._tone[off:off + step]
                        self.proc.stdin.write(block)
                        self.proc.stdin.flush()
                        time.sleep(0.092)
                except (BrokenPipeError, OSError, ValueError):
                    return

        self.thread = threading.Thread(target=feed, daemon=True)
        self.thread.start()

    def stop(self):
        self.stop_event.set()
        if self.proc:
            try:
                if self.proc.stdin:
                    self.proc.stdin.close()
            except Exception:
                pass
            try:
                self.proc.terminate()
                self.proc.wait(timeout=2)
            except Exception:
                try:
                    self.proc.kill()
                except Exception:
                    pass
            self.proc = None
        if self.thread:
            self.thread.join(timeout=2)
            self.thread = None


class VirtualMic:
    def __init__(self, name):
        self.name = name
        self.proc = None

    def start(self):
        self.proc = subprocess.Popen(
            ["pw-loopback", "-n", self.name + "_loop", "-C", "0", "-o",
             "{ media.class=Audio/Source node.name=%s audio.position=[FL FR] }" % self.name],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        wait_for(lambda: self.name in subprocess.check_output(
            ["pactl", "list", "short", "sources"], text=True), 8, 0.2, "virtual microphone")

    def stop(self):
        if self.proc:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
            self.proc = None


def pw_dump():
    return json.loads(subprocess.check_output(["pw-dump"], text=True))


def destroy_node(name):
    for node in pw_dump():
        props = node.get("info", {}).get("props", {})
        if props.get("node.name") == name:
            subprocess.run(["pw-cli", "destroy", str(node["id"])],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            return True
    return False


def create_sink(name):
    destroy_node(name)
    subprocess.run(
        ["pw-cli", "create-node", "adapter",
         "{ factory.name=support.null-audio-sink node.name=%s media.class=Audio/Sink "
         "object.linger=true audio.position=[FL FR] }" % name],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for(lambda: name in subprocess.check_output(["pactl", "list", "short", "sinks"], text=True),
             8, 0.2, f"virtual sink {name}")


def init_client(client):
    init = client.request("initialize", {
        "protocolVersion": "2025-06-18", "capabilities": {},
        "clientInfo": {"name": "nebula-audio-integration", "version": "1.0"}})
    if "error" in init:
        raise Failure(f"initialize failed: {init}")
    client.notify("notifications/initialized")


def wait_caps(client):
    def caps():
        c = client.ok("get_encoder_capabilities")
        return c if c.get("caps_ready") else None
    return wait_until(caps, timeout=20, what="hardware capabilities")


def mix_nodes(client, profile):
    return client.ok("get_recording_audio_mix" if profile == "recording" else "get_streaming_audio_mix")


def find_app(client, app):
    rows = client.ok("list_audio_applications")["applications"]
    return next((r for r in rows if r.get("app") == app), None)


def app_row(client, app, live=True):
    rows = client.ok("list_audio_applications")["applications"]
    for r in rows:
        if r.get("app") == app and (not live or r.get("live")):
            return r
    return None


def set_track_config(client, tracks, count=None):
    payload = {"tracks": tracks}
    if count is not None:
        payload["track_count"] = count
    client.ok("set_audio_tracks", payload)


def one_track(apps=True, desktop=False, mic=False, name="Mix", app_names=None):
    return [{"name": name, "enabled": True, "volume": 1.0, "muted": False,
             "desktop": desktop, "mic": mic, "apps": apps, "app_names": app_names or []}]


def configure_app_track_recording(client, app_mode="include_selected", desktop=False,
                                  apps=True, mic=False):
    client.ok("set_recording_audio_mix", {
        "mic_enabled": mic, "desktop_enabled": desktop, "apps_enabled": apps,
        "apps_muted": False, "apps_volume": 1.0, "app_mode": app_mode})
    set_track_config(client, one_track(apps=apps, desktop=desktop, mic=mic))


def set_app_state(client, app, rec=None, stream=None):
    """rec/stream: dict with enabled, volume, muted keys (optional)."""
    for profile, state in (("recording", rec), ("streaming", stream)):
        if state is None:
            continue
        args = {"app": app, "profile": profile}
        if "enabled" in state:
            args["enabled"] = state["enabled"]
        if "volume" in state:
            args["volume"] = state["volume"]
        if "muted" in state:
            args["muted"] = state["muted"]
        client.ok("set_application_audio", args)


def record(client, seconds, prefix=""):
    client.ok("start_recording")
    wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
               what="recording to start")
    path = wait_until(lambda: client.ok("get_recording_status").get("path"), timeout=15,
                      what="recording path")
    time.sleep(seconds)
    status = client.ok("get_recording_status")
    if not status.get("active"):
        raise Failure(f"recording stopped early: {status}")
    client.ok("stop_recording")
    wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
               what="recording to stop")
    time.sleep(0.4)
    if not os.path.exists(path):
        raise Failure(f"recording file missing: {path}")
    if prefix:
        print("INFO recording", prefix, path)
    return path


def probe(path):
    out = subprocess.check_output(
        ["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", path], text=True)
    return json.loads(out)


def audio_streams(path):
    return [s for s in probe(path)["streams"] if s.get("codec_type") == "audio"]


def decode_audio(path, index=0):
    raw = subprocess.check_output(
        ["ffmpeg", "-v", "error", "-i", path, "-map", f"0:a:{index}", "-f", "f32le",
         "-ac", "2", "-ar", str(RATE), "-"])
    arr = array.array("f")
    arr.frombytes(raw)
    if sys.byteorder != "little":
        arr.byteswap()
    return arr


def analysis(samples, start=0.0, length=1.0):
    """Return left-channel RMS and coherent amplitudes at the three tone frequencies."""
    offset = int(start * RATE)
    count = int(length * RATE)
    # Use an exact number of cycles for each frequency (0.5 s at 48 kHz gives
    # integer bins for 440, 880 and 1320 Hz, so no window is needed).
    count = max(2400, min(count, len(samples) // 2 - offset))
    count -= count % 240
    vals = [samples[(offset + i) * 2] for i in range(count)]
    rms = math.sqrt(sum(v * v for v in vals) / max(1, count))
    amps = {}
    two_pi = 2.0 * math.pi
    for name, meta in APPS.items():
        f = meta["freq"]
        re = 0.0
        im = 0.0
        for i, v in enumerate(vals):
            phase = two_pi * f * i / RATE
            re += v * math.cos(phase)
            im -= v * math.sin(phase)
        amps[name] = 2.0 * math.hypot(re, im) / max(1, count)
    return rms, amps


def present(amp):
    return amp > 0.035


def absent(amp):
    return amp < 0.025


def span(path, selector):
    out = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", selector,
         "-show_entries", "packet=pts_time,duration_time", "-of", "csv=p=0", path], text=True)
    rows = [line.split(",") for line in out.strip().splitlines() if line.strip()]
    if not rows:
        return 0.0
    return float(rows[-1][0]) + float(rows[-1][1] or 0) - float(rows[0][0])


def levels(client):
    return client.ok("get_audio_levels")


def wait_level(client, key, predicate, timeout=6.0, what="audio level"):
    def probe_level():
        lv = levels(client)
        arr = lv.get(key, [])
        return predicate(arr)
    return wait_for(probe_level, timeout, 0.2, what)


def set_routing_for_apps(client, include_rec, include_stream, volume_rec=None, volume_stream=None):
    rec_sel = {"enabled": None, "muted": False}
    for app in APPS:
        rec = {"enabled": app in include_rec, "muted": False}
        stream = {"enabled": app in include_stream, "muted": False}
        if volume_rec is not None:
            rec["volume"] = volume_rec.get(app, 1.0)
        if volume_stream is not None:
            stream["volume"] = volume_stream.get(app, 1.0)
        set_app_state(client, app, rec=rec, stream=stream)


def configure_streaming(client, app_mode="include_selected"):
    client.ok("set_streaming_audio_mix", {
        "mic_enabled": False, "desktop_enabled": False, "apps_enabled": True,
        "apps_muted": False, "apps_volume": 1.0, "app_mode": app_mode})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join("build", "nebula"))
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    binary = os.path.abspath(args.bin)
    if not os.path.exists(binary):
        raise Failure(f"binary not found: {binary}")
    if not os.path.exists(f"/run/user/{os.getuid()}/pipewire-0"):
        print("SKIP audio integration: no PipeWire session socket")
        return 0

    root = tempfile.mkdtemp(prefix="nebula-audio-test-")
    config = os.path.join(root, "config")
    state = os.path.join(root, "state")
    data = os.path.join(root, "data")
    out = os.path.join(root, "Videos")
    for d in (config, state, data, out):
        os.makedirs(d, exist_ok=True)
    env = {"XDG_CONFIG_HOME": config, "XDG_STATE_HOME": state,
           "XDG_DATA_HOME": data, "XDG_CACHE_HOME": os.path.join(root, "cache")}
    sink = f"nebula_p3_sink_{os.getpid()}"
    sink2 = f"nebula_p3_disc_{os.getpid()}"
    mic_name = f"nebula_p3_mic_{os.getpid()}"
    streams = {}
    mic = None
    client = None
    created_sink = False
    created_sink2 = False
    try:
        create_sink(sink)
        created_sink = True
        default_output_before = subprocess.check_output(
            ["pactl", "get-default-sink"], text=True).strip()

        client = Client(binary, ["--permissions", "full", "--trusted"], env)
        init_client(client)
        client.request("resources/subscribe", {"uri": "audio://routing"})
        client.request("resources/subscribe", {"uri": "audio://devices"})
        caps = wait_caps(client)
        print("INFO caps", {k: caps.get(k) for k in ("gpu", "h264", "x264")})

        # ------------------------------------------------------------- devices
        devices = wait_until(
            lambda: (lambda d: d if any(o.get("value") == sink for o in d["outputs"])
                     and len(d["microphones"]) > 0 else None)(client.ok("list_audio_devices")),
            timeout=15, what="PipeWire devices")
        out_dev = next(o for o in devices["outputs"] if o["value"] == sink)
        check(out_dev.get("sampleRate") == 48000 and out_dev.get("channels") == 2
              and out_dev.get("connected") is True,
              "test 1: PipeWire devices expose sample rate, channels and connection status")
        one = client.ok("get_audio_device", {"device": sink})
        check(len(one["outputs"]) == 1 and one["outputs"][0]["value"] == sink
              and one["outputs"][0].get("kind") == "output",
              "test 1: get_audio_device returns details for the selected output")
        client.error("get_audio_device", {"device": "no-such-nebula-device"}, "not_found")

        # Make the temporary sink the capture output for both mixes, never the
        # system default.  Record the system default before and after.
        client.ok("set_audio_output_device", {"device": sink, "profile": "both"})
        check(mix_nodes(client, "recording")["desktop"]["sink"] == sink
              and mix_nodes(client, "streaming")["desktop"]["sink"] == sink,
              "set_audio_output_device applies to recording and streaming")
        check(subprocess.check_output(["pactl", "get-default-sink"], text=True).strip()
              == default_output_before,
              "selecting a capture output does not change the system default output")

        # Start three synthetic applications and feed distinct tones into the sink.
        for app in APPS:
            streams[app] = ToneStream(app, sink)
            streams[app].start()

        wait_until(lambda: all(app_row(client, app) for app in APPS), timeout=15,
                   what="PipeWire application streams")
        client.ok("refresh_audio_devices")
        rows = client.ok("list_audio_applications")["applications"]
        found = {r["app"]: r for r in rows if r.get("live")}
        print("INFO apps", [(r.get("app"), r.get("app_id"), r.get("icon"), r.get("node"), r.get("output")) for r in rows])
        check(all(a in found for a in APPS), "test 2: running applications with audio are detected")
        check(all(found[a].get("app_id") == APPS[a]["app_id"] for a in APPS),
              "test 2: application rows include stable application ids")
        check(all("icon" in found[a] and "process_id" in found[a] and "output" in found[a]
                  for a in APPS),
              "test 2: application rows include icon, process id and output device")
        check(found["Roblox"].get("output") == sink,
              "test 2: application stream reports its current output device")
        one_app = client.ok("get_application_audio", {"app": "Roblox"})
        check(one_app.get("app") == "Roblox" and "recording" in one_app and "streaming" in one_app,
              "test 2: get_application_audio returns separate recording and streaming state")
        detail = client.ok("get_audio_status")
        check("recording" in detail and "streaming" in detail and "applications" in detail,
              "test 2: get_audio_status reports devices, apps and both mixes")

        # Setup for recording tests.
        client.ok("add_source", {"name": "Phase3 Test Pattern", "kind": "test"})
        client.ok("set_active_scene", {"name": "Phase3 Test Pattern"})
        client.ok("set_recording_settings", {
            "width": 640, "height": 360, "fps": 30, "codec": "h264",
            "bitrate_mode": "quality", "destination": out})
        # Wait for the test-pattern capture path to accept recording.
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=True, apps=True, mic=False)

        # ------------------------------------------------ desktop audio capture
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=True, apps=False, mic=False)
        client.ok("set_recording_audio_mix", {"apps_enabled": False, "desktop_enabled": True})
        path = record(client, 2.2, "desktop-only")
        streams_info = audio_streams(path)
        check(len(streams_info) == 1, "test 3: desktop-only recording creates one audio track")
        rms, amps = analysis(decode_audio(path), 0.3, 0.8)
        print("INFO desktop amps", amps, "rms", rms)
        check(present(amps["Roblox"]) and present(amps["Discord"]),
              "test 3: desktop monitor capture contains real PipeWire application audio")

        # ------------------------------------- include selected application audio
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=True, mic=False)
        set_routing_for_apps(client, {"Roblox"}, {"Roblox"})
        client.ok("set_recording_audio_mix", {
            "apps_enabled": True, "apps_muted": False, "apps_volume": 1.0,
            "app_mode": "include_selected"})
        # Reapply simultaneous app state after setting mode (the helper uses
        # set_application_audio which keeps each profile independent).
        set_routing_for_apps(client, {"Roblox"}, {"Roblox"})
        path = record(client, 2.2, "include-roblox")
        rms, amps = analysis(decode_audio(path), 0.3, 0.8)
        print("INFO include Roblox amps", amps, "rms", rms)
        check(present(amps["Roblox"]) and absent(amps["Discord"]) and absent(amps["Browser"]),
              "test 4/5: individual application capture includes only selected Roblox audio")

        # ------------------------------------- exclude selected recording audio
        configure_app_track_recording(client, app_mode="exclude_selected",
                                      desktop=False, apps=True, mic=False)
        client.ok("set_audio_exclusions", {"profile": "recording", "excluded": ["Discord"]})
        check(mix_nodes(client, "recording")["mode"] == "exclude_selected",
              "test 6: set_audio_exclusions switches the recording mix to exclude mode")
        path = record(client, 2.2, "exclude-discord")
        rms, amps = analysis(decode_audio(path), 0.3, 0.8)
        print("INFO exclude Discord amps", amps, "rms", rms)
        check(present(amps["Roblox"]) and absent(amps["Discord"]) and present(amps["Browser"]),
              "test 6: exclusion removes Discord while keeping Roblox and Browser in the recording")

        # ---------------------------------- independent streaming mix routing
        configure_streaming(client, "include_selected")
        set_routing_for_apps(client, {"Roblox"}, {"Discord"},
                             volume_rec={"Roblox": 1.0}, volume_stream={"Discord": 1.0})
        # Keep only Discord playing: recording excludes it, streaming includes it.
        for app in ("Roblox", "Browser"):
            streams[app].stop()
        wait_until(lambda: app_row(client, "Discord") is not None, 8, what="Discord stream")
        wait_level(client, "recording_track_levels", lambda a: len(a) > 0 and a[0] < 0.01,
                   timeout=6, what="recording silence for Discord")
        wait_level(client, "streaming_track_levels", lambda a: len(a) > 0 and a[0] > 0.02,
                   timeout=6, what="streaming Discord level")
        check(True, "test 7/8/9: streaming includes Discord while the recording mix excludes it")

        # Start Roblox only: recording includes it, streaming include-selected excludes it.
        streams["Discord"].stop()
        streams["Roblox"] = ToneStream("Roblox", sink)
        streams["Roblox"].start()
        wait_until(lambda: app_row(client, "Roblox") is not None, 8, what="Roblox restart")
        wait_level(client, "recording_track_levels", lambda a: len(a) > 0 and a[0] > 0.02,
                   timeout=6, what="recording Roblox level")
        wait_level(client, "streaming_track_levels", lambda a: len(a) > 0 and a[0] < 0.01,
                   timeout=6, what="streaming silence for excluded Roblox")

        # Streaming exclude-selected mode.
        configure_streaming(client, "exclude_selected")
        client.ok("set_audio_exclusions", {"profile": "streaming", "excluded": ["Roblox"]})
        wait_level(client, "streaming_track_levels", lambda a: len(a) > 0 and a[0] < 0.01,
                   timeout=6, what="streaming excluded Roblox silence")
        check(mix_nodes(client, "recording")["mode"] != mix_nodes(client, "streaming")["mode"]
              or app_row(client, "Roblox")["streaming"]["enabled"] is False,
              "test 7/8: streaming include/exclude settings never share recording exclusions")

        # Restore all three streams.
        for app in APPS:
            if not streams.get(app) or not streams[app].proc:
                streams[app] = ToneStream(app, sink)
                streams[app].start()
        wait_until(lambda: all(app_row(client, app) for app in APPS), timeout=12,
                   what="all application streams")

        # ------------------------------------------ independent volume/mute
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=True, mic=False)
        configure_streaming(client, "include_selected")
        set_routing_for_apps(client, {"Roblox"}, {"Roblox"},
                             volume_rec={"Roblox": 1.0}, volume_stream={"Roblox": 0.25})
        wait_level(client, "recording_track_levels", lambda a: len(a) > 0 and a[0] > 0.02,
                   timeout=6, what="recording Roblox level")
        wait_level(client, "streaming_track_levels", lambda a: len(a) > 0 and 0.003 < a[0] < 0.12,
                   timeout=6, what="streaming Roblox reduced level")
        rv = levels(client)["recording_track_levels"][0]
        sv = levels(client)["streaming_track_levels"][0]
        print("INFO independent levels rec", rv, "stream", sv)
        check(rv > sv * 1.8 and sv > 0,
              "test 9: the same source has independent recording and streaming gains")
        check(app_row(client, "Roblox")["recording"]["volume"] == 1.0
              and app_row(client, "Roblox")["streaming"]["volume"] == 0.25,
              "test 9: application volume values are stored independently per mix")
        # Leaving streaming volume at 0.25 and testing mute independence:
        client.ok("set_application_mute", {"app": "Roblox", "profile": "recording",
                                            "muted": True})
        wait_level(client, "recording_track_levels", lambda a: len(a) > 0 and a[0] < 0.01,
                   timeout=6, what="muted recording bus")
        wait_level(client, "streaming_track_levels", lambda a: len(a) > 0 and a[0] > 0.003,
                   timeout=6, what="streaming stays unmuted")
        client.ok("set_application_mute", {"app": "Roblox", "profile": "recording",
                                            "muted": False})
        check(True, "test 9: muting Roblox in recording leaves its streaming mix audible")

        # ------------------------------------------ per-app volume and mute
        for app in ("Discord", "Browser"):
            streams[app].stop()
        wait_until(lambda: app_row(client, "Discord") is None, timeout=8,
                   what="Discord stream to stop")
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=True, mic=False)
        set_routing_for_apps(client, {"Roblox"}, {"Roblox"})
        client.ok("set_recording_audio_mix", {"apps_enabled": True, "apps_muted": False})
        client.ok("set_application_volume", {"app": "Roblox", "profile": "recording",
                                              "volume": 1.0})
        path_full = record(client, 2.0, "roblox-volume-100")
        rms_full, _ = analysis(decode_audio(path_full), 0.3, 0.8)
        client.ok("set_application_volume", {"app": "Roblox", "profile": "recording",
                                              "volume": 0.25})
        path_quiet = record(client, 2.0, "roblox-volume-25")
        rms_quiet, _ = analysis(decode_audio(path_quiet), 0.3, 0.8)
        ratio = rms_quiet / max(rms_full, 1e-9)
        print("INFO volume ratio", ratio, "rms", rms_full, rms_quiet)
        check(0.16 < ratio < 0.36,
              "test 10: changing application volume changes the recorded audio amplitude")
        client.ok("set_application_volume", {"app": "Roblox", "profile": "recording",
                                              "volume": 1.0})

        # mute individual application: unmute state false keeps it silent in the file
        streams["Discord"].start()
        wait_until(lambda: app_row(client, "Discord") is not None, timeout=8,
                   what="Discord restart")
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=True, mic=False)
        set_routing_for_apps(client, {"Roblox", "Discord"}, {"Roblox"})
        client.ok("set_application_mute", {"app": "Discord", "profile": "recording",
                                            "muted": True})
        path_mute = record(client, 2.0, "discord-muted")
        rms, amps = analysis(decode_audio(path_mute), 0.3, 0.8)
        print("INFO muted Discord amps", amps)
        check(present(amps["Roblox"]) and absent(amps["Discord"]),
              "test 11: muting an individual included application removes it from the recording")
        client.ok("set_application_mute", {"app": "Discord", "profile": "recording",
                                            "muted": False})

        # ------------------------------------------ live routing while recording
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=True, mic=False)
        set_routing_for_apps(client, {"Roblox", "Discord"}, {"Roblox"})
        client.ok("set_application_mute", {"app": "Discord", "profile": "recording",
                                            "muted": True})
        client.ok("start_recording")
        wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                   what="live recording to start")
        live_path = wait_until(lambda: client.ok("get_recording_status").get("path"), timeout=15,
                               what="live recording path")
        time.sleep(1.3)
        status_before = client.ok("get_recording_status")
        client.ok("set_application_mute", {"app": "Discord", "profile": "recording",
                                            "muted": False})
        time.sleep(1.6)
        status_after = client.ok("get_recording_status")
        check(status_before.get("active") and status_after.get("active")
              and status_after.get("path") == status_before.get("path"),
              "test 19: unmuting Discord while recording keeps the recorder running")
        check(any(n.get("method") == "notifications/resources/updated"
                  for n in client.notifications),
              "MCP resource update notifications are sent for audio changes")
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="live recording to stop")
        time.sleep(0.4)
        samples = decode_audio(live_path)
        total = len(samples) / 2 / RATE
        _, first = analysis(samples, 0.4, 0.6)
        _, last = analysis(samples, max(0.4, total - 0.9), 0.6)
        print("INFO live first", first, "last", last)
        check(present(first["Roblox"]) and absent(first["Discord"])
              and present(last["Roblox"]) and present(last["Discord"]),
              "test 11/19: a live unmute changes the current recording without a restart")

        # ------------------------------------------------------------- multitrack
        streams["Browser"].start()
        wait_until(lambda: app_row(client, "Browser") is not None, timeout=8,
                   what="Browser restart")
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=True, mic=False)
        set_routing_for_apps(client, {"Roblox", "Discord", "Browser"},
                             {"Roblox", "Discord", "Browser"})
        set_track_config(client, [
            {"name": "Game Audio", "enabled": True, "volume": 1.0, "muted": False,
             "desktop": False, "mic": False, "apps": False, "app_names": ["Roblox"]},
            {"name": "Voice Chat", "enabled": True, "volume": 0.8, "muted": False,
             "desktop": False, "mic": False, "apps": False, "app_names": ["Discord"]},
            {"name": "Browser Audio", "enabled": True, "volume": 1.0, "muted": False,
             "desktop": False, "mic": False, "apps": False, "app_names": ["Browser"]},
        ], count=3)
        info = client.ok("get_audio_tracks")
        check(info["track_count"] == 3 and len(info["tracks"]) == 3,
              "test 15: get_audio_tracks reports three configured tracks")
        path_mt = record(client, 2.8, "multitrack")
        streams_info = audio_streams(path_mt)
        titles = [s.get("tags", {}).get("title", "") for s in streams_info]
        print("INFO multitrack streams", [(s.get("codec_name"), s.get("sample_rate"),
                                           s.get("channels"), t) for s, t in zip(streams_info, titles)])
        check(len(streams_info) == 3, "test 15: MKV contains three separate audio tracks")
        check(titles == ["Game Audio", "Voice Chat", "Browser Audio"],
              "test 15: track names are written as MKV stream titles")
        for idx, app in enumerate(("Roblox", "Discord", "Browser")):
            _, amps = analysis(decode_audio(path_mt, idx), 0.3, 0.8)
            others = [a for a in APPS if a != app]
            check(present(amps[app]) and all(absent(amps[o]) for o in others),
                  f"test 15: track {idx + 1} carries only {app} audio")
        vspan = span(path_mt, "v:0")
        aspan = [span(path_mt, f"a:{i}") for i in range(3)]
        print("INFO sync spans", vspan, aspan)
        check(vspan > 1.5 and all(abs(a - vspan) < 0.35 for a in aspan),
              "test 16: all multiplexed audio tracks stay synchronized with the video")
        check(audio_streams(path_mt)[0].get("sample_rate") == "48000"
              and audio_streams(path_mt)[0].get("channels") == 2
              and audio_streams(path_mt)[0].get("codec_name") == "aac",
              "audio quality defaults are 48 kHz stereo AAC")

        # Muted track is still present but silent; disabled track is omitted.
        set_track_config(client, [
            {"name": "Game Audio", "enabled": True, "volume": 1.0, "muted": False,
             "desktop": False, "mic": False, "apps": False, "app_names": ["Roblox"]},
            {"name": "Voice Chat", "enabled": True, "volume": 0.8, "muted": True,
             "desktop": False, "mic": False, "apps": False, "app_names": ["Discord"]},
            {"name": "Browser Audio", "enabled": False, "volume": 1.0, "muted": False,
             "desktop": False, "mic": False, "apps": False, "app_names": ["Browser"]},
        ], count=3)
        path_trackflags = record(client, 1.8, "track-mute-disable")
        streams_info = audio_streams(path_trackflags)
        check(len(streams_info) == 2,
              "test 15: disabled tracks are not written to the MKV container")
        rms_muted, amps_muted = analysis(decode_audio(path_trackflags, 1), 0.3, 0.6)
        rms_game, amps_game = analysis(decode_audio(path_trackflags, 0), 0.3, 0.6)
        print("INFO track flags", rms_game, amps_game, rms_muted, amps_muted)
        check(present(amps_game["Roblox"]) and rms_muted < 0.01,
              "test 15: an enabled but muted track is silent while other tracks continue")

        # --------------------------------------------- audio quality in real files
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=True, mic=False)
        set_track_config(client, one_track())
        # Invalid Opus + 44.1 kHz must be refused, not silently applied.
        before_quality = mix_nodes(client, "recording")["quality"]
        err = client.error("set_recording_audio_mix", {
            "audio_codec": "opus", "audio_sample_rate": 44100}, "invalid_argument")
        check("Opus" in err.get("message", ""),
              "audio quality validation refuses Opus at 44.1 kHz")
        check(mix_nodes(client, "recording")["quality"] == before_quality,
              "a rejected audio quality change leaves the previous quality in place")
        client.ok("set_recording_audio_mix", {
            "audio_codec": "opus", "audio_sample_rate": 48000,
            "audio_channels": 2, "audio_bitrate_kbps": 96})
        path_opus = record(client, 1.8, "opus")
        st = audio_streams(path_opus)[0]
        print("INFO opus stream", {k: st.get(k) for k in ("codec_name", "sample_rate", "channels")})
        check(st.get("codec_name") == "opus" and st.get("sample_rate") == "48000"
              and st.get("channels") == 2,
              "audio quality Opus recording writes a real 48 kHz Opus stream in MKV")
        client.ok("set_recording_audio_mix", {
            "audio_codec": "aac", "audio_sample_rate": 44100,
            "audio_channels": 1, "audio_bitrate_kbps": 128})
        path_aac = record(client, 1.8, "aac-441-mono")
        st = audio_streams(path_aac)[0]
        print("INFO aac stream", {k: st.get(k) for k in ("codec_name", "sample_rate", "channels")})
        check(st.get("codec_name") == "aac" and st.get("sample_rate") == "44100"
              and st.get("channels") == 1,
              "audio quality AAC recording writes 44.1 kHz mono")
        client.ok("set_recording_audio_mix", {
            "audio_codec": "aac", "audio_sample_rate": 48000,
            "audio_channels": 2, "audio_bitrate_kbps": 192})

        # ------------------------------------------------ microphone settings
        mic = VirtualMic(mic_name)
        mic.start()
        wait_for(lambda: mic_name in subprocess.check_output(["pactl", "list", "short", "sources"], text=True),
                 8, 0.2, "virtual mic in PipeWire")
        client.ok("refresh_audio_devices")
        mic_devices = client.ok("list_audio_devices")["microphones"]
        real_mics = [d["value"] for d in mic_devices if d["value"] != mic_name]
        check(len(real_mics) >= 1 and any(d["value"] == mic_name for d in mic_devices),
              "test 1: input device list contains microphones including the test source")
        client.ok("set_audio_input_device", {"device": mic_name, "profile": "recording"})
        client.ok("set_microphone_settings", {
            "profile": "recording", "device": mic_name, "enabled": True, "muted": False,
            "volume": 0.8, "gain_db": 6.0, "noise_suppression": True,
            "noise_gate_enabled": True, "noise_gate_threshold_db": -40.0,
            "compressor_enabled": True, "compressor_threshold_db": -20.0,
            "compressor_ratio": 4.0, "channel": "left", "monitor": False})
        mic_rec = client.ok("get_microphone_settings", {"profile": "recording"})["recording"]
        check(mic_rec["mic_node"] == mic_name and mic_rec["mic_gain_db"] == 6.0
              and mic_rec["mic_noise_suppression"] is True
              and mic_rec["mic_noise_gate_enabled"] is True
              and mic_rec["mic_compressor_enabled"] is True
              and mic_rec["mic_channel"] == "left",
              "test 12: set_microphone_settings stores real processing settings")
        mic_stream = client.ok("get_microphone_settings", {"profile": "streaming"})["streaming"]
        check(mic_stream["mic_gain_db"] != 6.0,
              "test 12: recording microphone processing stays independent from streaming")
        client.ok("set_microphone_mute", {"profile": "recording", "muted": True})
        check(client.ok("get_microphone_settings", {"profile": "recording"})["recording"]["mic_muted"]
              and not client.ok("get_microphone_settings", {"profile": "streaming"})["streaming"]["mic_muted"],
              "set_microphone_mute changes only the requested mix")
        client.ok("set_microphone_mute", {"profile": "recording", "muted": False})
        client.ok("set_microphone_gain", {"profile": "streaming", "gain_db": -3.0})
        check(client.ok("get_microphone_settings", {"profile": "streaming"})["streaming"]["mic_gain_db"] == -3.0,
              "set_microphone_gain changes only the streaming mic gain")
        # Switch microphones: recording uses the virtual mic, streaming another.
        client.ok("set_audio_input_device", {"device": real_mics[0], "profile": "streaming"})
        check(client.ok("get_microphone_settings")["streaming"]["mic_node"] == real_mics[0]
              and client.ok("get_microphone_settings")["recording"]["mic_node"] == mic_name,
              "test 12: microphones switch independently per mix")
        # engine capture channel for the virtual mic opens.
        def mic_channel_open():
            keys = client.ok("get_audio_levels").get("channels", [])
            return ("mic:" + mic_name) in keys
        wait_for(lambda: mic_channel_open() or None, 8, 0.2, "recording mic capture channel")

        # test 13: microphone disconnection while recording.
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=False, mic=True)
        client.ok("start_recording")
        wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                   what="mic test recording")
        time.sleep(0.8)
        mic.stop()
        warn = wait_for(lambda: (lambda w: w if mic_name in w else None)(
            client.ok("get_audio_status").get("warning", "")), 10, 0.2, "microphone warning")
        check("disconnected" in warn.lower(), "test 13: microphone disconnect raises a clear warning")
        check(client.ok("get_recording_status").get("active"),
              "test 13: recording continues after the microphone disconnects")
        client.ok("set_audio_input_device", {"device": real_mics[0], "profile": "recording"})
        client.ok("set_microphone_settings", {
            "profile": "recording", "device": real_mics[0], "enabled": True,
            "noise_suppression": False, "noise_gate_enabled": False,
            "compressor_enabled": False, "channel": "stereo", "gain_db": 0.0,
            "volume": 1.0})
        wait_for(lambda: mic_name not in client.ok("get_audio_status").get("warning", ""), 8, 0.2,
                 "warning to clear after selecting another microphone")
        check(client.ok("get_recording_status").get("active"),
              "test 13: recording stays active after selecting another microphone")
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="mic test stop")

        # ------------------------------------------------- persistence / restart
        # Set distinctive routing state, including offline saved preferences.
        configure_app_track_recording(client, app_mode="include_selected",
                                      desktop=False, apps=True, mic=False)
        configure_streaming(client, "exclude_selected")
        client.ok("set_audio_exclusions", {"profile": "streaming", "excluded": ["Discord"]})
        set_routing_for_apps(client, {"Roblox", "Discord"}, {"Roblox"},
                             volume_rec={"Roblox": 0.75, "Discord": 0.4},
                             volume_stream={"Roblox": 1.25})
        set_track_config(client, [
            {"name": "Persisted Game", "enabled": True, "volume": 1.0, "muted": False,
             "desktop": False, "mic": False, "apps": False, "app_names": ["Roblox"]},
            {"name": "Persisted Voice", "enabled": True, "volume": 0.8, "muted": False,
             "desktop": False, "mic": False, "apps": False, "app_names": ["Discord"]},
        ], count=2)
        client.ok("set_recording_audio_mix", {
            "app_mode": "include_selected", "audio_codec": "aac",
            "audio_sample_rate": 48000, "audio_channels": 2, "audio_bitrate_kbps": 192})

        # Track tool coverage: create, assign and delete an extra track.
        created = client.ok("create_audio_track", {"name": "Temporary Track"})
        temp_idx = created["index"]
        client.ok("assign_audio_source_to_track", {
            "index": temp_idx, "source": "application", "app": "Roblox", "enabled": True})
        client.ok("assign_audio_source_to_track", {
            "index": temp_idx, "source": "desktop", "enabled": True})
        tracks_now = client.ok("get_audio_tracks")
        check(any(t["name"] == "Temporary Track" and t["desktop"] and "Roblox" in t["app_names"]
                  for t in tracks_now["tracks"]),
              "assign_audio_source_to_track and create_audio_track update real track data")
        client.ok("delete_audio_track", {"index": temp_idx})
        check(client.ok("get_audio_tracks")["track_count"] == 2,
              "delete_audio_track removes the requested track")

        # Exercise source and mixer tools directly.
        client.ok("set_audio_source_volume", {"source": "desktop", "profile": "recording",
                                               "volume": 0.9})
        client.ok("set_audio_source_enabled", {"source": "desktop", "profile": "recording",
                                                "enabled": False})
        client.ok("set_audio_source_volume", {"source": "apps", "profile": "recording",
                                               "volume": 1.0})
        client.ok("set_audio_source_enabled", {"source": "mic", "profile": "streaming",
                                                "enabled": False})
        client.ok("set_streaming_audio_mix", {"apps_muted": False,
                                               "mic_muted": False})
        client.ok("set_recording_audio_mix", {"apps_muted": False})
        client.ok("set_application_volume", {"app": "Roblox", "profile": "streaming",
                                              "volume": 1.25})
        client.ok("set_application_volume", {"app": "Roblox", "profile": "recording",
                                              "volume": 0.75})
        client.ok("set_application_audio", {"app": "Discord", "profile": "streaming",
                                             "muted": True})
        client.ok("set_application_audio", {"app": "Discord", "profile": "streaming",
                                             "muted": False})
        client.ok("set_application_mute", {"app": "Discord", "profile": "recording",
                                            "muted": False})
        # Ensure Discord volume is saved again after helper updates.
        client.ok("set_application_volume", {"app": "Discord", "profile": "recording",
                                              "volume": 0.4})
        client.ok("set_application_volume", {"app": "Roblox", "profile": "recording",
                                              "volume": 0.75})
        # Leave a specific saved enabled state: include selected recording has
        # Roblox and Discord enabled, Browser excluded; streaming excludes Discord.
        client.ok("set_application_audio", {"app": "Roblox", "profile": "recording",
                                             "enabled": True})
        client.ok("set_application_audio", {"app": "Discord", "profile": "recording",
                                             "enabled": True})
        client.ok("set_application_audio", {"app": "Browser", "profile": "recording",
                                             "enabled": False})
        client.ok("set_application_audio", {"app": "Roblox", "profile": "streaming",
                                             "enabled": True})
        # Verify all tools and resources before the restart.
        for tool in ("get_recording_audio_mix", "get_streaming_audio_mix",
                     "get_audio_tracks", "get_microphone_settings", "get_audio_status",
                     "get_audio_levels", "get_audio_routing", "get_audio_diagnostics",
                     "get_application_audio"):
            call = {"app": "Roblox"} if tool == "get_application_audio" else {}
            data = client.ok(tool, call)
            check(isinstance(data, dict) and len(data) > 0, f"MCP tool {tool} returns structured data")
        diag = client.ok("get_audio_diagnostics", {"app": "Roblox"})
        check("microphone" in diag and "application_modes" in diag,
              "get_audio_diagnostics reports microphone checks and both application modes")
        if "applications" in diag:
            check(True, "diagnostics include application details")
        resources = client.request("resources/list")["result"]["resources"]
        uris = {r["uri"] for r in resources}
        audio_uris = {"audio://devices", "audio://applications", "audio://recording-mix",
                      "audio://streaming-mix", "audio://microphone", "audio://tracks",
                      "audio://status", "audio://routing"}
        check(audio_uris <= uris, "all eight audio:// MCP resources are published")
        for uri in sorted(audio_uris):
            res = client.request("resources/read", {"uri": uri})["result"]["contents"][0]
            parsed = json.loads(res["text"])
            check(res["mimeType"] == "application/json" and isinstance(parsed, dict) and len(parsed) > 0,
                  f"MCP resource {uri} returns live JSON configuration")
        check(client.ok("refresh_audio_devices")["refreshed"] is True,
              "refresh_audio_devices refreshes PipeWire state")

        # Stop synthetic apps; their saved routing must remain visible offline.
        for app in list(streams):
            streams[app].stop()
        wait_for(lambda: all(not r.get("live") for r in client.ok("list_audio_applications")["applications"]
                             if r["app"] in APPS),
                 10, 0.2, "applications to go offline")
        offline = client.ok("list_audio_applications")["applications"]
        rob_off = next((r for r in offline if r["app"] == "Roblox" and not r["live"]), None)
        check(rob_off is not None and rob_off["recording"]["enabled"] is True
              and rob_off["recording"]["volume"] == 0.75,
              "offline applications remain manageable with saved routing")
        saved_before = {
            "rec": client.ok("get_recording_audio_mix"),
            "stream": client.ok("get_streaming_audio_mix"),
            "tracks": client.ok("get_audio_tracks")}
        time.sleep(0.8)
        client.close()
        client = None

        # Restart the application with the same config directory.
        client = Client(binary, ["--permissions", "full", "--trusted"], env)
        init_client(client)
        wait_caps(client)
        wait_for(lambda: client.ok("list_audio_devices")["outputs"], 15, 0.2, "devices after restart")
        rec_after = client.ok("get_recording_audio_mix")
        stream_after = client.ok("get_streaming_audio_mix")
        tracks_after = client.ok("get_audio_tracks")
        print("INFO restored modes", rec_after["mode"], stream_after["mode"])
        check(rec_after["mode"] == "include_selected" and stream_after["mode"] == "exclude_selected",
              "test 17: independent recording/streaming routing modes persist after restart")
        check(stream_after["desktop"]["sink"] == sink,
              "test 17: selected capture output persists after restart")
        check(tracks_after["track_count"] == 2
              and tracks_after["tracks"][0]["name"] == "Persisted Game"
              and tracks_after["tracks"][0]["app_names"] == ["Roblox"]
              and tracks_after["tracks"][1]["name"] == "Persisted Voice"
              and tracks_after["tracks"][1]["app_names"] == ["Discord"],
              "test 17: track names, count and per-app assignments persist")
        r_apps = {a["app"]: a for a in rec_after["included_applications"]}
        s_apps = {a["app"]: a for a in stream_after["included_applications"]}
        check(r_apps["Roblox"]["volume"] == 0.75 and r_apps["Roblox"]["enabled"] is True
              and r_apps["Discord"]["enabled"] is True
              and r_apps["Discord"]["volume"] == 0.4
              and r_apps["Browser"]["enabled"] is False,
              "test 17: per-application recording routing persists")
        check(s_apps["Discord"]["enabled"] is False and s_apps["Discord"]["muted"] is False
              and s_apps["Roblox"]["enabled"] is True and s_apps["Roblox"]["volume"] == 1.25,
              "test 17: separate streaming routing persists without sharing recording exclusions")
        mic_after = client.ok("get_microphone_settings")
        check(mic_after["recording"]["mic_node"] == real_mics[0],
              "test 17: selected microphone persists after restart")
        check(client.ok("get_audio_settings")["recording"]["audio_codec"] == "aac",
              "test 17: audio quality persists after restart")

        # Reopen applications with new node names and PIDs: saved routing returns.
        streams["Roblox"] = ToneStream("Roblox", sink, node_name="RobloxRestarted")
        streams["Roblox"].start()
        wait_for(lambda: app_row(client, "Roblox") is not None, 12, 0.2,
                 "restarted Roblox application stream")
        client.ok("refresh_audio_devices")
        rows = client.ok("list_audio_applications")["applications"]
        rr = next(r for r in rows if r["app"] == "Roblox" and r["live"])
        print("INFO restarted Roblox row", {k: rr.get(k) for k in ("node", "app_id", "recording", "streaming")})
        check(rr["node"] == "RobloxRestarted" and rr["recording"]["enabled"] is True
              and rr["recording"]["volume"] == 0.75
              and rr["streaming"]["enabled"] is True and rr["streaming"]["volume"] == 1.25,
              "test 18: routing preferences return for a restarted application with a new node")
        # A real engine channel opens and both buses receive the saved gains.
        wait_for(lambda: ("app:RobloxRestarted#" in " ".join(
            client.ok("get_audio_levels").get("channels", []))) or None,
            8, 0.2, "restarted application capture channel")
        wait_level(client, "recording_track_levels", lambda a: len(a) > 0 and a[0] > 0.01,
                   timeout=6, what="recording level after app reopen")
        check(True, "test 18: reopened application audio reaches the recording mix")
        # Do not leave synthetic streams running.
        streams["Roblox"].stop()
        wait_for(lambda: app_row(client, "Roblox", live=False) is not None, 8, 0.2,
                 "Roblox offline saved row")

        # ------------------------------------------- output/headset disconnect
        create_sink(sink2)
        created_sink2 = True
        client.ok("refresh_audio_devices")
        wait_for(lambda: any(o["value"] == sink2 for o in client.ok("list_audio_devices")["outputs"]),
                 8, 0.2, "new output device to appear")
        client.ok("set_audio_output_device", {"device": sink2, "profile": "recording"})
        client.ok("set_recording_audio_mix", {"desktop_enabled": True, "apps_enabled": False})
        set_track_config(client, one_track(apps=False, desktop=True, mic=False))
        client.ok("start_recording")
        wait_until(lambda: client.ok("get_recording_status").get("active"), timeout=20,
                   what="disconnect recording")
        time.sleep(0.8)
        destroy_node(sink2)
        created_sink2 = False
        warn = wait_for(lambda: (lambda w: w if sink2 in w else None)(
            client.ok("get_audio_status").get("warning", "")), 10, 0.2, "output disconnect warning")
        check("disconnected" in warn.lower(),
              "test 14: headset/output disconnection raises a clear warning")
        check(client.ok("get_recording_status").get("active"),
              "test 14: recording continues when an output device disconnects")
        other_outputs = [o["value"] for o in client.ok("list_audio_devices")["outputs"]
                         if o["value"] != sink2]
        client.ok("set_audio_output_device", {"device": other_outputs[0], "profile": "recording"})
        wait_for(lambda: sink2 not in client.ok("get_audio_status").get("warning", ""), 8, 0.2,
                 "output warning to clear after selecting another output")
        check(client.ok("get_recording_status").get("active"),
              "test 14: recording stays active after selecting another output")
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="disconnect test stop")

        # test 20: real streaming-audio mix bus check while streaming is
        # unavailable without an RTMP server.  Start a second synthetic app
        # stream and verify the independent streaming bus produces live audio.
        streams["Roblox"] = ToneStream("Roblox", sink)
        streams["Roblox"].start()
        wait_for(lambda: app_row(client, "Roblox") is not None, 10, 0.2, "Roblox for stream bus")
        client.ok("set_streaming_audio_mix", {
            "desktop_enabled": False, "apps_enabled": True, "mic_enabled": False,
            "app_mode": "include_selected", "apps_muted": False})
        client.ok("set_application_audio", {"app": "Roblox", "profile": "streaming",
                                             "enabled": True, "volume": 1.0})
        wait_level(client, "streaming_track_levels", lambda a: len(a) > 0 and a[0] > 0.02,
                   timeout=6, what="live streaming mix audio")
        lv = levels(client)
        check(len(lv["streaming_track_levels"]) >= 1
              and any(v > 0.02 for v in lv["streaming_track_levels"]),
              "test 20: the independent streaming audio mixer captures live PipeWire app audio "
              "(RTMP network publish not exercised without an RTMP server)")

        # Verify no unexpected default-output change happened during the test.
        check(subprocess.check_output(["pactl", "get-default-sink"], text=True).strip()
              == default_output_before,
              "system default output stayed unchanged through all audio tests")

        print("ALL PHASE 3 AUDIO INTEGRATION TESTS PASSED")
        return 0
    finally:
        for app, stream in streams.items():
            try:
                stream.stop()
            except Exception:
                pass
        if mic:
            try:
                mic.stop()
            except Exception:
                pass
        if client:
            stderr = client.close()
            if os.environ.get("NEBULA_MCP_TEST_VERBOSE") and stderr:
                sys.stderr.write(stderr[-3000:])
        if created_sink2:
            destroy_node(sink2)
        if created_sink:
            destroy_node(sink)
        if args.keep:
            print("kept", root)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    try:
        sys.exit(main() or 0)
    except Exception as exc:
        print("FAIL", exc, file=sys.stderr)
        traceback.print_exc()
        sys.exit(1)
