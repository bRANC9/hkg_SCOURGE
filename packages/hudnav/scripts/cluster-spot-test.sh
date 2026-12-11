#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# Parked-car cluster spot test (owner-gated TX): sends each candidate
# cluster frame family one at a time via the battery package's whitelisted
# micom-send helper while the owner watches the instrument cluster/HUD and
# reports which candidate number (if any) becomes visible. This settles the
# 2D-vs-3gen cluster variant question by eye: if none of the 2D candidates
# show, the variant is likely 3gen and the diag capture decides next steps.
#
# Usage (root, parked, owner watching the cluster):
#   sh cluster-spot-test.sh --yes-tx [micom-send-path] [cluster_spot-binary]
# Defaults: /rw_data/battery/bin/micom-send, cluster_spot on PATH or /rw_data/hudnav/cluster_spot.
set -u
YES_TX=0
MICOM_SEND=
SPOT=
for arg in "$@"; do
    case "$arg" in
        --yes-tx) YES_TX=1 ;;
        *) if [ -z "$MICOM_SEND" ]; then MICOM_SEND=$arg; elif [ -z "$SPOT" ]; then SPOT=$arg; fi ;;
    esac
done
[ "$YES_TX" = 1 ] || { echo "refusing TX without --yes-tx (parked car, owner watching the cluster)" >&2; exit 2; }
[ "$(id -u)" = 0 ] || { echo "run as root on the HU" >&2; exit 1; }
MICOM_SEND=${MICOM_SEND:-/rw_data/battery/bin/micom-send}
[ -x "$MICOM_SEND" ] || { echo "micom-send not found at $MICOM_SEND" >&2; exit 1; }
if [ -z "$SPOT" ]; then
    if command -v cluster_spot >/dev/null 2>&1; then SPOT=$(command -v cluster_spot);
    elif [ -x /rw_data/hudnav/cluster_spot ]; then SPOT=/rw_data/hudnav/cluster_spot;
    else echo "cluster_spot binary not found" >&2; exit 1; fi
fi
echo "SPOT TEST: parked car only. Watch the instrument cluster/HUD."
echo "Each candidate repeats for ~8 s. Note which NUMBER (if any) shows."
send_frame() {
    arr=$("$SPOT" "$@") || { echo "encode failed: $*" >&2; return 1; }
    "$MICOM_SEND" raw "$arr" >/dev/null 2>&1 || echo "warn: micom-send rc=$? for $*" >&2
}
send_burst() {
    desc=$1; shift
    i=0
    while [ "$i" -lt 8 ]; do send_frame "$@"; sleep 1; i=$((i + 1)); done
    echo "sent: $desc"
}
clear_turn() { i=0; while [ "$i" -lt 3 ]; do send_frame turn-clear; sleep 1; i=$((i + 1)); done; }
now_hhmm=$(date +%H:%M 2>/dev/null || echo 00:00)
echo ">>> CANDIDATE 1/4: 2D turn arrow, right, 450 m - WATCH CLUSTER <<<"
send_burst "1 turn-right-450" turn 8 450
clear_turn; sleep 2
echo ">>> CANDIDATE 2/4: 2D approach bar, 200 m - WATCH CLUSTER <<<"
send_burst "2 bar-200" bar 200
clear_turn; sleep 2
echo ">>> CANDIDATE 3/4: 2D destination, 4.5 km, ETA $now_hhmm - WATCH CLUSTER <<<"
send_burst "3 dest-4500" dest 4500 "$now_hhmm"
clear_turn; sleep 2
echo ">>> CANDIDATE 4/4: 2D turn arrow, straight, 100 m - WATCH CLUSTER <<<"
send_burst "4 turn-straight-100" turn 36 100
clear_turn
echo "SPOT TEST DONE: report which candidate number(s) showed on the cluster/HUD (or none)."
