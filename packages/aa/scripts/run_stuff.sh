#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# AA_BOOTSTRAP_PAYLOAD_REV=1
# Install the dormant Android Auto Bluetooth bootstrap.
#
# This stage does not restart vbtd and does not touch the WiFi service.  It only
# puts the target-ABI LD_PRELOAD shim under /rw_data/aa/bt/ and writes the
# activation note.  Activation is an explicit, parked-car step from docs/30.
set -u
PATH="${AA_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}"
USB_DIR="${USB_DIR:-/media/usb}"
STICK_ROOT="${SCOURGE_STICK_DIR:-}"
if [ -z "$STICK_ROOT" ] && [ -f "$USB_DIR/run_stuff.sh" ]; then STICK_ROOT="$USB_DIR"; fi
PAYLOAD="$USB_DIR/payload"
RW_DIR="${AA_RW_DIR:-/rw_data/aa}"
LOG="$RW_DIR/install.log"
OUT="$USB_DIR/run_stuff_result.txt"

mkdir -p "$RW_DIR/bt" 2>/dev/null
: > "$LOG" 2>/dev/null

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
result() {
    {
        echo "AA_BOOTSTRAP"
        echo "time=$(date -u 2>/dev/null)"
        echo "$@"
    } > "$OUT" 2>&1
    cp -f "$OUT" "$RW_DIR/install_result.txt" 2>/dev/null
}
fail() { log "FAIL: $*"; result "status=FAIL" "error=$*"; exit 1; }

log "=== AA bootstrap install start ==="
[ -f "$PAYLOAD/bin/libaa_bootstrap.so" ] || fail "payload missing bin/libaa_bootstrap.so"

md5_before=""
[ -f "$RW_DIR/bt/libaa_bootstrap.so" ] && md5_before=$(md5sum "$RW_DIR/bt/libaa_bootstrap.so" 2>/dev/null | cut -d' ' -f1)
cp -f "$PAYLOAD/bin/libaa_bootstrap.so" "$RW_DIR/bt/libaa_bootstrap.so" || fail "cannot copy libaa_bootstrap.so"
chmod 755 "$RW_DIR/bt/libaa_bootstrap.so" 2>/dev/null || true
md5_after=$(md5sum "$RW_DIR/bt/libaa_bootstrap.so" 2>/dev/null | cut -d' ' -f1)
[ -n "$md5_after" ] || fail "installed shim is unreadable"

[ -f "$PAYLOAD/docs/README.txt" ] && cp -f "$PAYLOAD/docs/README.txt" "$RW_DIR/README.txt" 2>/dev/null || true
cat > "$RW_DIR/ACTIVATION.txt" <<'EOF'
AA bootstrap is installed dormant.

Nothing was armed and vbtd was not restarted.  The stock Bluetooth stack is
still the only owner of SDP and RFCOMM.

Activation is a separate, parked-car step:
  docs/30-vbtd-aa-bootstrap.md

Required environment for the manual start:
  AA_BOOTSTRAP_RUN=1
  AA_BOOTSTRAP_ENDPOINT=/rw_data/wifi/aa_endpoint.conf
  AA_BOOTSTRAP_LOG=/rw_data/aa/aa_bootstrap.log
  LD_PRELOAD=/rw_data/aa/bt/libaa_bootstrap.so

The endpoint file is written by the WiFi daemon only while its Android Auto AP
role is up.  A failed start logs and leaves the vendor stack untouched.
EOF

log "installed: $RW_DIR/bt/libaa_bootstrap.so md5=$md5_after previous=${md5_before:-none}"
result "status=OK" "shim=$RW_DIR/bt/libaa_bootstrap.so" "md5=$md5_after" "armed=no"
log "=== AA bootstrap install done ==="
