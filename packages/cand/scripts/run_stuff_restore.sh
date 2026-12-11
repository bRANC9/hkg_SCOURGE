#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# CAND restore: stop and remove only what run_stuff.sh installed.
#
# The page is injected into the LIVE Advanced file, so removing the files alone
# would leave two dangling references (CanTile/CanPage) and the home screen
# would fail to load.  The blocks are therefore taken back out by marker with the
# same brace-matched injector the installer used, one block at a time (a
# whole-file --revert would also drop the battery/wifi/tweaks injections).
#
# Order matters: the root has to be writable before the file is touched (the
# injector replaces the file atomically and has no rw guarantee of its own, so
# every attempt is wrapped in io_ensure_rw + retry - the vendor firmware
# remounts / read-only on its own schedule).
set -u
PATH=${CAND_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}
USB_DIR=${USB_DIR:-/media/usb}
PAYLOAD="$USB_DIR/payload"
RW_DIR=${CAND_RW_DIR:-/rw_data/cand}
SERVICE=${CAND_SERVICE:-/etc/systemd/system/cand.service}
QML_ROOT=${CAND_QML_ROOT:-/app/share/AppHomeScreen}
QML_DIR="$QML_ROOT/qml_eco3.0"
ADV="$QML_DIR/HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
LOG="$RW_DIR/restore.log"
OUT="$USB_DIR/restore_result.txt"
mkdir -p "$RW_DIR" 2>/dev/null || true
: > "$LOG" 2>/dev/null
log(){ echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }

# qml_inject.sh lives on the stick payload; /rw_data was just removed, so it has
# to come from the payload (a restore without the stick is not supported).
INJECT=""
for _cand_candidate in "${CAND_INJECT:-}" "$PAYLOAD/lib/qml_inject.sh" \
                       /rw_data/ambient/lib/qml_inject.sh; do
    [ -n "$_cand_candidate" ] || continue
    [ -f "$_cand_candidate" ] && { INJECT=$_cand_candidate; break; }
done

# Remount/restore contract for the read-only rootfs, when the helper is present.
IO_OK=0
if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
    . "$PAYLOAD/lib/install_io.sh"
    if io_init; then
        IO_OK=1
        trap 'io_restore_root || true' EXIT
        io_settle_root || log "restore: root did not settle writable"
    else
        log "restore: install_io could not identify the root mount"
    fi
fi

cand_marker_count() {
    _n=$(grep -c "$1" "$2" 2>/dev/null || true)
    case "$_n" in ''|*[!0-9]*) _n=0 ;; esac
    echo "$_n"
}

# One block per call, re-ensuring the write before each attempt.
cand_remove_block() {
    _marker=$1
    _before=$(cand_marker_count "$_marker" "$ADV")
    _try=0
    while [ "$_try" -lt 3 ]; do
        _try=$((_try + 1))
        [ "$IO_OK" = 1 ] && io_ensure_rw >> "$LOG" 2>&1 || true
        QML_INJECT_IO_LIB="$PAYLOAD/lib/install_io.sh" \
        sh "$INJECT" --file "$ADV" --backup-dir "$RW_DIR/qml-backup" \
            --remove-marker "$_marker" >> "$LOG" 2>&1 || \
            log "restore: injector exited non-zero for $_marker (attempt $_try)"
        _after=$(cand_marker_count "$_marker" "$ADV")
        [ "$_after" -lt "$_before" ] && return 0
        log "restore: $_marker still present after attempt $_try"
        sleep 1
    done
    return 1
}

# The page-capacity patch is reverted first: it replaced existing lines, so the
# only clean undo is its own backup (marker removal cannot help there).
card_done=none
CARD_PATCHER="${CAND_CARD_PATCHER:-$PAYLOAD/lib/card_page.sh}"
# The launcher now owns the hub card (single-source since the cand dedup):
# never revert/delete it here - that would take the whole hub down with cand.
if [ -f "$ADV" ] && grep -q "SCOURGE_LAUNCHER_CARD_260128" "$ADV" 2>/dev/null; then
    card_done=kept-launcher
    log "restore: launcher card present - hub card left untouched"
elif [ -f "$ADV" ] && grep -q "CAND_CARD_260128" "$ADV" 2>/dev/null && [ -f "$CARD_PATCHER" ]; then
    if [ "$IO_OK" = 1 ]; then io_ensure_rw >> "$LOG" 2>&1 || true; fi
    if sh "$CARD_PATCHER" --file "$ADV" --backup-dir "$RW_DIR/qml-backup" \
            --revert >> "$LOG" 2>&1; then
        card_done=reverted
    else
        card_done="failed (rc=$?)"
        log "restore: card revert failed"
    fi
elif [ -f "$CARD_PATCHER" ]; then
    card_done=none
else
    card_done=no_patcher
fi

qml_done=none
if [ -f "$ADV" ] && [ -n "$INJECT" ]; then
    qml_done=reverted
    # One tile block per grid page carries the same marker, and --remove-marker
    # takes out exactly one brace-matched block: loop until each marker is gone.
    for _marker in CAND_TILE_260128 CAND_PAGE_260128; do
        _n=0
        while [ "$(cand_marker_count "$_marker" "$ADV")" -gt 0 ]; do
            _n=$((_n + 1))
            if [ "$_n" -gt 6 ]; then
                qml_done="partial ($_marker)"
                log "restore: $_marker still present after 6 removals"
                break
            fi
            if ! cand_remove_block "$_marker"; then
                qml_done="partial ($_marker)"
                break
            fi
            log "restore: removed $_marker ($_n)"
        done
    done
elif [ -f "$ADV" ]; then
    qml_done=no_injector
    log "restore: qml_inject.sh not on the stick; the Advanced file still references CanPage/CanTile"
fi

systemctl stop cand.service >/dev/null 2>&1 || true
systemctl disable cand.service >/dev/null 2>&1 || true
rm -f "$SERVICE" 2>/dev/null || true
systemctl daemon-reload >/dev/null 2>&1 || true

rm -f "$QML_DIR/HomeScreen/CanPage.qml" 2>/dev/null || true
# ScourgeAppsPage/Registry are launcher-owned hub files: never remove them here.
rm -f "$QML_DIR/component/CanTile.qml" 2>/dev/null || true
rm -f "$QML_DIR/component/SCanModel.qml" 2>/dev/null || true
# The shared component set stays: other packages' pages use it.

# A cached home screen keeps rendering the removed tile.
rm -rf /root/.cache/AppHomeScreen /root/.cache/qtshadercache \
       /tmp/qmlcache /tmp/qt-qml-cache 2>/dev/null || true
rm -rf "$RW_DIR" 2>/dev/null || true

{
  echo "CAND_RESTORE"
  echo "time=$(date -u 2>/dev/null)"
  echo "status=OK removed=cand.service,CanPage.qml,CanTile.qml,SCanModel.qml,$RW_DIR qml=$qml_done card=$card_done"
  echo "hint=the home screen shows the change after the next UI restart/reboot"
} > "$OUT"
exit 0
