#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# aa-vbtd-wrapper.sh — trial boot wrapper for the AA bootstrap.
#
# Called by the patched /etc/setup_bt_patchram.sh with the vendor vbtd path and
# the /tmp/vbtd link.  It arms the shim while the trial is active; the tries
# counter is reset on a live boot and, after two failed boots, the wrapper
# disarms and falls back to the vendor path.  No SSH and no user action is needed
# for recovery.
set -u
REAL=${1:-}
LINK=${2:-/tmp/vbtd}
BASE=${AA_RW_DIR:-/rw_data/aa}
SHIM=${AA_SHIM_PATH:-/app/lib/libaa_bootstrap.so}
MARKER="$BASE/ARMED"
TRIES="$BASE/tries"
LOG="$BASE/aa_guard.log"

[ -n "$REAL" ] || exit 1
echo "$REAL" > "$BASE/vbtd_real" 2>/dev/null || true

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }

tries=$(cat "$TRIES" 2>/dev/null || echo 0)
case "$tries" in ''|*[!0-9]*) tries=0 ;; esac
tries=$((tries + 1))
echo "$tries" > "$TRIES" 2>/dev/null

if [ ! -f "$MARKER" ] || [ "$tries" -gt 2 ]; then
    log "disarm before start (tries=$tries)"
    "$BASE/bin/aa-disarm.sh" "$REAL" >> "$LOG" 2>&1 || true
    ln -sf "$REAL" "$LINK" 2>/dev/null || true
    exit 0
fi

GEN="/tmp/vbtd.aa.$$"
cat > "$GEN" <<EOF
#!/bin/sh
BASE="$BASE"
SHIM="$SHIM"
REAL="$REAL"
LINK="$LINK"
env AA_BOOTSTRAP_RUN=1 \
    AA_BOOTSTRAP_ENDPOINT=/rw_data/wifi/aa_endpoint.conf \
    AA_BOOTSTRAP_LOG="$BASE/aa_bootstrap.log" \
    LD_PRELOAD="$SHIM" \
    "$REAL" "$@" &
child=\$!
sleep 2
if ! grep -q 'libaa_bootstrap' "/proc/\$child/maps" 2>/dev/null; then
    echo "\$(date -u 2>/dev/null) child \$child has no shim; falling back" >> "$BASE/aa_guard.log"
    kill -TERM "\$child" 2>/dev/null
fi
(
    sleep "\${AA_GUARD_SLEEP:-15}"
    if [ -f "$BASE/ARMED" ]; then
        if kill -0 "\$child" 2>/dev/null; then
            if grep -q 'libaa_bootstrap' "/proc/\$child/maps" 2>/dev/null; then
                echo 0 > "$BASE/tries"
            else
                echo "\$(date -u 2>/dev/null) child \$child alive without shim; falling back" >> "$BASE/aa_guard.log"
                kill -TERM "\$child" 2>/dev/null
            fi
        elif pidof vbtd-51 vbtd-63 >/dev/null 2>&1; then
            echo 0 > "$BASE/tries"
        else
            ( unset LD_PRELOAD AA_BOOTSTRAP_RUN AA_BOOTSTRAP_ENDPOINT AA_BOOTSTRAP_LOG; \
              "$BASE/bin/aa-disarm.sh" "$REAL" ) >> "$BASE/aa_guard.log" 2>&1
            ln -sf "$REAL" "$LINK"
        fi
    fi
) &
wait "\$child"
status=\$?
if [ "\$status" -ne 0 ] && [ -f "$BASE/ARMED" ]; then
    ( unset LD_PRELOAD AA_BOOTSTRAP_RUN AA_BOOTSTRAP_ENDPOINT AA_BOOTSTRAP_LOG; \
      "$BASE/bin/aa-disarm.sh" "$REAL" ) >> "$BASE/aa_guard.log" 2>&1
    ln -sf "$REAL" "$LINK"
    unset LD_PRELOAD AA_BOOTSTRAP_RUN AA_BOOTSTRAP_ENDPOINT AA_BOOTSTRAP_LOG
    exec "$REAL" "\$@"
fi
exit "\$status"
EOF
chmod 755 "$GEN" 2>/dev/null || true
ln -sf "$GEN" "$LINK" 2>/dev/null || true
log "armed (tries=$tries) real=$REAL link=$LINK"
exit 0
