#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host-side Automated Testing Mode session runner.

The user (host) starts this script. It creates a short-lived, user-owned 0600
authorization file, gives it to the child process through
NEBULA_TEST_AUTHORIZATION, runs one command, writes a JSON report and removes
the authorization file. Nebula itself can never create or extend the file.

Only localhost RTMP destinations are allowed. Production recordings, public
credentials and public broadcasts are never authorized by this mode.
"""
import argparse
import datetime as dt
import json
import os
import secrets
import shutil
import stat
import subprocess
import sys
import tempfile
import time

OPS = ("recording", "streaming", "all-test")


def utc(ts):
    return dt.datetime.fromtimestamp(ts, dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def main():
    parser = argparse.ArgumentParser(description="Run one command in a scoped Automated Testing Mode session")
    parser.add_argument("--seconds", type=int, default=300, help="authorization lifetime, 5-3600 seconds")
    parser.add_argument("--operation", action="append", choices=OPS,
                        help="authorized test operation; default recording (repeatable)")
    parser.add_argument("--project-dir", default=os.getcwd())
    parser.add_argument("--report", help="report JSON path (default inside the session directory)")
    parser.add_argument("--session-root", help="isolated temporary root (default new mkdtemp)")
    parser.add_argument("--keep", action="store_true", help="keep the session directory and authorization file")
    parser.add_argument("command", nargs=argparse.REMAINDER,
                        help="command to run after --")
    args = parser.parse_args()

    command = args.command
    if command and command[0] == "--":
        command = command[1:]
    if not command:
        parser.error("a command is required after --")
    seconds = max(5, min(3600, int(args.seconds)))
    operations = args.operation or ["recording"]
    if "credentials" in operations:
        parser.error("Automated Testing Mode never authorizes production credentials")
    root = args.session_root or tempfile.mkdtemp(prefix="nebula-test-session-")
    root = os.path.abspath(root)
    os.makedirs(root, mode=0o700, exist_ok=True)
    os.chmod(root, 0o700)
    started = time.time()
    session_id = "test-" + secrets.token_hex(6)
    auth_path = os.path.join(root, "authorization.json")
    auth = {
        "mode": "automated-testing",
        "session_id": session_id,
        "project_dir": os.path.abspath(args.project_dir),
        "expires_at": utc(started + seconds),
        "authorized_operations": operations,
        "temp_dirs": [root],
        "destinations": ["rtmp://127.0.0.1", "rtmp://localhost"],
        "allow_build": True,
        "allow_restart": True,
        "allow_auto_fix": False,
        "allow_git": False,
        "allow_code_edits": True,
    }
    with open(auth_path, "w", encoding="utf-8") as f:
        json.dump(auth, f, indent=2)
    os.chmod(auth_path, stat.S_IRUSR | stat.S_IWUSR)
    env = dict(os.environ)
    env["NEBULA_TEST_AUTHORIZATION"] = auth_path
    env["NEBULA_TEST_SESSION_ID"] = session_id
    exit_code = None
    error = ""
    try:
        proc = subprocess.run(command, env=env)
        exit_code = proc.returncode
    except OSError as exc:
        error = str(exc)
        exit_code = 127
    ended = time.time()
    report = {
        "mode": "automated-testing",
        "session_id": session_id,
        "command": command,
        "project_dir": auth["project_dir"],
        "authorized_operations": operations,
        "temp_dirs": auth["temp_dirs"],
        "destinations": auth["destinations"],
        "started_at": utc(started),
        "ended_at": utc(ended),
        "duration_seconds": round(ended - started, 3),
        "exit_code": exit_code,
        "error": error,
        "authorization_removed": not args.keep,
        "note": "Scoped localhost/temp test session only. No production folder, production credential or public broadcast was authorized.",
    }
    report_path = os.path.abspath(args.report) if args.report else os.path.join(root, "report.json")
    os.makedirs(os.path.dirname(report_path) or ".", exist_ok=True)
    with open(report_path, "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)
        f.write("\n")
    if not args.keep:
        try:
            os.unlink(auth_path)
        except OSError:
            pass
    print(json.dumps({"session_id": session_id, "exit_code": exit_code, "report": report_path}))
    if exit_code != 0:
        sys.exit(exit_code if 0 < exit_code < 256 else 1)


if __name__ == "__main__":
    main()
