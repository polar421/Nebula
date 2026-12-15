#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Add Nebula to the user-wide Freebuff MCP configuration without touching
# other servers. A backup is written next to the file.
#
# Usage: packaging/install-mcp-config.sh [--full|--permissions LEVEL] [config-path]
# Default: controlled permissions, ~/.agents/mcp.json
# Opt in to full permissions explicitly with --full, --permissions full or
# NEBULA_MCP_PERMISSIONS=full.
set -eu

config="$HOME/.agents/mcp.json"
permissions="${NEBULA_MCP_PERMISSIONS:-controlled}"
while [ "$#" -gt 0 ]; do
    case "$1" in
        --full)
            permissions=full
            shift
            ;;
        --permissions)
            if [ "$#" -lt 2 ]; then
                echo "error: --permissions needs controlled, read-only or full" >&2
                exit 2
            fi
            permissions="$2"
            shift 2
            ;;
        --permissions=*)
            permissions="${1#--permissions=}"
            shift
            ;;
        --help|-h)
            echo "Usage: $0 [--full|--permissions controlled|read-only|full] [config-path]"
            exit 0
            ;;
        -*)
            echo "error: unknown option: $1" >&2
            exit 2
            ;;
        *)
            config="$1"
            shift
            ;;
    esac
done
case "$permissions" in
    controlled|read-only|full) ;;
    *)
        echo "error: permissions must be controlled, read-only or full" >&2
        exit 2
        ;;
esac
binary=${NEBULA_BIN:-"$HOME/.local/bin/nebula"}

if [ ! -x "$binary" ]; then
    echo "error: $binary is not executable; build and install Nebula first" >&2
    exit 1
fi

python3 - "$config" "$binary" "$permissions" <<'PY'
import json
import os
import stat
import sys
import tempfile

path, binary, permissions = sys.argv[1], sys.argv[2], sys.argv[3]
data = {}
if os.path.exists(path):
    with open(path, "r", encoding="utf-8") as f:
        data = json.load(f)
    backup = path + ".bak"
    # Keep the first pre-merge file; a later run must not replace it with a
    # file that already contains Nebula.
    if not os.path.exists(backup):
        with open(path, "rb") as src, open(backup, "wb") as dst:
            dst.write(src.read())
        os.chmod(backup, 0o600)
servers = data.setdefault("mcpServers", {})
servers["nebula"] = {
    "command": binary,
    "args": ["mcp", "--permissions", permissions],
    "env": {"QT_QPA_PLATFORM": "offscreen"},
}
os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
fd, tmp = tempfile.mkstemp(prefix="mcp.", dir=os.path.dirname(path) or ".")
try:
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
        f.write("\n")
    os.chmod(tmp, stat.S_IRUSR | stat.S_IWUSR)
    os.replace(tmp, path)
finally:
    if os.path.exists(tmp):
        os.unlink(tmp)
print("Nebula added to", path, "with", permissions, "permissions")
PY
