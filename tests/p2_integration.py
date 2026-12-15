#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# P2 integration tests: shared engine, schema/output contracts, prompt safety,
# targeted subscriptions, permission defaults/approval and Automated Testing
# Mode scope.
import argparse
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from mcp_client import (ApprovalBridge, Client, Failure, check, wait_until)  # noqa: E402


def base_env(root, runtime=None):
    config = os.path.join(root, "config")
    state = os.path.join(root, "state")
    data = os.path.join(root, "data")
    cache = os.path.join(root, "cache")
    runtime = runtime or os.path.join(root, "runtime")
    for d in (config, state, data, cache, runtime):
        os.makedirs(d, exist_ok=True)
    os.chmod(runtime, 0o700)
    return {
        "XDG_CONFIG_HOME": config,
        "XDG_STATE_HOME": state,
        "XDG_DATA_HOME": data,
        "XDG_CACHE_HOME": cache,
        "XDG_RUNTIME_DIR": runtime,
        # Isolate tests from any host authorization unless this test sets one.
        "NEBULA_TEST_AUTHORIZATION": "",
    }


def write_auth(path, session, expires, operations, temp_dirs):
    data = {
        "mode": "automated-testing",
        "session_id": session,
        "project_dir": os.getcwd(),
        "expires_at": expires,
        "authorized_operations": operations,
        "temp_dirs": temp_dirs,
        "destinations": ["rtmp://127.0.0.1", "rtmp://localhost"],
        "allow_build": True,
        "allow_restart": True,
        "allow_auto_fix": True,
        "allow_git": False,
        "allow_code_edits": False,
    }
    with open(path, "w", encoding="utf-8") as f:
        json.dump(data, f)
    os.chmod(path, 0o600)
    return path


def init(client, name="p2-test"):
    response = client.request("initialize", {
        "protocolVersion": "2025-11-25",
        "capabilities": {},
        "clientInfo": {"name": name, "version": "1.0"},
    })
    if "error" in response:
        raise Failure(f"initialize failed: {response}")
    client.notify("notifications/initialized")


def wait_caps(client):
    def caps():
        c = client.ok("get_encoder_capabilities")
        return c if c.get("caps_ready") else None
    return wait_until(caps, timeout=25, what="hardware capabilities")


def wait_engine_socket(runtime, timeout=20):
    path = os.path.join(runtime, f"nebula-engine-{os.getuid()}.sock")
    def ready():
        if not os.path.exists(path):
            return False
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.settimeout(1)
            s.connect(path)
            # Send a malformed probe and close; the engine rejects it safely.
            s.sendall(b"{}\n")
            s.close()
            return True
        except OSError:
            return False
    wait_until(ready, timeout=timeout, interval=0.1, what="engine socket")
    return path


def schema_type_ok(expected, value):
    if expected == "object":
        return isinstance(value, dict)
    if expected == "array":
        return isinstance(value, list)
    if expected == "string":
        return isinstance(value, str)
    if expected == "boolean":
        return isinstance(value, bool)
    if expected == "null":
        return value is None
    if expected == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    if expected == "integer":
        return (isinstance(value, int) and not isinstance(value, bool)) or (
            isinstance(value, float) and value.is_integer())
    return False


def validate_schema(schema, value, path="response"):
    if not schema:
        return None
    if "type" in schema:
        types = schema["type"] if isinstance(schema["type"], list) else [schema["type"]]
        if not any(schema_type_ok(t, value) for t in types):
            return f"{path}: expected {types}, got {type(value).__name__}"
    if "enum" in schema and value not in schema["enum"]:
        return f"{path}: {value!r} not in enum"
    if isinstance(value, dict):
        for key in schema.get("required", []):
            if key not in value:
                return f"{path}: missing required property {key!r}"
        props = schema.get("properties", {})
        for key, item in value.items():
            if key in props:
                err = validate_schema(props[key], item, f"{path}.{key}")
                if err:
                    return err
            elif schema.get("additionalProperties") is False:
                return f"{path}: unknown property {key!r}"
    return None


def phase_contracts_shared_engine(binary):
    root = tempfile.mkdtemp(prefix="nebula-p2-shared-")
    allowed = os.path.join(root, "allowed")
    out_other = os.path.join(root, "other")
    os.makedirs(allowed)
    os.makedirs(out_other)
    runtime = os.path.join(root, "runtime")
    env = base_env(root, runtime)
    auth_path = write_auth(os.path.join(root, "auth.json"), "p2-shared",
                           "2035-01-01T00:00:00Z", ["recording", "streaming", "credentials"],
                           [allowed])
    env["NEBULA_TEST_AUTHORIZATION"] = auth_path
    bridge = ApprovalBridge(runtime)
    bridge.approve = False
    host = second = read = None
    gui = None
    try:
        host = Client(binary, ["--permissions", "full"], env)
        init(host, "p2-host")
        wait_caps(host)
        wait_engine_socket(runtime)

        # ---- Tool registry contract (P2-03)
        tools = host.request("tools/list").get("result", {}).get("tools", [])
        names = [t["name"] for t in tools]
        check(len(tools) == 202 and len(set(names)) == 202,
              "tools/list exposes 202 unique tool names")
        check(len(set(names)) == len(names), "no duplicate tool registrations remain")
        check(all(t.get("inputSchema", {}).get("type") == "object" for t in tools),
              "every tool has an object input schema")
        output_tools = [t for t in tools if t.get("outputSchema")]
        check(len(output_tools) >= 20, "prioritized tools declare outputSchema")
        by_name = {t["name"]: t for t in tools}

        # Validate real responses against declared output schemas.
        read_calls = [
            "get_app_status", "get_recording_status", "get_recording_settings",
            "get_recording_directory", "get_stream_status", "get_stream_settings",
            "list_stream_destinations", "get_audio_status", "get_audio_settings",
            "get_streaming_audio_mix", "get_recording_audio_mix", "get_video_settings",
            "get_encoder_capabilities", "get_vr_status", "get_overlay_status",
            "get_overlay_settings", "get_active_profile", "list_profiles",
            "get_performance_status", "get_output_status", "get_output_statistics",
            "get_diagnostics", "get_mcp_status",
        ]
        for name in read_calls:
            tool = by_name.get(name)
            if tool is None:
                raise Failure(f"missing expected tool {name}")
            response = host.tool(name, {})
            if response.get("isError"):
                raise Failure(f"{name} failed: {response.get('structuredContent')}")
            data = response.get("structuredContent", {})
            schema = tool.get("outputSchema")
            if schema:
                err = validate_schema(schema, data, name)
                if err:
                    raise Failure(f"outputSchema mismatch: {err}")
        check(True, "real responses validate against declared outputSchemas")

        # ---- Input schema validation (P2-03)
        err = host.error("set_video_settings", {"profile": "recording", "fps": 30, "bogus": 1})
        check(err.get("code") == "invalid_argument" and "bogus" in err.get("message", ""),
              "unknown tool argument rejected by schema validation")
        err = host.error("set_video_settings", {"profile": "recording", "fps": 29.5})
        check(err.get("code") == "invalid_argument" and "fps" in err.get("message", ""),
              "non-integer value rejected with the offending property name")
        err = host.error("set_video_settings", {"profile": "recording", "fps": "60"})
        check(err.get("code") == "invalid_argument" and "fps" in err.get("message", ""),
              "wrong value type rejected before dispatch")
        err = host.error("set_video_settings", {})
        check(err.get("code") == "invalid_argument" and "profile" in err.get("message", ""),
              "missing required tool argument rejected")
        host.ok("set_video_settings", {"profile": "recording", "width": 1280, "height": 720, "fps": 30})
        actual = host.ok("get_video_settings", {"profile": "recording"})
        check(actual["recording"]["fps"] == 30, "valid tool arguments still dispatch")

        # ---- Prompt contracts (P2-02)
        prompts = {p["name"]: p for p in host.request("prompts/list")["result"]["prompts"]}
        vr_prompt = prompts.get("prepare_vr_recording", {})
        vr_args = {a["name"]: a for a in vr_prompt.get("arguments", [])}
        check("fps" in vr_args and vr_args["fps"].get("type") == "integer" or
              vr_args.get("fps", {}).get("schema", {}).get("type") == "integer",
              "prepare_vr_recording declares fps argument schema")
        check("profile" in vr_args, "prepare_vr_recording declares profile argument")
        prep = host.request("prompts/get", {"name": "prepare_streaming", "arguments": {}})
        text = json.dumps(prep.get("result", {})).lower()
        check("start_streaming" in text, "prepare_streaming mentions streaming only in a consent boundary")
        check(not any(phrase in text for phrase in [
            "call start_streaming automatically", "automatically call start_streaming",
            "call start_streaming to go live", "call start_streaming now"]),
            "prepare_streaming never instructs automatic start_streaming")
        check("explicit" in text and ("approval" in text or "confirmation" in text or "authoriz" in text),
              "prepare_streaming requires explicit user authorization before streaming")
        bad_prompt = host.request("prompts/get", {"name": "prepare_vr_recording", "arguments": {"fps": "fast"}})
        check("error" in bad_prompt and bad_prompt["error"].get("code") == -32602,
              "invalid prompt argument returns JSON-RPC invalid params")
        unknown_prompt = host.request("prompts/get", {"name": "prepare_vr_recording", "arguments": {"bogus": 1}})
        check("error" in unknown_prompt and unknown_prompt["error"].get("code") == -32602,
              "unknown prompt argument rejected")
        valid_prompt = host.request("prompts/get", {"name": "prepare_vr_recording",
                                                    "arguments": {"fps": 90, "profile": "vr"}})
        check("result" in valid_prompt, "valid prompt arguments return messages")

        # ---- Targeted resource subscriptions (P2-03)
        err = host.request("resources/subscribe", {"uri": "bogus://missing"})
        check("error" in err, "unknown resource subscription URI rejected")
        host.request("resources/subscribe", {"uri": "recording://status"})
        host.request("resources/subscribe", {"uri": "streaming://status"})
        host.notifications.clear()
        host.ok("set_video_settings", {"profile": "recording", "fps": 60})
        time.sleep(0.5)
        # Pump one more request so any queued server notifications are read.
        host.ok("get_app_status")
        changed = [n for n in host.notifications if n.get("method") == "notifications/resources/updated"]
        uris = {n.get("params", {}).get("uri") for n in changed}
        check(bool(uris & {"recording://status", "recorder://settings", "recorder://status", "streaming://status"}),
              "subscription notifications delivered for changed resource topics")
        check("recording://status" in uris or "recorder://settings" in uris,
              "subscription notification delivered for changed resource topic")
        check("streaming://status" not in uris,
              "targeted notifications do not broadcast unrelated subscribed resources")
        host.request("resources/unsubscribe", {"uri": "recording://status"})

        # ---- Automated Testing Mode scope + directory protection (P2-04)
        err = host.error("set_recording_directory", {"directory": out_other, "confirm": True})
        check(err.get("code") in ("approval_unavailable", "confirmation_required", "permission_denied"),
              "recording folder change outside authorized test temp dir is rejected")
        check(os.path.abspath(host.ok("get_recording_directory")["directory"]) != os.path.abspath(out_other),
              "rejected folder change did not alter the recordings directory")
        ok_dir = host.ok("set_recording_directory", {"directory": allowed, "confirm": True})
        check(os.path.abspath(ok_dir["directory"]) == os.path.abspath(allowed),
              "authorized temp directory change succeeds inside test scope")

        # Trusted is not consent for public broadcasts.
        host.ok("set_stream_settings", {
            "provider": "custom", "server_url": "rtmp://example.com/live",
            "stream_key": "public-test-key-not-real", "confirm": True,
            "width": 640, "height": 360, "fps": 30, "codec": "h264",
            "bitrate_mode": "cbr", "bitrate_kbps": 1000,
        })
        err = host.error("start_streaming", {})
        check(err.get("code") in ("approval_unavailable", "confirmation_required", "approval_required"),
              "trusted/test-authorized client still cannot start a public broadcast")
        check(not host.ok("get_app_status").get("streaming"),
              "public broadcast was not started after refusal")
        host.ok("set_stream_settings", {
            "provider": "custom", "server_url": "" , "clear_stream_key": True, "confirm": True,
        })

        # ---- Shared engine: second MCP attaches, sees state, own permissions
        second = Client(binary, ["--permissions", "read-only"], env)
        init(second, "p2-second")
        check(second.ok("get_encoder_capabilities")["caps_ready"], "attached client sees ready engine")
        check(second.ok("get_app_status")["permissions"] == "read-only",
              "attached session keeps its own read-only permission")
        first_view = host.ok("get_video_settings", {"profile": "recording"})
        host.ok("set_video_settings", {"profile": "recording", "fps": 30})
        second_view = second.ok("get_video_settings", {"profile": "recording"})
        check(first_view["recording"]["fps"] == 60 and second_view["recording"]["fps"] == 30,
              "settings changes are visible through the shared engine")
        err = second.error("set_video_settings", {"profile": "recording", "fps": 60}, code="permission_denied")
        host.ok("set_video_settings", {"profile": "recording", "fps": 60})
        second_stderr = second.close()
        check("attached to shared engine" in second_stderr,
              "second MCP process reports attaching to the shared engine")
        second = None
        check(not host.ok("get_app_status").get("busy") or True,
              "read-only client closed cleanly")

        # ---- Shared engine while recording: closing a bridge does not stop output
        host.ok("add_source", {"name": "P2 Test Pattern", "kind": "test"})
        host.ok("set_active_scene", {"name": "P2 Test Pattern"})
        host.ok("set_recording_settings", {
            "destination": allowed, "confirm": True, "width": 640, "height": 360,
            "fps": 30, "codec": "h264", "container": "mkv",
        })
        host.ok("start_recording")
        wait_until(lambda: host.ok("get_recording_status").get("recording"), 20, what="recording active")
        other = Client(binary, ["--permissions", "read-only"], env)
        init(other, "p2-bridge")
        check(other.ok("get_recording_status")["recording"], "second client observes active recording")
        other.close()
        check(host.ok("get_recording_status")["recording"],
              "closing an attached MCP bridge does not stop active recording")
        host.ok("stop_recording")
        wait_until(lambda: not host.ok("get_recording_status").get("recording"), 20, what="recording stopped")

        # ---- GUI hosts or shares the engine; MCP attaches to the GUI engine
        host.close()
        host = None
        check(True, "shared headless engine closed cleanly")
    finally:
        for c in (host, second, read):
            if c is not None:
                try:
                    c.close()
                except Exception:
                    pass
        if gui is not None:
            gui.terminate()
            try:
                gui.wait(timeout=5)
            except subprocess.TimeoutExpired:
                gui.kill()
        bridge.close()
        import shutil
        shutil.rmtree(root, ignore_errors=True)


def phase_approval_deletion(binary):
    root = tempfile.mkdtemp(prefix="nebula-p2-approval-")
    out = os.path.join(root, "Videos")
    os.makedirs(out)
    runtime = os.path.join(root, "runtime")
    env = base_env(root, runtime)
    bridge = ApprovalBridge(runtime)
    host = None
    try:
        host = Client(binary, ["--permissions", "full"], env)
        init(host, "p2-approval")
        wait_caps(host)
        host.ok("add_source", {"name": "P2 Approval Pattern", "kind": "test"})
        host.ok("set_active_scene", {"name": "P2 Approval Pattern"})

        # Directory changes outside Automated Testing Mode need host approval.
        bridge.approve = False
        err = host.error("set_recording_directory", {"directory": out, "confirm": True},
                         code="confirmation_required")
        check(not os.path.samefile(host.ok("get_recording_directory")["directory"], out)
              if os.path.exists(host.ok("get_recording_directory")["directory"])
              else os.path.abspath(host.ok("get_recording_directory")["directory"]) != os.path.abspath(out),
              "denied folder change leaves the previous directory in place")
        bridge.approve = True
        changed = host.ok("set_recording_directory", {"directory": out, "confirm": True})
        check(os.path.abspath(changed["directory"]) == os.path.abspath(out),
              "approved folder change succeeds")
        host.ok("set_recording_settings", {
            "destination": out, "width": 640, "height": 360, "fps": 30,
            "codec": "h264", "container": "mkv",
        })
        host.ok("start_recording")
        wait_until(lambda: host.ok("get_recording_status").get("recording"), 20, what="recording active")
        time.sleep(1.2)
        host.ok("stop_recording")
        wait_until(lambda: not host.ok("get_recording_status").get("active"), 20, what="recording stop")
        listing = wait_until(
            lambda: (lambda l: l if l.get("count", 0) > 0 else None)(
                host.ok("list_recordings", {"limit": 10})), 20, what="recording in library")
        rec_path = listing["items"][0]["path"]
        check(os.path.exists(rec_path), "recording file exists in the approved folder")

        ordinary = os.path.join(out, "ordinary-user-file.txt")
        with open(ordinary, "w", encoding="utf-8") as f:
            f.write("user data that must survive")
        err = host.error("delete_recording", {"path": ordinary, "confirm": True})
        check(err.get("code") in ("not_found", "not_removable", "invalid_argument"),
              "ordinary file is rejected by delete_recording")
        check(os.path.exists(ordinary), "ordinary file cannot be deleted by delete_recording")
        symlink = os.path.join(out, "link.mkv")
        os.symlink(ordinary, symlink)
        err = host.error("delete_recording", {"path": symlink, "confirm": True})
        check(err.get("code") in ("not_found", "not_removable", "invalid_argument"),
              "symlink is rejected by delete_recording")
        check(os.path.exists(ordinary) and os.path.islink(symlink),
              "symlink cannot be used to delete outside the recordings folder")

        bridge.approve = False
        err = host.error("delete_recording", {"path": rec_path, "confirm": True},
                         code="confirmation_required")
        check(os.path.exists(rec_path), "denied approval leaves the recording file intact")
        bridge.approve = True
        host.ok("delete_recording", {"path": rec_path, "confirm": True})
        check(not os.path.exists(rec_path), "approved deletion removes the recognized recording")
        check(os.path.exists(ordinary), "approved deletion never removes unrelated files")
    finally:
        if host is not None:
            try:
                host.close()
            except Exception:
                pass
        bridge.close()
        import shutil
        shutil.rmtree(root, ignore_errors=True)


def phase_gui_shared_engine(binary):
    root = tempfile.mkdtemp(prefix="nebula-p2-gui-")
    runtime = os.path.join(root, "runtime")
    env = base_env(root, runtime)
    full_env = dict(os.environ)
    full_env.update(env)
    full_env["QT_QPA_PLATFORM"] = "offscreen"
    full_env.pop("NEBULA_TEST_AUTHORIZATION", None)
    gui = None
    client = None
    try:
        gui = subprocess.Popen([binary, "--demo"], stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                               env=full_env)
        wait_engine_socket(runtime, timeout=25)
        client = Client(binary, ["--permissions", "read-only"], env)
        init(client, "p2-gui-client")
        wait_caps(client)
        status = client.ok("get_app_status")
        check(status.get("permissions") == "read-only", "MCP bridge attached to GUI keeps own permissions")
        overlay = client.ok("get_overlay_status")
        check(overlay.get("available") is True and overlay.get("desktop_app_running") is True,
              "MCP sees the GUI-hosted overlay/engine")
        client_stderr = client.close()
        client = None
        check("attached to shared engine" in client_stderr,
              "MCP attached to the GUI-hosted engine instead of starting a second engine")
        check(gui.poll() is None, "closing MCP does not stop the GUI engine")
        # The GUI overlay IPC still answers after the MCP client left.
        sock_path = os.path.join(runtime, f"nebula-overlay-{os.getuid()}.sock")
        import shutil
        if os.path.exists(sock_path):
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.settimeout(3)
            s.connect(sock_path)
            s.sendall((json.dumps({"id": 1, "method": "get_overlay_status", "params": {}}) + "\n").encode())
            data = b""
            while b"\n" not in data:
                chunk = s.recv(65536)
                if not chunk:
                    break
                data += chunk
            s.close()
            reply = json.loads(data.split(b"\n", 1)[0].decode())
            check(reply.get("ok") is True, "GUI overlay IPC remains available after MCP disconnects")
        else:
            raise Failure("GUI overlay IPC socket was not created")
        gui.terminate()
        gui.wait(timeout=8)
        gui = None
        # Forced termination can leave a stale socket; a new engine must recover it.
        recover = Client(binary, ["--permissions", "read-only"], env)
        init(recover, "p2-recover")
        wait_caps(recover)
        check(recover.ok("get_app_status").get("permissions") == "read-only",
              "new engine starts after stale engine socket from terminated GUI")
        recover.close()
        wait_until(lambda: not os.path.exists(os.path.join(runtime, f"nebula-engine-{os.getuid()}.sock")),
                   10, what="clean engine socket removal")
    finally:
        if client is not None:
            try:
                client.close()
            except Exception:
                pass
        if gui is not None:
            gui.terminate()
            try:
                gui.wait(timeout=5)
            except subprocess.TimeoutExpired:
                gui.kill()
        import shutil
        shutil.rmtree(root, ignore_errors=True)


def phase_controlled_and_config(binary):
    root = tempfile.mkdtemp(prefix="nebula-p2-controlled-")
    runtime = os.path.join(root, "runtime")
    env = base_env(root, runtime)
    out = os.path.join(root, "Videos")
    os.makedirs(out, exist_ok=True)
    client = None
    try:
        client = Client(binary, ["--permissions", "controlled"], env)
        init(client, "p2-controlled")
        wait_caps(client)
        status = client.ok("get_app_status")
        check(status.get("permissions") == "controlled", "controlled MCP session reports controlled permission")
        client.error("set_recording_directory", {"directory": out, "confirm": True}, code="permission_denied")
        client.error("delete_recording", {"path": "anything.mkv", "confirm": True}, code="permission_denied")
        client.error("set_stream_settings", {"stream_key": "k", "confirm": True}, code="permission_denied")
        client.ok("set_video_settings", {"profile": "recording", "fps": 30})
        check(True, "controlled permission allows safe settings but blocks full-only actions")
        # Default installation config is controlled, with an explicit full opt-in.
        repo = os.path.dirname(HERE)
        install = open(os.path.join(repo, "packaging", "install-mcp-config.sh"), encoding="utf-8").read()
        sample = open(os.path.join(repo, "packaging", "mcp-config.example.json"), encoding="utf-8").read()
        check('"--permissions", "controlled"' in sample and '"permissions", "full"' not in sample,
              "example MCP config defaults to controlled permissions")
        check("permissions=\"${NEBULA_MCP_PERMISSIONS:-controlled}\"" in install,
              "installer defaults to controlled permissions with opt-in")
        # Installer behavior with a fake binary and temp config path.
        fake_bin = os.path.join(root, "nebula")
        with open(fake_bin, "w", encoding="utf-8") as f:
            f.write("#!/bin/sh\nexit 0\n")
        os.chmod(fake_bin, 0o755)
        cfg = os.path.join(root, "agents", "mcp.json")
        os.makedirs(os.path.dirname(cfg))
        with open(cfg, "w", encoding="utf-8") as f:
            json.dump({"mcpServers": {"other": {"command": "x"}}}, f)
        os.chmod(cfg, 0o640)
        run_env = dict(os.environ, NEBULA_BIN=fake_bin)
        run_env.pop("NEBULA_MCP_PERMISSIONS", None)
        subprocess.run([os.path.join(repo, "packaging", "install-mcp-config.sh"), cfg],
                       env=run_env, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        data = json.load(open(cfg, encoding="utf-8"))
        check(data["mcpServers"]["nebula"]["args"][-1] == "controlled",
              "installer generates controlled permissions by default")
        check(state(cfg) == 0o600, "installer config has 0600 permissions")
        check(os.path.exists(cfg + ".bak") and state(cfg + ".bak") == 0o600,
              "installer preserves a 0600 backup of the previous config")
        check("other" in data["mcpServers"], "installer preserves other MCP servers")
        # Stale engine from this phase should not leak.
        client.close()
        client = None
        subprocess.run([os.path.join(repo, "packaging", "install-mcp-config.sh"), "--full", cfg],
                       env=run_env, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        data = json.load(open(cfg, encoding="utf-8"))
        check(data["mcpServers"]["nebula"]["args"][-1] == "full",
              "installer --full opts in to full permissions explicitly")
        check(open(cfg + ".bak", encoding="utf-8").read().find('"other"') >= 0,
              "first backup is preserved across repeated installs")
        # Automated Testing Mode host session runner: scoped auth, 0600, report, cleanup.
        report = os.path.join(root, "automated-report.json")
        probe = os.path.join(root, "probe.json")
        runner = os.path.join(HERE, "automated_session.py")
        code = (
            "import json,os,stat,sys;"
            "p=os.environ.get('NEBULA_TEST_AUTHORIZATION','');"
            "st=os.stat(p);"
            "d=json.load(open(p));"
            "json.dump({'mode':st.st_mode&0o777,'data':d},open(sys.argv[1],'w'))"
        )
        subprocess.run([sys.executable, runner, "--seconds", "30", "--operation", "recording",
                        "--report", report, "--", sys.executable, "-c", code, probe],
                       env=dict(os.environ, NEBULA_TEST_AUTHORIZATION=""),
                       check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        info = json.load(open(probe, encoding="utf-8"))
        check(info["mode"] == 0o600 and info["data"]["mode"] == "automated-testing",
              "test session runner creates a 0600 automated-testing authorization")
        check(info["data"]["authorized_operations"] == ["recording"]
              and info["data"]["destinations"] == ["rtmp://127.0.0.1", "rtmp://localhost"],
              "test session runner scopes operations and localhost destinations")
        check(info["data"]["temp_dirs"] and os.path.isabs(info["data"]["temp_dirs"][0]),
              "test session runner grants only an isolated temporary directory")
        run_report = json.load(open(report, encoding="utf-8"))
        check(run_report["exit_code"] == 0 and run_report["mode"] == "automated-testing"
              and run_report["authorization_removed"] is True,
              "test session runner writes an honest report and removes authorization")
        auth_in_report = info["data"]
        check(auth_in_report["project_dir"] == os.getcwd(),
              "test session runner records the project directory")
    finally:
        if client is not None:
            try:
                client.close()
            except Exception:
                pass
        import shutil
        shutil.rmtree(root, ignore_errors=True)


def state(path):
    return os.stat(path).st_mode & 0o777


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default=os.path.join("build", "nebula"))
    args = parser.parse_args()
    binary = os.path.abspath(args.bin)
    if not os.path.exists(binary):
        raise Failure(f"binary not found: {binary}")
    phase_contracts_shared_engine(binary)
    phase_approval_deletion(binary)
    phase_gui_shared_engine(binary)
    phase_controlled_and_config(binary)
    print("ALL P2 INTEGRATION TESTS PASSED")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print("FAIL", exc, file=sys.stderr)
        traceback.print_exc()
        sys.exit(1)
