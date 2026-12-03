#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# retention.sh — keep the newest N diagnostics, drop the rest.
#
# Why: the loader re-runs a left-in stick on every power-on (its md5 gate lives in
# /run, which is tmpfs), so every run adds a combo export, a wifi log tree and a boot
# profile.  The installers already bound their own backups (install_io.sh: restore
# point + two snapshots), but the diagnostics were unbounded: /rw_data reached 83%
# and the stick collected dozens of exports.
#
# Policy: keep the newest N by modification time.  Callers pass N; the combo master
# uses 10 normally and 5 in MODE=clean.  Nothing else is touched - never a backup,
# never a manifest.

# retention_prune <dir> <pattern> <keep>
retention_prune() {
    _rp_dir=${1:-}
    _rp_pat=${2:-}
    _rp_keep=${3:-5}
    [ -n "$_rp_dir" ] && [ -n "$_rp_pat" ] && [ -d "$_rp_dir" ] || return 0
    case "$_rp_keep" in ''|*[!0-9]*) _rp_keep=5 ;; esac
    _rp_i=0
    _rp_dropped=0
    for _rp_p in $(ls -1t "$_rp_dir"/$_rp_pat 2>/dev/null); do
        _rp_i=$((_rp_i + 1))
        [ "$_rp_i" -le "$_rp_keep" ] && continue
        rm -rf "$_rp_p" 2>/dev/null && _rp_dropped=$((_rp_dropped + 1))
    done
    [ "$_rp_dropped" = 0 ] || echo "retention: dropped $_rp_dropped old $_rp_pat under $_rp_dir (kept $_rp_keep)"
    return 0
}

# retention_free_kb <path> -> free kilobytes (empty when it cannot be read).
# No awk: the unit's awk aborts (packages/ambient/scripts/qml_inject.sh documents it).
retention_free_kb() {
    df -k "${1:-/}" 2>/dev/null | tail -n 1 | tr -s ' ' | cut -d' ' -f4
}

# retention_low_space <path> <floor_kb> -> 0 when free space is at or above the floor
retention_low_space() {
    _rl_free=$(retention_free_kb "${1:-/}")
    case "$_rl_free" in ''|*[!0-9]*) return 1 ;; esac
    [ "$_rl_free" -ge "${2:-32768}" ] && return 0
    return 1
}
