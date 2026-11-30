#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# aa-arm-now.sh — arm the trial without a full reboot.
#
# Called only when aa_reboot was requested.  It restarts the vendor vbtd through
# the wrapper, waits for it, and reports whether the shim survived.  A failed
# arm asks the combo master for a reboot; a good arm leaves the running system
# armed and does not reboot.
set -u
BASE=${AA_RW_DIR:-/rw_data/aa}
LINK=${AA_VBTD_LINK:-/tmp/vbtd}
LOG="$BASE/aa_arm_now.log"
MARKER="$BASE/ARMED"
WRAPPER="$BASE/bin/aa-vbtd-wrapper.sh"
REAL=${1:-}

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }

[ -f "$MARKER" ] || { log "no ARMED marker; nothing to arm"; exit 0; }
if [ "${AA_ARM_NOW_DRY_RUN:-0}" = 1 ]; then
    log "dry-run: would restart vbtd through the wrapper"
    exit 0
fi
[ -n "$REAL" ] || REAL=/app/bin/vbtd-51
[ -x "$REAL" ] || { log "missing vendor vbtd: $REAL"; exit 1; }
[ -x "$WRAPPER" ] || { log "missing wrapper: $WRAPPER"; exit 1; }
if [ "${AA_ARM_NOW_FORCE_FAIL:-0}" = 1 ]; then
    log "forced failure for the recovery test"
    exit 1
fi

old=$(pidof vbtd-51 vbtd-63 2>/dev/null | awk '{print $1}')
if [ -n "$old" ]; then
    log "stopping stock vbtd pid $old"
    kill -TERM "$old" 2>/dev/null || true
    sleep 2
    kill -9 "$old" 2>/dev/null || true
fi

"$WRAPPER" "$REAL" "$LINK" >> "$LOG" 2>&1 || { log "wrapper refused"; exit 1; }
generated=$(readlink -f "$LINK" 2>/dev/null || true)
[ -n "$generated" ] && [ -x "$generated" ] || { log "wrapper did not produce $LINK"; exit 1; }
nohup "$generated" -d /dev/ttyS0 -p /tmp/bt_patchram.hcd >> "$LOG" 2>&1 &
sleep 8
pid=$(pidof vbtd-51 vbtd-63 2>/dev/null | awk '{print $1}')
if [ -z "$pid" ]; then
    log "vbtd did not stay alive after arm"
    exit 1
fi
if grep -q libaa_bootstrap "/proc/$pid/maps" 2>/dev/null; then
    log "armed: vbtd pid $pid has the shim"
    exit 0
fi
log "vbtd pid $pid is alive without the shim (stock fallback)"
exit 2
