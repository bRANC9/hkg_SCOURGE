#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Launcher + Tweaks bundle installer: installs the hub first (it owns the
# tile grid), then Tweaks, then restarts the launcher UI so the tiles show
# up without waiting for the next deferred restart.  Each stage is the
# package's own USB tree (staged from payload/pkgs/), so a failure in one
# stage leaves the other installed and is reported per stage in the log.
set -u
USB_DIR=${USB_DIR:-}
[ -n "$USB_DIR" ] || USB_DIR=/media/usb
PAYLOAD="$USB_DIR/payload"
LOG="$USB_DIR/launcher-tweaks.log"
OUT="$USB_DIR/run_stuff_result.txt"
mkdir -p "$(dirname "$LOG")" 2>/dev/null || true
: > "$LOG" 2>/dev/null
log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
result() { : > "$OUT"; printf '%s ' "$@" >> "$OUT"; printf '\n' >> "$OUT"; }
fail() { echo "status=FAIL reason=$1" >> "$OUT"; log "FAIL: $1"; beep_n 3; exit 1; }

# Audible progress through the factory micom audio service (combo pattern):
# 1 beep = started, 5 beeps = bundle done, 3 beeps = failed.
BEEP_DBUS=/rw_data/clean/bin/dbus-send
beep_init() {
    [ -x "$BEEP_DBUS" ] && return 0
    _src=/usr/bin/dbus-send
    [ -x "$_src" ] || _src=/bin/dbus-send
    [ -x "$_src" ] || return 1
    mkdir -p /rw_data/clean/bin 2>/dev/null || return 1
    rm -f "$BEEP_DBUS" 2>/dev/null || true
    cp -f "$_src" "$BEEP_DBUS" 2>/dev/null || return 1
    chmod 755 "$BEEP_DBUS" 2>/dev/null || true
    chown root:root "$BEEP_DBUS" 2>/dev/null || true
    _label=$(cat /proc/self/attr/current 2>/dev/null | tr -d '\r\n')
    [ -n "$_label" ] && chsmack -e "$_label" "$BEEP_DBUS" 2>/dev/null || true
    [ -x "$BEEP_DBUS" ]
}
beep_once() {
    _b=$BEEP_DBUS
    [ -x "$_b" ] || _b=/usr/bin/dbus-send
    [ -x "$_b" ] || return 0
    "$_b" --system --print-reply --reply-timeout=1000 --dest=com.lge.car.micom \
        /com/lge/car/micom com.lge.car.micom.audio.SetBeepPlay \
        array:byte:0x00 >>"$LOG" 2>&1 && return 0
    sleep 0.3 2>/dev/null || sleep 1
    "$_b" --system --print-reply --reply-timeout=1000 --dest=com.lge.car.micom \
        /com/lge/car/micom com.lge.car.micom.audio.SetBeepPlay \
        array:byte:0x00 >>"$LOG" 2>&1 || true
}
beep_n() {
    _n=$1
    beep_init 2>/dev/null || true
    _i=0
    while [ "$_i" -lt "$_n" ]; do
        beep_once
        _i=$((_i + 1))
        if [ "$_i" -lt "$_n" ]; then
            sleep 0.5 2>/dev/null || sleep 1
        fi
    done
    return 0
}
beep_n 1
log "launcher+tweaks bundle started (usb=$USB_DIR)"

[ -d "$PAYLOAD/pkgs/launcher" ] && [ -d "$PAYLOAD/pkgs/tweaks" ] || fail bundle_payload_missing

stage_run() {
    _pkg=$1
    _stage="/tmp/lt-$_pkg"
    rm -rf "$_stage"; mkdir -p "$_stage" || fail "stage_mkdir:$_pkg"
    cp -a "$PAYLOAD/pkgs/$_pkg/." "$_stage/" 2>/dev/null || fail "stage_copy:$_pkg"
    # The tweaks installer insists on running at the SMACK floor label
    # (its own override is the supported path for a privileged context);
    # a combo/USB run normally already is that label.
    # A staged package tree may carry a force_menu marker (standalone
    # tweaks sticks replace the menus).  In a bundle/staged run the live
    # home screen belongs to the whole unit, so drop it and run as a
    # subset install: the menu verdict then keeps the launcher card.
    rm -f "$_stage/force_menu"
    ( cd "$_stage" && USB_DIR=$_stage SCOURGE_SUBSET_RUN=1 SCOURGE_FACTORY_TILES=1 TWEAKS_SMACK_SELF=_ sh ./run_stuff.sh >> "$LOG" 2>&1 )
    _rc=$?
    cat "$_stage/run_stuff_result.txt" >> "$LOG" 2>/dev/null || true
    rm -rf "$_stage"
    return $_rc
}

stage_run launcher || fail "stage_launcher"
log "stage launcher: OK"
stage_run tweaks || fail "stage_tweaks"
log "stage tweaks: OK"

# Belt and braces (combo master does the same): if a stage replaced the
# menu files without the launcher card, re-ensure it from the bundle.
if ! grep -q SCOURGE_LAUNCHER_CARD_260128 /app/share/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.qml 2>/dev/null; then
    if [ -f "$PAYLOAD/pkgs/launcher/card.sh" ]; then
        ( cd "$PAYLOAD/pkgs/launcher" && USB_DIR="$PAYLOAD/pkgs/launcher" sh ./card.sh >> "$LOG" 2>&1 ) \
            && log "card re-ensured" || log "WARNING: card re-ensure failed"
    fi
fi

# Both installers defer the UI restart; do it now so the hub and the
# Tweaks tile are live without waiting for the next deferred restart.
systemctl restart ApplicationLauncher.service >/dev/null 2>&1 || true
sleep 2
log "ApplicationLauncher restarted"

result "status=OK" "stages=launcher,tweaks" "ui_restart=done" "log=$LOG"
log "=== launcher+tweaks bundle done ==="
beep_n 5
exit 0
