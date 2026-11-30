#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# aa-disarm.sh — remove the trial marker and restore the vendor boot script.
set -u
BASE=${AA_RW_DIR:-/rw_data/aa}
ETC=${AA_ETC_DIR:-/etc}
LINK=${AA_VBTD_LINK:-/tmp/vbtd}
REAL=${1:-}
[ -n "$REAL" ] || REAL=$(cat "$BASE/vbtd_real" 2>/dev/null || true)
MARKER="$BASE/ARMED"
SCRIPT="$ETC/setup_bt_patchram.sh"
BACKUP="$BASE/backup/setup_bt_patchram.sh.orig"
LD_PRELOAD_FILE="$ETC/ld.so.preload"
LD_BACKUP="$BASE/backup/ld.so.preload.orig"
LOG="$BASE/aa_guard.log"

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }

if [ -f "$BASE/lib/install_io.sh" ]; then
    # shellcheck disable=SC1090
    . "$BASE/lib/install_io.sh"
    trap 'io_restore_root' EXIT
fi

rm -f "$MARKER" 2>/dev/null || true
if [ -f "$BASE/lib/install_io.sh" ]; then
    io_init >/dev/null 2>&1 || true
    io_settle_root >/dev/null 2>&1 || log "root did not settle writable"
fi
if [ -f "$BACKUP" ]; then
    if [ -f "$BASE/lib/install_io.sh" ]; then
        io_copy "$BACKUP" "$SCRIPT" || { log "restore failed: $SCRIPT"; exit 1; }
    else
        cp -f "$BACKUP" "$SCRIPT" 2>/dev/null || { log "restore failed: $SCRIPT"; exit 1; }
    fi
    chmod 755 "$SCRIPT" 2>/dev/null || true
    log "restored $SCRIPT from $BACKUP"
else
    log "no boot-script backup; only removed $MARKER"
fi
if [ -f "$LD_PRELOAD_FILE" ]; then
    if [ -f "$LD_BACKUP" ]; then
        if [ -f "$BASE/lib/install_io.sh" ]; then
            io_copy "$LD_BACKUP" "$LD_PRELOAD_FILE" || { log "restore failed: $LD_PRELOAD_FILE"; exit 1; }
        else
            cp -f "$LD_BACKUP" "$LD_PRELOAD_FILE" 2>/dev/null || { log "restore failed: $LD_PRELOAD_FILE"; exit 1; }
        fi
        log "restored $LD_PRELOAD_FILE from $LD_BACKUP"
    else
        _tmp="$LD_PRELOAD_FILE.aa.$$"
        grep -vxF "$BASE/bt/libaa_bootstrap.so" "$LD_PRELOAD_FILE" > "$_tmp" 2>/dev/null || true
        if [ -s "$_tmp" ]; then
            mv -f "$_tmp" "$LD_PRELOAD_FILE" 2>/dev/null || { log "cannot rewrite $LD_PRELOAD_FILE"; exit 1; }
        else
            rm -f "$_tmp" "$LD_PRELOAD_FILE" 2>/dev/null || true
            log "removed $LD_PRELOAD_FILE (empty after disarm)"
        fi
    fi
fi
if [ -n "$REAL" ]; then
    ln -sf "$REAL" "$LINK" 2>/dev/null || true
fi
log "disarmed real=${REAL:-unknown} link=$LINK"
exit 0
