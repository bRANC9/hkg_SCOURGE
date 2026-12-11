#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# Read-only D-Bus cluster capture for the parked-car HUD Nav diag gate.
# Records the AppProjection cluster-data traffic on the system and session
# buses while wired CarPlay/Android Auto (or factory navigation) plays, so
# the cluster variant and frame flow can be derived from our own capture
# instead of guessing. Writes only the log file; sends nothing.
#
# Usage (root, on the unit): sh capture-cluster-bus.sh [seconds] [outfile]
# Default outfile: /rw_data/hudnav/cluster-bus.log
set -u
SECS=${1:-120}
OUT=${2:-/rw_data/hudnav/cluster-bus.log}
case "$SECS" in ''|*[!0-9]*) echo "seconds must be numeric" >&2; exit 2;; esac
[ "$(id -u)" = 0 ] || { echo "run as root on the HU" >&2; exit 1; }
command -v dbus-monitor >/dev/null 2>&1 || { echo "dbus-monitor unavailable" >&2; exit 1; }
mkdir -p "$(dirname "$OUT")"
# The session-bus address lives in AppProjection's environment; read it from
# /proc so the capture also works when no launcher env file exists.
SESSION_ADDR=
for pid in $(pidof AppProjection 2>/dev/null || true); do
    addr=$(tr '\0' '\n' < "/proc/$pid/environ" 2>/dev/null | sed -n 's/^DBUS_SESSION_BUS_ADDRESS=//p' | head -n 1)
    [ -n "$addr" ] && { SESSION_ADDR=$addr; break; }
done
: > "$OUT"
echo "=== system bus $(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || echo unknown-time) ===" >> "$OUT"
dbus-monitor --system \
    "interface='com.lge.car.micom.can'" \
    "interface='com.lge.car.micom.ihu'" \
    "interface='com.lge.car.micom.cem'" \
    "interface='com.lge.car.micom.audio'" \
    "interface='com.lge.hkmc.avn.appprojection'" >> "$OUT" 2>&1 &
sys_pid=$!
sess_pid=
if [ -n "$SESSION_ADDR" ]; then
    echo "=== session bus ===" >> "$OUT"
    DBUS_SESSION_BUS_ADDRESS=$SESSION_ADDR dbus-monitor --session \
        "interface='com.lge.hkmc.avn.appprojection'" >> "$OUT" 2>&1 &
    sess_pid=$!
else
    echo "=== session bus unavailable (no AppProjection environ address) ===" >> "$OUT"
fi
sleep "$SECS"
kill "$sys_pid" $sess_pid 2>/dev/null || true
wait "$sys_pid" 2>/dev/null || true
[ -n "$sess_pid" ] && wait "$sess_pid" 2>/dev/null || true
echo "capture_cluster_bus lines=$(wc -l < "$OUT") out=$OUT"
for iface in com.lge.car.micom.can com.lge.car.micom.ihu com.lge.car.micom.cem com.lge.car.micom.audio com.lge.hkmc.avn.appprojection; do
    printf 'capture_cluster_bus iface=%s hits=%s\n' "$iface" "$(grep -c "$iface" "$OUT" || true)"
done
