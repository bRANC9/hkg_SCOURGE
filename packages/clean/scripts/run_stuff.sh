#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# SCOURGE_CLEAN_260128 - the cleaning package: remove every SCOURGE package
# from the unit with each package's own restore script, sweep what is left
# (store state, caches), then immediately reinstall the full set from the
# nested trees (combo order) and restart the launcher UI - one stick does
# a clean reset plus fresh install.  A clean-only marker file at the stick
# root skips the install phase.  Idempotent: missing pieces are skipped.
#
# Before deleting anything it backs up the Wi-Fi config (credentials) to
# <stick>/wifi-config.backup.conf and logs every step to clean.log.
set -u
USB_DIR=${USB_DIR:-}
[ -n "$USB_DIR" ] || USB_DIR=/media/usb
PAYLOAD="$USB_DIR/payload"
LOG="$USB_DIR/clean.log"
OUT="$USB_DIR/run_stuff_result.txt"
mkdir -p "$(dirname "$LOG")" 2>/dev/null || true
: > "$LOG" 2>/dev/null
log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
result() { : > "$OUT"; printf '%s ' "$@" >> "$OUT"; printf '\n' >> "$OUT"; }
fail() { echo "status=FAIL reason=$1" >> "$OUT"; log "FAIL: $1"; beep_n 3; exit 1; }
# Audible progress through the factory micom audio service (same proven
# pattern as the combo/disclaimer installers): 1 beep = started, 5 beeps =
# done, 3 beeps = failed.  Non-fatal: quiet where no audio service answers.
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
# The start beep above doubles as the "installer is running" signal: if
# you heard nothing, this script never started - check the stick layout
# (run_stuff.sh + payload/ at the root) before pulling it out.
log "clean started (usb=$USB_DIR)"

[ -d "$PAYLOAD/pkgs" ] || fail clean_payload_missing

# Preserve the Wi-Fi credentials before the wifi restore removes its state.
if [ -f /rw_data/wifi/config.conf ]; then
    cp -f /rw_data/wifi/config.conf "$USB_DIR/wifi-config.backup.conf" 2>/dev/null \
        && log "wifi config backed up to stick (wifi-config.backup.conf)" || true
fi

# Per-package restores with each package's own restore script.
cleaned=""
for pkg in wifi battery tweaks ambient fake-engine cand aa launcher; do
    src="$PAYLOAD/pkgs/$pkg"
    [ -f "$src/run_stuff_restore.sh" ] || { log "restore $pkg: skipped (not in package)"; continue; }
    stage="/tmp/clean-$pkg"
    rm -rf "$stage"; mkdir -p "$stage" || fail "stage_mkdir:$pkg"
    # wifi/tweaks restores refuse to run without their install-time backup
    # (backup/latest) - that is also exactly the state of a partial or
    # never-completed install this package exists to clear.  Seed an empty
    # latest so they proceed with their own file removal instead.
    case "$pkg" in
        wifi|tweaks) mkdir -p "/rw_data/$pkg/backup/latest" 2>/dev/null || true ;;
    esac
    cp -a "$src/." "$stage/" 2>/dev/null || { log "restore $pkg: stage copy failed"; continue; }
    if ( cd "$stage" && USB_DIR=$stage sh ./run_stuff_restore.sh >> "$LOG" 2>&1 ); then
        log "restore $pkg: OK"
        cleaned="$cleaned $pkg"
    else
        log "restore $pkg: finished with errors (see log above)"
        cleaned="$cleaned $pkg?"
    fi
    rm -rf "$stage"
done

# Sweep leftovers the restores do not own.
for u in scourge-store cand wifi-daemon regd luced fake-engine; do
    systemctl stop "$u" >/dev/null 2>&1 || true
    systemctl disable "$u" >/dev/null 2>&1 || true
done
rm -rf /rw_data/launcher/store /rw_data/cand/markers.txt 2>/dev/null || true
# Stale app manifests would resurrect tiles for removed apps on the next
# hub install; the apps/ directory itself is SCOURGE-created.
mount -o remount,rw / 2>/dev/null || true
rm -f /app/share/AppHomeScreen/qml_eco3.0/apps/*.app \
      /app/share/AppHomeScreen/qml_eco3.0/apps/apps.json 2>/dev/null || true
mount -o remount,ro / 2>/dev/null || true
rm -rf /root/.cache/AppHomeScreen /root/.cache/qtshadercache /root/.cache/qmlcache \
       /tmp/qmlcache /tmp/qt-qml-cache 2>/dev/null || true
# Reinstalling the hub (above) re-adds its card, so a remaining marker is
# expected again; only warn when nothing was installed.
# Reload the home screen from the final file state: the running process
# must not keep (or next load) QML files from the previous state.
sync 2>/dev/null || true

# Install phase: bring the full set back up from the nested trees, so
# one stick does clean -> install in a single run (skip with a clean-only
# marker file at the stick root).  The remaining packages install afterwards
# from their zips on the stick through the store daemon's USB scan.
installed=""
if [ ! -f "$USB_DIR/clean-only" ]; then
    for pkg in launcher battery wifi tweaks ambient fake-engine cand aa; do
        src="$PAYLOAD/pkgs/$pkg"
        [ -f "$src/run_stuff.sh" ] || { log "install $pkg: skipped (not in package)"; continue; }
        stage="/tmp/install-$pkg"
        rm -rf "$stage"; mkdir -p "$stage" || fail "stage_mkdir:$pkg"
        cp -a "$src/." "$stage/" 2>/dev/null || { log "install $pkg: stage copy failed"; continue; }
        rm -f "$stage/force_menu"
        # The AA installer arms its dormant bootstrap only when an aa_arm
        # marker sits in its USB root: carry the stick-root marker over.
        if [ "$pkg" = aa ] && [ -f "$USB_DIR/aa_arm" ]; then cp -f "$USB_DIR/aa_arm" "$stage/aa_arm" 2>/dev/null || true; fi
        if ( cd "$stage" && USB_DIR=$stage SCOURGE_SUBSET_RUN=1 SCOURGE_FACTORY_TILES=1 TWEAKS_SMACK_SELF=_ sh ./run_stuff.sh >> "$LOG" 2>&1 ); then
            log "install $pkg: OK"
            installed="$installed $pkg"
        else
            log "install $pkg: finished with errors (see log above)"
            installed="$installed $pkg?"
        fi
        rm -rf "$stage"
    done
fi

# If a stage replaced the menu files without the launcher card (tweaks
# with factory tiles off does), re-ensure it like the combo master.
if [ -n "$installed" ] && ! grep -q SCOURGE_LAUNCHER_CARD_260128 /app/share/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.qml 2>/dev/null; then
    if [ -f "$PAYLOAD/pkgs/launcher/card.sh" ]; then
        ( cd "$PAYLOAD/pkgs/launcher" && USB_DIR="$PAYLOAD/pkgs/launcher" sh ./card.sh >> "$LOG" 2>&1 ) \
            && log "card re-ensured" || log "WARNING: card re-ensure failed"
    fi
fi

# Reload the home screen from the final file state: the running process
# must not keep (or next load) QML files from the previous state.
if [ -z "$installed" ] && grep -q SCOURGE_LAUNCHER_CARD_260128 /app/share/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.qml 2>/dev/null; then
    log "WARNING: launcher card marker still present after restore"
fi
systemctl restart ApplicationLauncher.service >/dev/null 2>&1 || true
result "status=OK" "cleaned=$cleaned" "installed=$installed" "log=$LOG"
log "=== clean done:$cleaned ==="
# Five beeps = finished (same pattern as the combo installer).
beep_n 5
exit 0
