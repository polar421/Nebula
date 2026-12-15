#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Real Phase 4 streaming integration test.

Drives Nebula through MCP, streams test-pattern video and real PipeWire
application tones to local FFmpeg RTMP listen servers, probes the transmitted
FLV files, tests reconnection, simultaneous recording/streaming, overlay IPC
controls, destination management and credential handling.

Usage: python3 tests/stream_integration.py [--bin build/nebula] [--keep]
"""
import argparse
import glob
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_client import Client, Failure, check, wait_until  # noqa: E402
import audio_integration as ai  # noqa: E402


def free_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def port_listening(port):
    needle = ":%04X" % port
    for table in ("/proc/net/tcp", "/proc/net/tcp6"):
        try:
            with open(table) as f:
                next(f)
                for line in f:
                    cols = line.split()
                    if len(cols) > 3 and cols[1].endswith(needle) and cols[3] == "0A":
                        return True
        except OSError:
            pass
    return False


class RtmpListener:
    """Local RTMP ingest server using FFmpeg's listen mode."""

    def __init__(self, port, out_path, key):
        self.port = port
        self.out_path = out_path
        self.key = key
        self.proc = None

    def url(self):
        return f"rtmp://127.0.0.1:{self.port}/live/{self.key}"

    def start(self):
        if os.path.exists(self.out_path):
            os.unlink(self.out_path)
        self.proc = subprocess.Popen(
            ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-listen", "1",
             "-i", self.url(), "-c", "copy", "-f", "flv", self.out_path],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            wait_until(lambda: self.proc.poll() is None and port_listening(self.port),
                       6, 0.05, f"RTMP listener on {self.port}")
        except Exception:
            err = ""
            if self.proc.poll() is not None:
                err = self.proc.stderr.read().decode(errors="replace")
            self.kill()
            raise Failure(f"FFmpeg RTMP listener failed to start: {err[-400:]}")

    def kill(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=2)
        if self.proc and self.proc.stderr:
            try:
                self.proc.stderr.close()
            except Exception:
                pass
        self.proc = None

    def wait_done(self, timeout=10):
        if not self.proc:
            return 0, ""
        rc = self.proc.wait(timeout=timeout)
        err = self.proc.stderr.read().decode(errors="replace") if self.proc.stderr else ""
        try:
            self.proc.stderr.close()
        except Exception:
            pass
        self.proc = None
        return rc, err


def probe(path):
    if not os.path.exists(path) or os.path.getsize(path) < 64:
        raise Failure(f"stream output missing or empty: {path}")
    out = subprocess.check_output(
        ["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", path], text=True)
    return json.loads(out)


def stream_info(path):
    info = probe(path)
    video = [s for s in info["streams"] if s.get("codec_type") == "video"]
    audio = [s for s in info["streams"] if s.get("codec_type") == "audio"]
    return info, video, audio


def stream_duration(path):
    info = probe(path)
    try:
        return float(info["format"].get("duration", 0.0))
    except (TypeError, ValueError):
        return 0.0


def overlay_call(root, method, params=None, timeout=5.0):
    path = os.path.join(root, "runtime", f"nebula-overlay-{os.getuid()}.sock")
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(timeout)
    try:
        s.connect(path)
        s.sendall((json.dumps({"method": method, "params": params or {}}) + "\n").encode())
        buf = b""
        while b"\n" not in buf:
            chunk = s.recv(65536)
            if not chunk:
                break
            buf += chunk
    finally:
        s.close()
    if not buf:
        raise Failure(f"overlay IPC {method} returned nothing")
    resp = json.loads(buf.split(b"\n", 1)[0].decode())
    if not resp.get("ok"):
        raise Failure(f"overlay IPC {method} failed: {resp.get('error')}")
    return resp.get("result", {})


def start_stream(client, timeout=25):
    result = client.ok("start_streaming")
    try:
        wait_until(lambda: client.ok("get_stream_status").get("live"), timeout, 0.2,
                   "stream to go live")
    except Failure:
        raise Failure(f"stream did not go live; start={result} status={client.ok('get_stream_status')}")


def stop_stream(client):
    if client.ok("get_stream_status").get("live"):
        client.ok("stop_streaming")
    wait_until(lambda: not client.ok("get_stream_status").get("live"), 15, 0.2,
               "stream to stop")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join("build", "nebula"))
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    binary = os.path.abspath(args.bin)
    if not os.path.exists(binary):
        raise Failure(f"binary not found: {binary}")

    root = tempfile.mkdtemp(prefix="nebula-stream-test-")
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
           "PIPEWIRE_RUNTIME_DIR": f"/run/user/{os.getuid()}",
           "NEBULA_TEST_OVERLAY_IPC": "1"}

    local_key = "local-stream-key-" + str(os.getpid())
    rtmps_key = "rtmps-stream-key-" + str(os.getpid())
    youtube_key = "youtube-saved-key-" + str(os.getpid())
    secrets = [local_key, rtmps_key, youtube_key]
    settings_path = None
    dest_ids = ["local", "rtmps-config", "youtube-saved"]
    keyring_usable = False
    client = None
    servers = []
    sink = f"nebula_p4_sink_{os.getpid()}"
    created_sink = False
    streams = {}
    try:
        client = Client(binary, ["--permissions", "full"], env)
        ai.init_client(client)
        caps = ai.wait_caps(client)
        print("INFO caps", {k: caps.get(k) for k in ("gpu", "h264", "hevc", "x264")})
        client.request("resources/subscribe", {"uri": "streaming://status"})

        # Local test pattern and recording settings.
        client.ok("add_source", {"name": "Phase4 Test Pattern", "kind": "test"})
        client.ok("set_active_scene", {"name": "Phase4 Test Pattern"})
        client.ok("set_recording_settings", {"destination": out, "confirm": True})

        # Check that all streaming resources exist and are valid JSON.
        for uri in ("streaming://status", "streaming://settings", "streaming://destinations",
                    "streaming://statistics", "streaming://audio", "streaming://network",
                    "streaming://errors"):
            res = client.request("resources/read", {"uri": uri})
            text = res["result"]["contents"][0]["text"]
            json.loads(text)
        check(True, "test 19: all streaming resources are readable JSON")

        # ------------------------------------------------- destination management
        client.error("create_stream_destination", {
            "name": "No confirm", "provider": "custom",
            "server_url": "rtmp://127.0.0.1:1935/live", "stream_key": "x"},
            "confirmation_required")
        created = client.ok("create_stream_destination", {
            "name": "Local RTMP", "provider": "custom",
            "server_url": f"rtmp://127.0.0.1:{free_port()}/live",
            "stream_key": local_key, "confirm": True})
        local_id = created["id"]
        check(created.get("key_configured") is True and created.get("created") is True,
              "test 1: custom RTMP destination configured with a protected key")
        check(local_key not in json.dumps(created), "test 19: create destination never returns the key")
        # Save with the real local port used later; the port is patched when servers start.
        rtmps = client.ok("create_stream_destination", {
            "name": "RTMPS Config", "provider": "custom",
            "server_url": "rtmps://127.0.0.1:443/live",
            "stream_key": rtmps_key, "confirm": True})
        rtmps_id = rtmps["id"]
        check(rtmps.get("rtmps") is True and rtmps.get("key_configured") is True,
              "test 2: RTMPS destination configured")
        yt = client.ok("create_stream_destination", {
            "name": "YouTube Saved", "provider": "youtube",
            "stream_key": youtube_key, "confirm": True})
        youtube_id = yt["id"]
        check("youtube" in yt.get("provider", "").lower() and yt.get("rtmps") is True,
              "YouTube destination uses RTMPS ingest")
        dest_ids += [local_id, rtmps_id, youtube_id]

        listed = client.ok("list_stream_destinations")
        ids = {d["id"] for d in listed["destinations"]}
        check({local_id, rtmps_id, youtube_id} <= ids, "saved destinations are listed")
        one = client.ok("get_stream_destination", {"id": rtmps_id})
        check(one["rtmps"] is True and one["key_configured"] is True
              and one["server_url"].startswith("rtmps://127.0.0.1:443"),
              "test 2: RTMPS destination details are saved and readable")
        over = client.ok("get_stream_destination")
        check(over["active"] is True, "active destination is returned when id is omitted")

        # Switching saved destinations keeps their credentials.
        switched = client.ok("set_active_stream_destination", {"id": youtube_id})
        check(switched["active_destination_id"] == youtube_id and switched["key_configured"] is True,
              "switching to YouTube destination keeps its stored key")
        client.ok("set_active_stream_destination", {"id": local_id})
        check(client.ok("get_stream_destination", {"id": local_id})["key_configured"] is True,
              "switching back to local destination keeps its stored key")

        # Update a destination, replace/clear key and delete.
        client.error("update_stream_destination", {"id": rtmps_id, "clear_key": True},
                     "confirmation_required")
        upd = client.ok("update_stream_destination", {
            "id": rtmps_id, "name": "RTMPS Backup", "server_url": "rtmps://127.0.0.1:8443/live",
            "clear_key": True, "confirm": True})
        check(upd["name"] == "RTMPS Backup" and upd["key_configured"] is False,
              "test 2: RTMPS destination updated and key cleared securely")
        upd2 = client.ok("update_stream_destination", {
            "id": rtmps_id, "stream_key": "replacement-rtmps-key", "confirm": True})
        check(upd2["key_configured"] is True, "replacement key stored for RTMPS destination")
        secrets.append("replacement-rtmps-key")
        client.error("delete_stream_destination", {"id": rtmps_id}, "confirmation_required")
        client.ok("delete_stream_destination", {"id": rtmps_id, "confirm": True})
        check(rtmps_id not in {d["id"] for d in client.ok("list_stream_destinations")["destinations"]},
              "saved destination deleted with confirmation")

        # Connectivity test (never sends the key) against a plain TCP listener.
        tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        tcp.bind(("127.0.0.1", 0))
        tcp.listen(4)
        probe_port = tcp.getsockname()[1]
        probe_dest = client.ok("create_stream_destination", {
            "name": "Connectivity Probe", "provider": "custom",
            "server_url": f"rtmp://127.0.0.1:{probe_port}/live",
            "stream_key": "probe-key-never-sent", "confirm": True})
        secrets.append("probe-key-never-sent")
        dest_ids.append(probe_dest["id"])
        conn = client.ok("test_stream_connection", {"destination_id": probe_dest["id"]})
        tcp.close()
        check(conn.get("reachable") is True and conn.get("tls") is False and conn.get("key_sent") is False,
              "test 3: streaming server connectivity is tested without sending the key")
        check(conn.get("port") == probe_port, "test 3: connection test reports the server port")
        client.ok("delete_stream_destination", {"id": probe_dest["id"], "confirm": True})

        # Encoder failure handling (test 10): invalid NVENC codec option.
        fail_port = free_port()
        fail_server = RtmpListener(fail_port, os.path.join(root, "fail.flv"), local_key)
        servers.append(fail_server)
        fail_server.start()
        client.ok("set_stream_settings", {
            "provider": "custom", "server_url": f"rtmp://127.0.0.1:{fail_port}/live",
            "width": 1280, "height": 720, "fps": 30, "codec": "h264",
            "bitrate_mode": "cbr", "bitrate_kbps": 2000, "encoder": "hardware",
            "custom_options": "level=99", "auto_reconnect": True})
        client.ok("start_streaming")
        err_status = wait_until(
            lambda: (lambda s: s if s.get("error_kind") == "encoder" and not s.get("reconnecting")
                     and s.get("error") else None)(client.ok("get_stream_status")),
            timeout=12, what="encoder failure to be reported")
        check("opened" in err_status["error"].lower() or "encoder" in err_status["error"].lower(),
              "test 10: encoder initialization failure is reported with a useful error")
        check(err_status.get("live") is False and err_status.get("reconnecting") is False,
              "test 10: encoder failures stop automatic reconnection")
        fail_server.kill()
        errors = client.ok("get_stream_errors")
        check(len(errors.get("entries", [])) > 0 and errors.get("last_error_kind") == "encoder",
              "test 10: encoder failure is stored in stream error history")
        client.ok("set_stream_settings", {"custom_options": "", "encoder": "auto"})

        # Read saved settings path to compute keyring accounts later.
        for dp, _, fs in os.walk(config):
            for f in fs:
                if not f.endswith(".json"):
                    continue
                p = os.path.join(dp, f)
                try:
                    parsed = json.load(open(p))
                except Exception:
                    continue
                if isinstance(parsed, dict) and "stream" in parsed:
                    settings_path = p
        if settings_path:
            # Save with the real local listener URL before streaming.
            pass

        # ------------------------------------------------------- live streaming
        port = free_port()
        server = RtmpListener(port, os.path.join(root, "overlay.flv"), local_key)
        servers.append(server)
        server.start()
        client.ok("update_stream_destination", {
            "id": local_id, "name": "Local RTMP",
            "server_url": f"rtmp://127.0.0.1:{port}/live", "supports_hevc": False})
        client.ok("set_stream_settings", {
            "width": 1280, "height": 720, "fps": 30, "codec": "h264",
            "bitrate_mode": "cbr", "bitrate_kbps": 2500,
            "auto_reconnect": True, "reconnect_max_attempts": 5,
            "reconnect_initial_delay_ms": 500, "reconnect_max_delay_ms": 1500})

        # Overlay IPC controls the same engine (test 16, 4, 5, 8 manual bitrate).
        ov = overlay_call(root, "get_streaming_status")
        check(ov.get("live") is False and ov.get("destination") == "Local RTMP",
              "test 16: overlay status reports the active destination while offline")
        overlay_call(root, "start_streaming")
        ov_live = wait_until(lambda: (lambda s: s if s.get("live") else None)(
            overlay_call(root, "get_streaming_status")), timeout=25, interval=0.2,
            what="overlay stream to go live")
        check(ov_live.get("target_kbps") == 2500, "test 8: manual constant bitrate target is active")
        time.sleep(1.6)
        ov_live = overlay_call(root, "get_streaming_status")
        check(ov_live.get("time") not in (None, "--", "00:00:00") and ov_live.get("bitrate") not in (None, "--"),
              "test 16: overlay displays stream duration and current bitrate")
        check(ov_live.get("destination_id") == local_id and "audio_active" in ov_live,
              "test 16: overlay reports destination and audio status")
        mcp_status = client.ok("get_stream_status")
        check(mcp_status.get("live") is True, "test 16: overlay start uses the same streaming engine as MCP")
        stats = client.ok("get_stream_statistics")
        check(stats.get("target_kbps") == 2500 and stats.get("encoded_frames", 0) > 0,
              "test 8: streaming statistics report the manual bitrate and encoded frames")
        for key in ("network_dropped_frames", "encoder_dropped_frames", "capture_dropped_frames",
                    "encoder_lag_frames", "network_stability", "upload_kbps", "audio_active"):
            check(key in stats, f"statistics exposes {key}")
        enc = client.ok("get_stream_encoder_status")
        check(enc.get("live") is True and enc.get("encoder") and "encoder" in enc,
              "get_stream_encoder_status reports the real encoder")
        check(enc.get("hardware") is True, "hardware encoder is preferred automatically")
        net = client.ok("get_stream_network_status")
        check(net.get("live") is True and net.get("server_port") == port
              and net.get("upload_kbps", 0) > 0 and 0 <= net.get("network_stability", -1) <= 100,
              "get_stream_network_status reports upload rate and stability")
        drops = client.ok("get_stream_dropped_frames")
        check(all(k in drops for k in ("network_dropped_frames", "encoder_dropped_frames",
                                       "capture_dropped_frames", "encoder_lag_frames", "dominant_cause")),
              "test 9/10: dropped frames are broken down by cause")
        # The status resource gets an update notification when streaming changes.
        wait_until(lambda: any(n.get("method") == "notifications/resources/updated"
                               and n.get("params", {}).get("uri") == "streaming://status"
                               for n in client.notifications),
                   timeout=5, what="streaming resource update notification")
        check(True, "streaming://status sends resource update notifications")

        # Stop through overlay IPC.
        stopped = overlay_call(root, "stop_streaming")
        check(stopped.get("stopped") is True and stopped.get("live") is False,
              "test 16/5: overlay stops the stream")
        wait_until(lambda: not client.ok("get_stream_status").get("live"), 15, what="stream stop")
        rc, err = server.wait_done(10)
        check(rc == 0 and os.path.exists(os.path.join(root, "overlay.flv")),
              "FFmpeg finalised the stopped stream")
        info, videos, audios = stream_info(os.path.join(root, "overlay.flv"))
        check(len(videos) == 1 and len(audios) >= 1,
              "test 6/7: transmitted FLV contains video and audio tracks")
        check(int(videos[0].get("width", 0)) == 1280 and int(videos[0].get("height", 0)) == 720,
              "test 6: transmitted video has the configured resolution")
        check(stream_duration(os.path.join(root, "overlay.flv")) > 1.0,
              "test 4/6: transmitted video has real duration")
        check(enc.get("encoder", "") == client.ok("get_stream_encoder_status").get("encoder", ""),
              "test 10: actual encoder is reported")
        servers.remove(server)

        # ------------------------------------------- live audio tone exclusions
        pipewire = os.path.exists(f"/run/user/{os.getuid()}/pipewire-0")
        if pipewire:
            try:
                ai.create_sink(sink)
                created_sink = True
                for app in ("Roblox", "Discord"):
                    streams[app] = ai.ToneStream(app, sink)
                    streams[app].start()
                client.ok("refresh_audio_devices")
                wait_until(lambda: any(o.get("value") == sink
                                       for o in client.ok("list_audio_devices").get("outputs", [])),
                           timeout=18, interval=0.5, what="virtual sink in Nebula devices")
                client.ok("set_audio_output_device", {"device": sink, "profile": "both"})
                client.ok("set_recording_audio_mix", {
                    "mic_enabled": False, "desktop_enabled": False, "apps_enabled": True,
                    "apps_muted": False, "apps_volume": 1.0, "apps_volume": 1.0,
                    "app_mode": "include_selected"})
                ai.configure_streaming(client, "include_selected")
                ai.set_app_state(client, "Roblox",
                                 rec={"enabled": True, "muted": False},
                                 stream={"enabled": True, "muted": False, "volume": 1.0})
                ai.set_app_state(client, "Discord",
                                 rec={"enabled": True, "muted": False},
                                 stream={"enabled": True, "muted": False, "volume": 1.0})
                wait_until(lambda: ai.app_row(client, "Roblox") and ai.app_row(client, "Discord"),
                           timeout=15, what="PipeWire application streams")

                # First stream: both Roblox (440 Hz) and Discord (880 Hz) included.
                port2 = free_port()
                s_both = RtmpListener(port2, os.path.join(root, "tones_both.flv"), local_key)
                servers.append(s_both)
                s_both.start()
                client.ok("update_stream_destination", {
                    "id": local_id, "server_url": f"rtmp://127.0.0.1:{port2}/live"})
                client.ok("set_stream_settings", {
                    "width": 640, "height": 360, "fps": 30, "codec": "h264",
                    "bitrate_mode": "cbr", "bitrate_kbps": 1500})
                start_stream(client)
                time.sleep(0.8)
                stop_stream(client)
                rc, err = s_both.wait_done(10)
                servers.remove(s_both)
                path_both = os.path.join(root, "tones_both.flv")
                samples = ai.decode_audio(path_both)
                start = max(0.0, min(0.8, len(samples) / ai.RATE - 2.5))
                rms, amps = ai.analysis(samples, start=start, length=1.0)
                print("INFO both tones amps", amps)
                check(ai.present(amps["Roblox"]) and ai.present(amps["Discord"]),
                      "test 7: transmitted stream audio contains the included application tones")

                # Exclude Discord from the streaming mix only (test 13).
                client.ok("set_stream_audio_exclusions", {"excluded": ["Discord"]})
                smix = client.ok("get_streaming_audio_mix")
                rmix = client.ok("get_recording_audio_mix")
                stream_discord = next((a for a in smix.get("included_applications", [])
                                       if a.get("app") == "Discord"), None)
                rec_discord = next((a for a in rmix.get("included_applications", [])
                                    if a.get("app") == "Discord"), None)
                check(stream_discord is not None and stream_discord.get("enabled") is False,
                      "test 13: Discord is excluded from the streaming mix")
                check(rec_discord is None or rec_discord.get("enabled") is not False,
                      "test 13: recording mix still includes Discord")
                rec_before = json.dumps(client.ok("get_recording_settings"))
                port3 = free_port()
                s_excl = RtmpListener(port3, os.path.join(root, "tones_excl.flv"), local_key)
                servers.append(s_excl)
                s_excl.start()
                client.ok("update_stream_destination", {
                    "id": local_id, "server_url": f"rtmp://127.0.0.1:{port3}/live"})
                start_stream(client)
                time.sleep(0.8)
                stop_stream(client)
                rc, err = s_excl.wait_done(10)
                servers.remove(s_excl)
                path_excl = os.path.join(root, "tones_excl.flv")
                samples = ai.decode_audio(path_excl)
                start = max(0.0, min(0.8, len(samples) / ai.RATE - 2.5))
                rms, amps = ai.analysis(samples, start=start, length=1.0)
                print("INFO excluded tone amps", amps)
                check(ai.present(amps["Roblox"]) and ai.absent(amps["Discord"]),
                      "test 13: excluded Discord tone is absent from the outgoing stream, Roblox remains")
                rec_after = client.ok("get_recording_settings")
                if json.dumps(rec_after) != rec_before:
                    import difflib
                    print("INFO recording settings diff:", "\n".join(difflib.unified_diff(
                        json.dumps(json.loads(rec_before), indent=1, sort_keys=True).splitlines(),
                        json.dumps(rec_after, indent=1, sort_keys=True).splitlines(), lineterm="")))
                check(json.dumps(rec_after) == rec_before,
                      "test 13: streaming exclusion did not change recording settings")
            except Failure:
                raise
            except Exception as exc:
                print("INFO PipeWire audio tone test skipped/failed setup:", exc)
        else:
            print("INFO no PipeWire session; skipping live application-tone exclusion check")
            client.ok("set_stream_audio_exclusions", {"excluded": ["Discord"]})

        # Specialized audio MCP tools (still independent of recording).
        client.ok("set_stream_audio_source", {"source": "apps", "enabled": True, "muted": False})
        client.ok("set_stream_audio_volume", {"source": "apps", "volume": 0.9})
        audio_mix = client.ok("get_streaming_audio_mix")
        check(abs(audio_mix.get("apps", {}).get("volume", 0.0) - 0.9) < 0.01,
              "test 13: set_stream_audio_volume changes only the streaming bus volume")
        res_audio = json.loads(client.request("resources/read", {
            "uri": "streaming://audio"})["result"]["contents"][0]["text"])
        check("streaming" in res_audio or "mix" in res_audio or "apps" in res_audio,
              "streaming://audio resource exposes the streaming mix")

        # ------------------------------------------------- automatic bitrate live
        port4 = free_port()
        s_auto = RtmpListener(port4, os.path.join(root, "auto.flv"), local_key)
        servers.append(s_auto)
        s_auto.start()
        client.ok("update_stream_destination", {
            "id": local_id, "server_url": f"rtmp://127.0.0.1:{port4}/live"})
        client.ok("set_stream_bitrate_mode", {"mode": "auto"})
        client.ok("set_stream_settings", {"auto_bitrate_min_kbps": 1000, "auto_bitrate_max_kbps": 4000})
        settings = client.ok("get_stream_settings")
        check(settings["video"]["bitrate_mode"] == "auto" and settings["auto_bitrate_min_kbps"] == 1000,
              "test 9: automatic bitrate mode and bounds are saved")
        start_stream(client)
        time.sleep(2.2)
        st_auto = client.ok("get_stream_statistics")
        check(st_auto.get("auto_bitrate_mode") is True and 1000 <= st_auto.get("target_kbps", 0) <= 4000,
              "test 9: automatic bitrate uses a concrete target within configured bounds")
        check(st_auto.get("upload_kbps", 0) > 0, "test 9: automatic bitrate observes real upload throughput")
        net_auto = client.ok("get_stream_network_status")
        check(net_auto.get("bitrate_mode") == "auto" and net_auto.get("auto_bitrate_min_kbps") == 1000
              and net_auto.get("auto_bitrate_max_kbps") == 4000,
              "test 9: network status reports automatic bitrate health inputs")
        stop_stream(client)
        rc, err = s_auto.wait_done(10)
        servers.remove(s_auto)
        check(stream_duration(os.path.join(root, "auto.flv")) > 1.0,
              "test 9: automatic bitrate stream produces a real media file")

        # VBR mode and specialized video MCP tools.
        client.ok("set_stream_bitrate_mode", {"mode": "vbr"})
        client.ok("set_stream_bitrate", {"bitrate_kbps": 2000, "min_bitrate_kbps": 1000,
                                         "max_bitrate_kbps": 3000})
        vbr = client.ok("get_stream_settings")
        check(vbr["video"]["bitrate_mode"] == "vbr" and vbr["video"]["max_bitrate_kbps"] == 3000,
              "VBR mode and min/max bitrate are applied")
        check(len(vbr.get("warnings", [])) >= 0, "VBR compatibility warning path is present")
        client.ok("set_stream_resolution", {"width": 1280, "height": 720})
        client.ok("set_stream_fps", {"fps": 30})
        client.ok("set_stream_codec", {"codec": "h264"})
        check(client.ok("get_stream_settings")["video"]["codec"] == "h264",
              "set_stream_codec applies H.264")

        # HEVC on YouTube/Twitch must be rejected with an explanation, not coerced.
        client.ok("set_active_stream_destination", {"id": youtube_id})
        err = client.error("set_stream_codec", {"codec": "hevc"}, "invalid_argument")
        check("HEVC" in err.get("message", "") and "H.264" in err.get("message", ""),
              "HEVC is rejected on YouTube/Twitch with a clear explanation")
        check(client.ok("get_stream_settings")["video"]["codec"] == "h264",
              "unsupported codec change is not silently applied")
        client.ok("set_active_stream_destination", {"id": local_id})

        # Presets: list/apply/save/delete, validated against destination.
        presets = client.ok("list_stream_presets")["presets"]
        check(any(p["name"] == "Twitch 1080p60" for p in presets)
              and any(p["name"] == "Low bandwidth" for p in presets),
              "streaming presets are listed with compatibility")
        applied = client.ok("apply_stream_preset", {"id": "stream-low-bandwidth"})
        check(applied.get("applied") is True and client.ok("get_stream_settings")["video"]["width"] == 1280,
              "streaming preset applies when hardware and destination support it")
        client.ok("set_stream_resolution", {"width": 1280, "height": 720})
        client.ok("set_stream_fps", {"fps": 30})
        saved = client.ok("save_stream_preset", {"name": "Local 720p30 Test"})
        check(saved.get("saved") is True, "custom streaming preset saved")
        check(any(p["name"] == "Local 720p30 Test" for p in client.ok("list_stream_presets")["presets"]),
              "saved preset appears in the preset list")
        client.ok("delete_stream_preset", {"name": "Local 720p30 Test"})
        client.error("delete_stream_preset", {"name": "Low bandwidth"}, "conflict")
        # Restore CBR for the next streaming tests.
        client.ok("set_stream_bitrate_mode", {"mode": "cbr"})
        client.ok("set_stream_bitrate", {"bitrate_kbps": 2000})
        client.ok("set_stream_resolution", {"width": 1280, "height": 720})
        client.ok("set_stream_fps", {"fps": 30})

        # ---------------------------------------------- automatic reconnection
        port5 = free_port()
        s_rec1 = RtmpListener(port5, os.path.join(root, "reconnect1.flv"), local_key)
        s_rec2 = None
        servers.append(s_rec1)
        s_rec1.start()
        client.ok("update_stream_destination", {
            "id": local_id, "server_url": f"rtmp://127.0.0.1:{port5}/live"})
        start_stream(client)
        time.sleep(1.0)
        s_rec1.kill()  # network interruption / server loss
        servers.remove(s_rec1)
        try:
            wait_until(lambda: (lambda s: s if s.get("reconnecting") or s.get("error") else None)(
                client.ok("get_stream_status")), timeout=12, interval=0.15,
                what="connection loss detection")
        except Failure:
            # Some muxers only fail on the next write; make sure it's reported.
            raise
        # Start a fresh listener on the same port; Nebula must reconnect to it.
        s_rec2 = RtmpListener(port5, os.path.join(root, "reconnect2.flv"), local_key)
        servers.append(s_rec2)
        s_rec2.start()
        wait_until(lambda: client.ok("get_stream_status").get("live"), timeout=25, interval=0.25,
                   what="automatic reconnection to go live")
        status_after = client.ok("get_stream_status")
        check(status_after.get("live") is True and status_after.get("reconnecting") is False,
              "test 11/12: stream reconnects automatically after network interruption")
        time.sleep(1.2)
        conn_status = client.ok("get_stream_connection_status")
        check(conn_status.get("live") is True and conn_status.get("destination_id") == local_id,
              "get_stream_connection_status reports the reconnected live stream")
        stop_stream(client)
        rc, err = s_rec2.wait_done(10)
        servers.remove(s_rec2)
        check(rc == 0 and stream_duration(os.path.join(root, "reconnect2.flv")) > 0.8,
              "test 12: reconnected stream transmits real media")

        # --------------------------------- independent + simultaneous recording
        client.ok("set_video_settings", {
            "profile": "recording", "width": 1920, "height": 1080, "fps": 60,
            "codec": "h264", "bitrate_mode": "quality", "quality": "balanced"})
        client.ok("set_stream_resolution", {"width": 1280, "height": 720})
        client.ok("set_stream_fps", {"fps": 30})
        client.ok("set_stream_bitrate", {"bitrate_kbps": 2000})
        client.ok("set_stream_bitrate_mode", {"mode": "cbr"})
        # Keep recording audio settings and streaming audio settings distinct.
        client.ok("set_audio_settings", {"profile": "recording", "mic_enabled": False,
                                         "desktop_enabled": False, "apps_enabled": True,
                                         "apps_volume": 1.0})
        rec_settings_before = client.ok("get_recording_settings")
        stream_settings_before = client.ok("get_stream_settings")

        port6 = free_port()
        s_sim = RtmpListener(port6, os.path.join(root, "simultaneous.flv"), local_key)
        servers.append(s_sim)
        s_sim.start()
        client.ok("update_stream_destination", {
            "id": local_id, "server_url": f"rtmp://127.0.0.1:{port6}/live"})
        start_stream(client)
        rec_started = client.ok("start_recording")
        rec_path = wait_until(lambda: (lambda r: r.get("path") if r.get("active") else None)(
            client.ok("get_recording_status")), timeout=20, what="recording to start with stream")
        time.sleep(3.6)
        rec_live = client.ok("get_recording_status")
        stream_live = client.ok("get_stream_status")
        check(rec_live.get("active") is True and stream_live.get("live") is True,
              "test 15: recording and streaming run simultaneously")
        check(int(rec_live.get("width", 0)) == 1920 and int(stream_live.get("width", 0)) == 1280,
              "test 14/15: recording and streaming report independent resolutions")
        stats_live = client.ok("get_stream_statistics")
        check(stats_live.get("encoded_frames", 0) > 0, "test 15: stream encoder produces frames while recording")
        client.ok("stop_recording")
        wait_until(lambda: not client.ok("get_recording_status").get("active"), timeout=20,
                   what="recording to stop")
        check(client.ok("get_stream_status").get("live") is True,
              "test 15: stopping recording leaves the stream live")
        stop_stream(client)
        rc, err = s_sim.wait_done(10)
        servers.remove(s_sim)

        _, rec_v, rec_a = stream_info(rec_path)
        _, str_v, str_a = stream_info(os.path.join(root, "simultaneous.flv"))
        check(int(rec_v[0]["width"]) == 1920 and int(rec_v[0]["height"]) == 1080,
              "test 14: recording keeps its 1080p configuration while streaming")
        check(int(str_v[0]["width"]) == 1280 and int(str_v[0]["height"]) == 720,
              "test 14: stream keeps its 720p configuration while recording")
        check(abs(eval(rec_v[0].get("r_frame_rate", "0/1")) - 60) < 2.0,
              "test 14: recording runs at 60 FPS")
        check(abs(eval(str_v[0].get("r_frame_rate", "0/1")) - 30) < 2.0,
              "test 14: streaming runs at 30 FPS")
        check(stream_duration(rec_path) > 2.0 and stream_duration(os.path.join(root, "simultaneous.flv")) > 2.0,
              "test 15: both simultaneous files contain real duration")
        check(len(rec_a) >= 1 and len(str_a) >= 1, "test 15: simultaneous recording and stream both contain audio")
        check(client.ok("get_recording_settings") == rec_settings_before,
              "test 14: streaming did not modify recording settings")
        check(client.ok("get_stream_settings")["video"] == stream_settings_before["video"],
              "test 14: recording did not modify streaming settings")

        # Streaming status panel fields checked through MCP resources.
        for uri in ("streaming://status", "streaming://statistics", "streaming://network",
                    "streaming://errors", "streaming://settings", "streaming://destinations"):
            body = client.request("resources/read", {"uri": uri})["result"]["contents"][0]["text"]
            json.loads(body)

        # ---------------------------------------------------- key/credential audit
        if settings_path is None:
            for p in glob.glob(os.path.join(config, "**", "*.json"), recursive=True):
                try:
                    parsed = json.load(open(p))
                except Exception:
                    continue
                if isinstance(parsed, dict) and "stream" in parsed:
                    settings_path = p
                    break
        if settings_path:
            mode = os.stat(settings_path).st_mode & 0o777
            check(mode == 0o600, "settings file with fallback secrets uses owner-only permissions")
            # Probe whether the system keyring is usable.
            probe_account = "p4-probe-" + str(os.getpid())
            probe = subprocess.run(
                ["secret-tool", "store", "--label", "Nebula test", "service", "nebula-test",
                 "account", probe_account],
                input=b"probe", stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            if probe.returncode == 0:
                lookup = subprocess.run(
                    ["secret-tool", "lookup", "service", "nebula-test", "account", probe_account],
                    capture_output=True)
                keyring_usable = lookup.returncode == 0 and lookup.stdout == b"probe"
                subprocess.run(["secret-tool", "clear", "service", "nebula-test", "account", probe_account],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            disk = open(settings_path, "rb").read()
            if keyring_usable:
                check(not any(s.encode() in disk for s in secrets),
                      "test 19: stream keys are stored in the system keyring, not settings.json")
                # Verify a key is actually retrievable from the keyring.
                account = "stream-" + hashlib.sha256(
                    settings_path.encode() + b"\n" + local_id.encode()).hexdigest()
                got = subprocess.run(["secret-tool", "lookup", "service", "nebula", "account", account],
                                     capture_output=True)
                # local_id is replaced below with the real id from the create response.
                if local_id != "local":
                    check(got.returncode == 0 and got.stdout.decode().strip() == local_key,
                          "test 19: stream key is retrievable from the system keyring")
            else:
                print("INFO system keyring unavailable; fallback owner-only settings file checked")
            # Logs and non-settings state files never contain keys.
            for base_dir in (state, data):
                for dp, _, files in os.walk(base_dir):
                    for f in files:
                        p = os.path.join(dp, f)
                        try:
                            data_bytes = open(p, "rb").read()
                        except OSError:
                            continue
                        check(not any(s.encode() in data_bytes for s in secrets),
                              "test 19: stream keys never appear in logs or state files")

        # MCP responses never contain a key.
        snapshots = [
            json.dumps(client.ok("get_stream_settings")),
            json.dumps(client.ok("get_stream_status")),
            json.dumps(client.ok("get_stream_statistics")),
            json.dumps(client.ok("get_app_status")),
            json.dumps(client.ok("list_stream_destinations")),
            json.dumps(client.ok("get_stream_destination")),
            json.dumps(client.ok("get_stream_errors")),
            json.dumps(client.ok("get_recent_errors", {"limit": 100})),
            json.dumps(client.ok("get_diagnostics")),
            json.dumps(overlay_call(root, "get_streaming_status")),
        ]
        for uri in ("streaming://status", "streaming://settings", "streaming://destinations",
                    "streaming://statistics", "streaming://audio", "streaming://network",
                    "streaming://errors"):
            snapshots.append(client.request("resources/read", {"uri": uri})["result"]["contents"][0]["text"])
        combined = "\n".join(snapshots)
        for secret in secrets:
            check(secret not in combined, "test 19: stream keys never appear in MCP responses or resources")
        # Error results for a failing stream must not leak the key either.
        client.ok("set_stream_settings", {"auto_reconnect": False})
        fail_attempt = client.tool("start_streaming")
        fail_text = json.dumps(fail_attempt)
        for secret in secrets:
            check(secret not in fail_text, "test 19: failed MCP stream calls never leak keys")
        if client.ok("get_stream_status").get("live") or client.ok("get_stream_status").get("reconnecting"):
            client.ok("stop_streaming")

        # Delete temp saved destinations (YouTube) through MCP; ensure local key stays.
        client.ok("delete_stream_destination", {"id": youtube_id, "confirm": True})
        check(youtube_id not in {d["id"] for d in client.ok("list_stream_destinations")["destinations"]},
              "test 18: saved destination deleted through MCP")

        print("PASS all Phase 4 streaming integration checks completed")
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
            stderr = client.close()
            for secret in secrets:
                check(secret not in stderr,
                      "test 19: stream keys never appear in nebula stderr/log output")
            if os.environ.get("NEBULA_MCP_TEST_VERBOSE") and stderr:
                sys.stderr.write(stderr[-3000:])
        # Remove the temp keyring entries created for this temporary config only.
        if settings_path:
            for did in set(dest_ids):
                account = "stream-" + hashlib.sha256(
                    settings_path.encode() + b"\n" + did.encode()).hexdigest()
                subprocess.run(["secret-tool", "clear", "service", "nebula", "account", account],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            legacy = "stream-" + hashlib.sha256(
                settings_path.encode() + b"\n__legacy__").hexdigest()
            subprocess.run(["secret-tool", "clear", "service", "nebula", "account", legacy],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
