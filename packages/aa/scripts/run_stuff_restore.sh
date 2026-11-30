#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# AA_BOOTSTRAP_RESTORE_REV=1
# Remove the dormant AA bootstrap payload.  vbtd and WiFi are untouched.
set -u
PATH="${AA_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}"
USB_DIR="${USB_DIR:-/media/usb}"
RW_DIR="${AA_RW_DIR:-/rw_data/aa}"
LOG="$RW_DIR/restore.log"
OUT="$USB_DIR/run_stuff_result.txt"

mkdir -p "$RW_DIR" 2>/dev/null
: > "$LOG" 2>/dev/null

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
result() {
    {
        echo "AA_BOOTSTRAP_RESTORE"
        echo "time=$(date -u 2>/dev/null)"
        echo "$@"
    } > "$OUT" 2>&1
    cp -f "$OUT" "$RW_DIR/restore_result.txt" 2>/dev/null
}
fail() { log "FAIL: $*"; result "status=FAIL" "error=$*"; exit 1; }

log "=== AA bootstrap restore start ==="
rm -f "$RW_DIR/bt/libaa_bootstrap.so" || fail "cannot remove libaa_bootstrap.so"
rm -f "$RW_DIR/ACTIVATION.txt" || true
rmdir "$RW_DIR/bt" 2>/dev/null || true
result "status=OK" "removed=$RW_DIR/bt/libaa_bootstrap.so" "vbtd=untouched"
log "=== AA bootstrap restore done ==="
