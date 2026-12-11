#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# TARGET: Ioniq 5 Gen5W_L 260128; manual one-shot diagnostic, not autostart.
# Run only as root on the owner's parked vehicle after stopping ApplicationLauncher.service.
# This copies the observer to /rw_data and runs AppLauncher with a scoped preload;
# it does not edit AppLauncher.sh, /etc/ld.so.preload, MODE, or combo.
set -eu

fail() { printf 'aa-observer-launch: ERROR: %s\n' "$*" >&2; exit 1; }
log() { printf 'aa-observer-launch: %s\n' "$*"; }

[ "$(id -u)" = 0 ] || fail "run as root via the owner's approved SSH/session"
[ "$#" -eq 1 ] || fail "usage: $0 /path/to/libaa_native_wifi_callback_observer.so"
OBSERVER_SOURCE=$1
HU_ROOT=${AA_OBSERVER_HU_ROOT:-/}
HU_ROOT=${HU_ROOT%/}
RW_DIR=${AA_OBSERVER_RW_DIR:-/rw_data}
SYSTEMCTL_BIN=${AA_OBSERVER_SYSTEMCTL:-systemctl}
APP_LAUNCHER="$HU_ROOT/app/bin/AppLauncher"
APP_LAUNCHER_SH="$HU_ROOT/app/bin/AppLauncher.sh"
APP_PROJECTION="$HU_ROOT/app/bin/AppProjection"
LIBLINUX="$HU_ROOT/app/lib/liblinux-head-unit.so"
OBSERVER_DEST="$RW_DIR/aa-native-wifi-callback-observer.so"
OBSERVER_LOG="$RW_DIR/aa-native-wifi-callback-observer.log"

verify_sha256() {
    file=$1 expected=$2 label=$3
    [ -f "$file" ] || fail "$label missing: $file"
    output=$(sha256sum "$file" 2>/dev/null) || fail "cannot hash $label"
    actual=${output%% *}
    [ "$actual" = "$expected" ] || fail "$label hash mismatch ($actual)"
}

verify_sha256 "$APP_LAUNCHER_SH" dc9487eb2f18218f20715881ea80011e597a29b778fc37ba754d90a8c4d4e39d AppLauncher.sh
verify_sha256 "$APP_PROJECTION" 8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3 AppProjection
verify_sha256 "$LIBLINUX" 11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267 liblinux-head-unit.so
verify_sha256 "$OBSERVER_SOURCE" 6138a40af5ad63c1bded28416fad3e408a3ea44ddf1624b5d8ce5d009c44a4df observer
[ -x "$APP_LAUNCHER" ] || fail "AppLauncher is not executable"
[ -d "$RW_DIR" ] && [ -w "$RW_DIR" ] || fail "$RW_DIR is not writable"
MOUNTS_FILE=${AA_OBSERVER_MOUNTS_FILE:-/proc/mounts}
[ -r "$MOUNTS_FILE" ] || fail "cannot read mount table"
rw_mounted=0
while IFS= read -r mount_line; do
    set -- $mount_line
    [ "$#" -ge 2 ] || continue
    [ "$2" = "$RW_DIR" ] && rw_mounted=1
done < "$MOUNTS_FILE"
[ "$rw_mounted" = 1 ] || fail "$RW_DIR is not mounted"
[ ! -L "$OBSERVER_DEST" ] || fail "observer destination is a symlink"
[ ! -L "$OBSERVER_LOG" ] || fail "observer log is a symlink"
[ ! -L "$OBSERVER_LOG" ] || fail "observer log is a symlink"

command -v "$SYSTEMCTL_BIN" >/dev/null 2>&1 || fail "systemctl unavailable; refusing to run alongside stock launcher"
service_state=$("$SYSTEMCTL_BIN" is-active ApplicationLauncher.service 2>/dev/null || true)
[ "$service_state" = inactive ] || fail "ApplicationLauncher.service must be inactive (reported: ${service_state:-unknown})"
for process in /proc/[0-9]*/exe; do
    [ -e "$process" ] || continue
    executable=$(readlink "$process" 2>/dev/null) || continue
    case "$executable" in
        "$APP_LAUNCHER"|"$APP_PROJECTION") fail "AppLauncher/AppProjection still running: $executable" ;;
    esac
done

# Copy to a fresh inode then rename on the same filesystem; never cp -f over a mapped DSO.
temporary=$(mktemp "$RW_DIR/.aa-observer.XXXXXX") || fail "cannot create observer temp file"
trap 'rm -f "$temporary" 2>/dev/null || true' EXIT HUP INT TERM
cp "$OBSERVER_SOURCE" "$temporary" || fail "observer copy failed"
chmod 0644 "$temporary" || fail "observer chmod failed"
verify_sha256 "$temporary" 6138a40af5ad63c1bded28416fad3e408a3ea44ddf1624b5d8ce5d009c44a4df copied-observer
mv -f "$temporary" "$OBSERVER_DEST" || fail "atomic observer install failed"
trap - EXIT HUP INT TERM

umask 077
: >> "$OBSERVER_LOG" || fail "cannot open observer log"
chmod 0600 "$OBSERVER_LOG" || fail "cannot restrict observer log permissions"
printf '\n=== observer session start %s ===\n' "$(date -u +%Y%m%dT%H%M%SZ)" >> "$OBSERVER_LOG"

# Mirror the pinned AppLauncher.sh environment, preserving EGL and adding only this observer.
export QV4_MM_MAX_CHUNK_SIZE=16384
export LD_LIBRARY_PATH="$HU_ROOT/app/lib:/navi/navi/Lib"
export LD_PRELOAD="/usr/lib/libEGL.so.1:$OBSERVER_DEST"
export AA_WIFI_OBSERVER_TRACE_LOADS=1
export XDG_RUNTIME_DIR=/var/run/user/root
export QT_QPA_PLATFORM=wayland
export QV4_NO_SSA=1
export QV4_FORCE_INTERPRETER=1
cd "$HU_ROOT/app/bin" || fail "cannot enter AppLauncher directory"
log "starting AppLauncher 3 with AppProjection-filtered observer; no global preload changed"
set +e
"$APP_LAUNCHER" 3
status=$?
set -e
printf '=== observer session end %s rc=%s ===\n' "$(date -u +%Y%m%dT%H%M%SZ)" "$status" >> "$OBSERVER_LOG"
log "AppLauncher returned rc=$status; manually restart ApplicationLauncher.service to restore stock launcher"
exit "$status"
