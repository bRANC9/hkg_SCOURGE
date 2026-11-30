#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Run manually over SSH after AA/CarPlay is connected. This probe observes route
# request method/signal headers; it never patches processes or writes CAN frames.
set -u
PATH="/bin:/sbin:/usr/bin:/usr/sbin"
export PATH LC_ALL=C LANG=C
OUT=/rw_data/aa/aa_route_probe.txt
RAW_SYSTEM="/tmp/scourge-aa-route-system.$$.log"
RAW_SESSION="/tmp/scourge-aa-route-session.$$.log"
SYSTEM_PID=""
SESSION_PID=""
SESSION_ADDR=""
cleanup() {
    [ -z "$SYSTEM_PID" ] || kill -TERM "$SYSTEM_PID" 2>/dev/null || true
    [ -z "$SESSION_PID" ] || kill -TERM "$SESSION_PID" 2>/dev/null || true
    rm -f "$RAW_SYSTEM" "$RAW_SESSION" 2>/dev/null || true
}
trap cleanup EXIT HUP INT TERM
if [ "$(id -u 2>/dev/null || echo 1)" != 0 ]; then
    echo "Run this probe as root (SSH account car is expected to be UID 0)." >&2
    exit 2
fi
mkdir -p "$(dirname "$OUT")" 2>/dev/null || exit 1
APP_PID=$(pidof AppProjection 2>/dev/null | awk '{print $1}')
if [ -n "$APP_PID" ] && [ -r "/proc/$APP_PID/environ" ]; then
    SESSION_ADDR=$(tr '\0' '\n' < "/proc/$APP_PID/environ" 2>/dev/null | sed -n 's/^DBUS_SESSION_BUS_ADDRESS=//p' | head -n 1)
fi
{
    echo "SCOURGE_AA_ROUTE_PROBE"
    echo "time=$(date -u 2>/dev/null)"
    echo "firmware=$(cat /etc/version.txt 2>/dev/null || echo unavailable)"
    echo "Run after connecting AA/CarPlay; start or refresh a route during the next 12 seconds."
    echo "Only D-Bus message headers are saved; message bodies and route destinations are omitted."
    echo "--- binary fingerprints"
    for BIN in /app/bin/AppProjection /app/bin/iAP2Service-2.0 /app/lib/liblinux-head-unit.so /app/lib/libreceiver-lib.so; do
        if [ -f "$BIN" ]; then
            sha256sum "$BIN" 2>/dev/null || md5sum "$BIN" 2>/dev/null
        else
            echo "missing $BIN"
        fi
    done
    echo "--- target processes and relevant maps"
    FOUND=0
    for PROC in /proc/[0-9]*; do
        [ -r "$PROC/comm" ] || continue
        EXE=$(readlink -f "$PROC/exe" 2>/dev/null)
        case "$EXE" in
            /app/bin/AppProjection|/app/bin/iAP2Service-2.0) ;;
            *) continue ;;
        esac
        FOUND=1
        PID=$(printf '%s\n' "$PROC" | cut -d/ -f3)
        echo "process=$(cat "$PROC/comm" 2>/dev/null) pid=$PID exe=$EXE"
        echo "  cmdline=$(tr '\0' ' ' < "$PROC/cmdline" 2>/dev/null | cut -c1-180)"
        if [ -r "$PROC/environ" ] && tr '\0' '\n' < "$PROC/environ" 2>/dev/null | grep -q '^DBUS_SESSION_BUS_ADDRESS='; then
            echo "  session_bus_address=present"
        else
            echo "  session_bus_address=absent"
        fi
        grep -E '/app/bin/AppProjection|/app/bin/iAP2Service|/app/lib/liblinux-head-unit\.so|/app/lib/libreceiver-lib\.so' "$PROC/maps" 2>/dev/null | head -n 32 | sed 's/^/  map /'
    done
    [ "$FOUND" = 1 ] || echo "AppProjection/iAP2Service process not running"
    echo "--- route-related strings in AppProjection"
    if command -v strings >/dev/null 2>&1 && [ -f /app/bin/AppProjection ]; then
        strings -a /app/bin/AppProjection 2>/dev/null | grep -iE 'ask_navi_route_guide_application|set_navi_route_guide_application|navi_route_guide_application|onNaviRouteGuideApplication|onCarplayRequestTBT|NavigationStatusEndpoint|InstrumentCluster' | sort -u | head -n 50 || true
    else
        echo "strings or AppProjection unavailable"
    fi
    echo "--- relevant D-Bus owners"
    busctl --system --no-pager list --no-legend 2>/dev/null | grep -iE 'appprojection|appnavi|carplay|navigation' | head -n 20 || true
    if [ -n "$SESSION_ADDR" ]; then
        DBUS_SESSION_BUS_ADDRESS="$SESSION_ADDR" busctl --user --no-pager list --no-legend 2>/dev/null | grep -iE 'appprojection|appnavi|carplay|navigation' | head -n 20 || true
    else
        echo "AppProjection session bus address unavailable"
    fi
} > "$OUT" 2>&1

RULE1="type='method_call',member='ask_navi_route_guide_application'"
RULE2="type='method_call',member='set_navi_route_guide_application'"
RULE3="type='signal',member='navi_route_guide_application'"
RULE4="type='signal',member='onNaviRouteGuideApplication'"
RULE5="type='method_call',member='onCarplayRequestTBT'"
RULE6="type='method_call',interface='com.lge.hkmc.avn.appprojection'"
RULE7="type='method_call',interface='com.lge.hkmc.avn.tms.gis.CarPlayConnection'"
if command -v dbus-monitor >/dev/null 2>&1; then
    dbus-monitor --system "$RULE1" "$RULE2" "$RULE3" "$RULE4" "$RULE5" "$RULE6" "$RULE7" > "$RAW_SYSTEM" 2>&1 &
    SYSTEM_PID=$!
    if [ -n "$SESSION_ADDR" ]; then
        DBUS_SESSION_BUS_ADDRESS="$SESSION_ADDR" dbus-monitor --session \
            "$RULE1" "$RULE2" "$RULE3" "$RULE4" "$RULE5" "$RULE6" "$RULE7" > "$RAW_SESSION" 2>&1 &
        SESSION_PID=$!
    fi
    echo "--- D-Bus route trace (12 seconds; headers only)" >> "$OUT"
    sleep 12
    [ -z "$SYSTEM_PID" ] || kill -TERM "$SYSTEM_PID" 2>/dev/null || true
    [ -z "$SESSION_PID" ] || kill -TERM "$SESSION_PID" 2>/dev/null || true
    sleep 1
    [ -z "$SYSTEM_PID" ] || { kill -0 "$SYSTEM_PID" 2>/dev/null && kill -KILL "$SYSTEM_PID" 2>/dev/null; } || true
    [ -z "$SESSION_PID" ] || { kill -0 "$SESSION_PID" 2>/dev/null && kill -KILL "$SESSION_PID" 2>/dev/null; } || true
    [ -z "$SYSTEM_PID" ] || wait "$SYSTEM_PID" 2>/dev/null || true
    [ -z "$SESSION_PID" ] || wait "$SESSION_PID" 2>/dev/null || true
    HITS=$( { grep -iE '^(method call|signal|method return|error)' "$RAW_SYSTEM" "$RAW_SESSION" 2>/dev/null || true; } | grep -iE 'navi|navigation|route|guidance|cluster|appprojection|carplayconnection' | head -n 80 || true)
    if [ -n "$HITS" ]; then
        printf '%s\n' "$HITS" >> "$OUT"
    else
        echo "no matching route-related D-Bus message observed during the capture" >> "$OUT"
    fi
else
    echo "dbus-monitor unavailable; live route request trace not collected" >> "$OUT"
fi
cleanup
trap - EXIT HUP INT TERM
cat "$OUT"
printf '\nreport saved: %s\n' "$OUT"
