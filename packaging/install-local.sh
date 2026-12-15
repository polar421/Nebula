#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Install the current build for the current user and refresh the application menu.
#
# Usage: packaging/install-local.sh [build-dir] [prefix]
# Defaults: build-dir "build", prefix "$HOME/.local"
#
# The desktop entry gets the absolute path of the installed binary, so the menu
# works even when the prefix is not in PATH. Files are copied, never linked, so a
# rebuild can replace them while an older copy of the application is still running.
#
# Set NEBULA_SKIP_MENU_REFRESH=1 to skip the desktop and icon cache updates.
set -eu

build_dir=${1:-build}
prefix=${2:-"$HOME/.local"}

# makepkg and fakeroot set DESTDIR. Never write into the packager's home then.
if [ -n "${DESTDIR:-}" ]; then
    echo "DESTDIR is set; skipping the per-user install."
    exit 0
fi

if [ ! -f "$build_dir/cmake_install.cmake" ]; then
    echo "error: $build_dir is not a configured build directory" >&2
    exit 1
fi

# Make the prefix absolute before it is written into the menu entry.
mkdir -p "$prefix"
prefix=$(cd "$prefix" && pwd)
binary="$prefix/bin/nebula"
entry="$prefix/share/applications/nebula.desktop"

cmake --install "$build_dir" --prefix "$prefix"

# The installed entry comes from packaging/nebula.desktop with Exec=nebula.
# Replace that with the absolute path so the menu does not depend on PATH.
if [ -f "$entry" ]; then
    tmp="$entry.tmp.$$"
    awk -v exe="$binary" '
        /^Exec=/ { print "Exec=\"" exe "\""; next }
        { print }
    ' "$entry" > "$tmp"
    mv "$tmp" "$entry"
    chmod 0644 "$entry"
fi

if command -v desktop-file-validate >/dev/null 2>&1; then
    if ! desktop-file-validate "$entry"; then
        echo "error: $entry is not a valid desktop entry" >&2
        exit 1
    fi
fi

if [ "${NEBULA_SKIP_MENU_REFRESH:-0}" != "1" ]; then
    apps="$prefix/share/applications"
    icons="$prefix/share/icons/hicolor"
    # GNOME and other XDG menu implementations read this cache.
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database -q "$apps" >/dev/null 2>&1 || true
    fi
    if command -v gtk-update-icon-cache >/dev/null 2>&1 && [ -d "$icons" ]; then
        gtk-update-icon-cache -q -t -f "$icons" >/dev/null 2>&1 || true
    fi
    # KDE caches the menu in ksycoca. Rebuild it so the entry appears at once.
    if command -v kbuildsycoca6 >/dev/null 2>&1; then
        kbuildsycoca6 >/dev/null 2>&1 || true
    elif command -v kbuildsycoca5 >/dev/null 2>&1; then
        kbuildsycoca5 >/dev/null 2>&1 || true
    fi
fi

echo "Nebula installed in $prefix: the application menu starts this build."
