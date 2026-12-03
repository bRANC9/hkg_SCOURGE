#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# recover-no-ui.sh — put the factory home screen back when a launcher install left
# the screen dark.
#
# Symptom: after a combo run the AppHomeScreen process is alive (it even has a
# Wayland surface) but the display stays black.  The hub card is injected into the
# shared QHMI_HomeScreenMain_Advanced.qml; if anything in that block does not load
# on this unit, the whole Advanced page fails and the compositor shows nothing.
#
# What it does, in this order:
#   1. revert the launcher card (the patcher's own --revert, or its backup copy),
#   2. clear the QML caches so nothing renders from bytecode,
#   3. restart AppHomeScreen (dbus launch, then a kill + wait fallback),
#   4. leave a readable log and a result file on the stick.
# It touches nothing else: battery/wifi/tweaks/ambient/fake-engine/cand stay as
# they are.  Copy this file over run_stuff.sh at the stick root and replug.
set -u
PATH="${RECOVER_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}"
STICK=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LOG="$STICK/recover.log"
OUT="$STICK/recover_result.txt"
QML_ROOT=${RECOVER_QML_ROOT:-/app/share/AppHomeScreen}
QML_DIR="$QML_ROOT/qml_eco3.0"
ADV="HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
RW_DIR=${RECOVER_RW_DIR:-/rw_data/launcher}
PATCHER="$STICK/combo/launcher/payload/lib/card_page.sh"
: > "$LOG" 2>/dev/null
result() { : > "$OUT"; printf '%s ' "$@" >> "$OUT"; printf '\n' >> "$OUT"; }

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
die() { log "FAIL: $*"; result "status=FAIL reason=$1"; exit 1; }

A="$QML_DIR/$ADV"
[ -f "$A" ] || die "no_home_file"

# --- root rw -----------------------------------------------------------------
mount -o remount,rw / >> "$LOG" 2>&1 || true
if ! ( : > "$QML_DIR/.recover-probe" ) 2>/dev/null; then
    log "root is still read-only; trying settle retries"
    _i=0
    while [ "$_i" -lt 6 ]; do
        _i=$((_i + 1))
        mount -o remount,rw / >> "$LOG" 2>&1 || true
        ( : > "$QML_DIR/.recover-probe" ) 2>/dev/null && break
        sleep 1
    done
fi
rm -f "$QML_DIR/.recover-probe" 2>/dev/null || true
( : > "$QML_DIR/.recover-probe" ) 2>/dev/null || die "root_read_only"
rm -f "$QML_DIR/.recover-probe" 2>/dev/null || true

# --- revert the card ---------------------------------------------------------
card=absent
if ! grep -q "SCOURGE_LAUNCHER_CARD_260128" "$A" 2>/dev/null; then
    card=already_clean
    log "the home file carries no launcher card"
elif [ -f "$PATCHER" ]; then
    if sh "$PATCHER" --file "$A" --backup-dir "$RW_DIR/qml-backup" --revert >> "$LOG" 2>&1 \
       && ! grep -q "SCOURGE_LAUNCHER_CARD_260128" "$A" 2>/dev/null; then
        card=reverted
    else
        log "the patcher could not revert; falling back to its backup"
        card=failed
    fi
fi
if [ "$card" != "reverted" ] && [ "$card" != "already_clean" ]; then
    B="$RW_DIR/qml-backup/QHMI_HomeScreenMain_Advanced.qml"
    if [ -f "$B" ]; then
        _label=$(getfattr -n security.SMACK64 --only-values "$A" 2>/dev/null || true)
        cp -f "$B" "$A" || die "backup_copy_failed"
        [ -z "$_label" ] || setfattr -n security.SMACK64 -v "$_label" "$A" 2>/dev/null || true
        grep -q "SCOURGE_LAUNCHER_CARD_260128" "$A" 2>/dev/null && die "backup_still_has_card"
        card=restored_from_backup
    else
        die "no_backup"
    fi
fi
log "card=$card"

# --- caches ------------------------------------------------------------------
rm -rf /root/.cache/AppHomeScreen /root/.cache/qtshadercache /tmp/qmlcache \
       /tmp/qt-qml-cache 2>/dev/null || true

# --- restart the UI ----------------------------------------------------------
_launcher_pid=""
for _p in /proc/[0-9]*; do
    [ -r "$_p/comm" ] || continue
    [ "$(cat "$_p/comm" 2>/dev/null)" = "AppLauncher" ] || continue
    _launcher_pid="${_p#/proc/}"
    break
done
if [ -n "$_launcher_pid" ] && [ -r "/proc/$_launcher_pid/environ" ]; then
    for _v in DBUS_SESSION_BUS_ADDRESS XDG_RUNTIME_DIR WAYLAND_DISPLAY QT_QPA_PLATFORM; do
        _val=$(tr '\0' '\n' < "/proc/$_launcher_pid/environ" 2>/dev/null | grep "^$_v=" | head -n 1 | cut -d= -f2-)
        [ -n "$_val" ] && export "$_v=$_val"
    done
fi
_old=$(pidof AppHomeScreen 2>/dev/null | awk '{print $1}')
ui=not-attempted
if [ -n "$_old" ]; then
    kill -TERM "$_old" 2>/dev/null || true
    sleep 3
fi
if command -v dbus-send >/dev/null 2>&1; then
    dbus-send --session --type=method_call --dest=com.lge.avn.applauncher /Request \
        com.lge.avn.applauncher.request.launch int32:11 \
        string:AppHomeScreen string:/app/bin/AppHomeScreen >> "$LOG" 2>&1 || true
fi
_i=0
while [ "$_i" -lt 15 ]; do
    _i=$((_i + 1))
    _new=$(pidof AppHomeScreen 2>/dev/null | awk '{print $1}')
    if [ -n "$_new" ] && [ "$_new" != "$_old" ]; then
        ui="relaunched pid=$_new"
        break
    fi
    sleep 2
done
[ "$ui" = "not-attempted" ] && ui="not-running"
log "ui=$ui old=${_old:-none}"

# --- beeps (best effort) -----------------------------------------------------
for _t in start done; do
    [ -f "$STICK/beep-$_t.dat" ] || continue
    aplay "$STICK/beep-$_t.dat" >> "$LOG" 2>&1 || true
done

ui_token=$(printf '%s' "$ui" | tr ' ' '_')
result "status=OK" "card=$card" "ui=$ui_token" "log=$LOG"
log "=== recovery done: card=$card ui=$ui ==="
exit 0
