#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Install-time QML injection for the Ambience app.
#
#   sh qml_inject.sh --file /app/share/.../QHMI_HomeScreenMain_Advanced.qml \
#                    --anchor menuPage --block /path/to/AmbientTile.instance.qml
#   sh qml_inject.sh --file ... --block /path/to/AmbientPage.instance.qml --append
#   sh qml_inject.sh --file ... --revert
#   sh qml_inject.sh --file ... --remove-marker FAKE_ENGINE_TILE_V2_FALLBACK
#
# Safety: brace-matched insertion, a backup next to the file, a balance check
# before and after, SMACK64 preserved, an explicit --revert.
#
# NO AWK.  The unit's awk (vendor glibc gawk) aborts with
#   *** Error in 'awk': free(): invalid pointer
# on the live home screen - that crash, not a brace mismatch, is why the ambient
# stage reported "anchor not found or block unbalanced" (2026-11-23).  Brace
# counting and the insertion are therefore pure shell + sed.
set -eu
FILE=""
ANCHOR="menuPage"
BLOCK=""
REVERT=0
DRY=0
REMOVE_MARKER=""
APPEND=0
BACKUP_DIR="${QML_INJECT_BACKUP:-/rw_data/ambient/qml-backup}"

while [ $# -gt 0 ]; do
    case "$1" in
        --file) FILE=$2; shift 2 ;;
        --anchor) ANCHOR=$2; shift 2 ;;
        --block) BLOCK=$2; shift 2 ;;
        --revert) REVERT=1; shift ;;
        --remove-marker) REMOVE_MARKER=$2; shift 2 ;;
        --dry-run) DRY=1; shift ;;
        --append) APPEND=1; shift ;;
        --backup-dir) BACKUP_DIR=$2; shift 2 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

[ -n "$FILE" ] || { echo "usage: qml_inject.sh --file <Advanced.qml> [--anchor id] (--block <qml> | --revert) [--append] [--dry-run]" >&2; exit 2; }
[ -f "$FILE" ] || { echo "no such file: $FILE" >&2; exit 2; }

mkdir -p "$BACKUP_DIR" 2>/dev/null || true
BACKUP="$BACKUP_DIR/$(basename "$FILE")"

if [ "$REVERT" = 1 ]; then
    [ -f "$BACKUP" ] || { echo "no backup to revert to: $BACKUP" >&2; exit 3; }
    label=$(getfattr -n security.SMACK64 --only-values "$FILE" 2>/dev/null || true)
    cp -f "$BACKUP" "$FILE"
    [ -n "$label" ] && setfattr -n security.SMACK64 -v "$label" "$FILE" 2>/dev/null || true
    echo "reverted $FILE from $BACKUP"
    exit 0
fi

[ -n "$BLOCK" ] || [ -n "$REMOVE_MARKER" ] || { echo "--block is required (or --revert/--remove-marker)" >&2; exit 2; }
# --remove-marker needs no block; everything else does.
[ -n "$REMOVE_MARKER" ] || [ -f "$BLOCK" ] || { echo "no such block: $BLOCK" >&2; exit 2; }

braces() {
    _stripped=${TMPDIR:-/tmp}/qmlbraces.$$
    sed -e 's://.*$::' -e 's:"[^"]*"::g' "$1" > "$_stripped" 2>/dev/null || cp -f "$1" "$_stripped"
    _o=0
    _c=0
    while IFS= read -r _l || [ -n "$_l" ]; do
        _t=${_l//[^\{]/}
        _o=$((_o + ${#_t}))
        _t=${_l//[^\}]/}
        _c=$((_c + ${#_t}))
    done < "$_stripped"
    rm -f "$_stripped"
    echo $((_o - _c))
}

# Write $2 over $1 without ever leaving a half-written file behind: the new content
# goes to a sibling temp inside the same directory and is renamed into place, then
# read back and compared.  The old truncate-then-write (`cat "$TMP" > "$FILE"`) left
# the live home screen file empty or partial when the root remount went read-only
# mid-write (measured 2026-12-01 in the VM: qml_inject.sh:209, read-only
# filesystem, AppHomeScreen then started against a broken home file - black
# screen, no way back except the backup by hand).
# The vendor firmware can remount / read-only at any moment (measured 2026-12-01:
# a QML insertion after a successful io_settle_root still hit "Read-only file
# system").  The injector used to assume the caller's writable window was still
# open; it now opens its own, and the caller keeps owning the final remount back.
ensure_writable() {
    _lib=""
    for _candidate in "${QML_INJECT_IO_LIB:-}" /rw_data/combo/lib/install_io.sh /rw_data/*/lib/install_io.sh; do
        [ -n "$_candidate" ] && [ -f "$_candidate" ] && { _lib=$_candidate; break; }
    done
    [ -n "$_lib" ] || return 0
    # install_io.sh CALLS log() but does not define it (every installer provides
    # one), and this script runs under set -eu: without it the sourced helper died
    # with "log: command not found" and ensure_writable reported "root did not
    # settle writable" on a perfectly writable root (measured 2026-12-01, cand
    # stage).  A separate process, so overriding here cannot leak to the caller.
    LOG="${LOG:-/tmp/qml_inject_io.log}"
    log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
    # shellcheck source=/dev/null
    . "$_lib" 2>/dev/null || return 1
    command -v io_init >/dev/null 2>&1 || return 0
    io_init >/dev/null 2>&1 || return 1
    io_settle_root >/dev/null 2>&1 || return 1
    return 0
}

write_atomic() {
    _target=$1
    _source=$2
    _label=$3
    _stage=$(mktemp "$(dirname "$_target")/.qmlinject.XXXXXX" 2>/dev/null) || return 1
    if ! cat "$_source" > "$_stage" 2>/dev/null; then
        rm -f "$_stage"
        return 1
    fi
    if ! cmp -s "$_source" "$_stage" 2>/dev/null; then
        rm -f "$_stage"
        return 1
    fi
    [ -z "$_label" ] || setfattr -n security.SMACK64 -v "$_label" "$_stage" 2>/dev/null || true
    mv -f "$_stage" "$_target" 2>/dev/null || {
        rm -f "$_stage"
        return 1
    }
    return 0
}

line_delta() {
    _l=$1
    _l=${_l%%//*}
    case "$_l" in
        *'"'*'"'*) _l=$(printf '%s\n' "$_l" | sed 's/"[^"]*"//g') ;;
    esac
    _o=${_l//[^\{]/}
    _c=${_l//[^\}]/}
    echo $(( ${#_o} - ${#_c} ))
}

# ---- --remove-marker: take ONE injected block back out ----------------------
# --revert restores the whole file from the backup, which would also drop the
# battery/wifi/tweaks injections.  This removes a single block, found by a marker
# comment, brace-matched from its opening line, and refuses to write if the file
# stops balancing.
if [ -n "$REMOVE_MARKER" ]; then
    start_line=$(grep -n -F "$REMOVE_MARKER" "$FILE" 2>/dev/null | head -n 1 | cut -d: -f1)
    if [ -z "$start_line" ]; then
        echo "marker not present: $REMOVE_MARKER (nothing to remove)"
        exit 0
    fi
    prev=$((start_line - 1))
    [ "$prev" -ge 1 ] || prev=0
    if [ "$prev" -gt 0 ]; then
        _prev_text=$(sed -n "${prev}p" "$FILE")
        case "$_prev_text" in
            *PAYLOAD_*) start_line=$prev ;;
        esac
    fi
    end_line=0
    depth=0
    seen=0
    n=0
    while IFS= read -r line || [ -n "$line" ]; do
        n=$((n + 1))
        [ "$n" -ge "$start_line" ] || continue
        depth=$((depth + $(line_delta "$line")))
        [ "$depth" -gt 0 ] && seen=1
        if [ "$seen" = 1 ] && [ "$depth" -le 0 ]; then
            end_line=$n
            break
        fi
    done < "$FILE"
    if [ "$end_line" = 0 ]; then
        echo "block for $REMOVE_MARKER never closes (line $start_line)" >&2
        exit 3
    fi
    TMP=$(mktemp "${TMPDIR:-/tmp}/qmlremove.XXXXXX")
    head -n $((start_line - 1)) "$FILE" > "$TMP" || { rm -f "$TMP"; exit 3; }
    tail -n +$((end_line + 1)) "$FILE" >> "$TMP"
    after=$(braces "$TMP")
    if [ "$after" -ne "$(braces "$FILE")" ]; then
        rm -f "$TMP"
        echo "brace balance changed while removing $REMOVE_MARKER - refusing to write" >&2
        exit 4
    fi
    if [ "$DRY" = 1 ]; then
        echo "would remove lines $start_line..$end_line ($REMOVE_MARKER) from $FILE"
        rm -f "$TMP"
        exit 0
    fi
    label=$(getfattr -n security.SMACK64 --only-values "$FILE" 2>/dev/null || true)
    [ -f "$BACKUP" ] || cp -f "$FILE" "$BACKUP"
    if ! ensure_writable; then
        rm -f "$TMP"
        echo "root did not settle writable; $FILE left untouched" >&2
        exit 6
    fi
    if ! write_atomic "$FILE" "$TMP" "$label"; then
        cp -f "$BACKUP" "$FILE" 2>/dev/null || true
        rm -f "$TMP"
        echo "cannot write $FILE (read-only filesystem?); restored it from the backup" >&2
        exit 5
    fi
    rm -f "$TMP"
    echo "removed lines $start_line..$end_line ($REMOVE_MARKER) from $FILE"
    exit 0
fi

BLOCK_CLEAN=$(mktemp "${TMPDIR:-/tmp}/qmlblock.XXXXXX")
grep -v '^[[:space:]]*import[[:space:]]' "$BLOCK" > "$BLOCK_CLEAN" || true
block_imports=$(grep -c '^[[:space:]]*import[[:space:]]' "$BLOCK" 2>/dev/null || true)
[ -n "$block_imports" ] || block_imports=0
if [ "$block_imports" -gt 0 ] && ! grep -q '^[[:space:]]*import[[:space:]]*"\.\./component"' "$FILE"; then
    echo "warning: block had $block_imports import line(s); the target does not import ../component" >&2
fi

before=$(braces "$FILE")
block_depth=$(braces "$BLOCK_CLEAN")
TMP=$(mktemp "${TMPDIR:-/tmp}/qmlinject.XXXXXX")

if [ "$APPEND" = 1 ]; then
    last_brace=$(grep -n '}' "$FILE" | tail -n 1 | cut -d: -f1)
    if [ -z "$last_brace" ] || [ "$last_brace" -le 0 ]; then
        rm -f "$TMP"; echo "no closing brace in $FILE" >&2; exit 3
    fi
    head -n $((last_brace - 1)) "$FILE" > "$TMP" || { rm -f "$TMP"; echo "append failed" >&2; exit 3; }
    cat "$BLOCK_CLEAN" >> "$TMP"
    tail -n +"$last_brace" "$FILE" >> "$TMP"
else
    anchor_line=$(grep -n "id: $ANCHOR" "$FILE" | head -n 1 | cut -d: -f1)
    [ -n "$anchor_line" ] || { rm -f "$TMP"; echo "anchor not found: id: $ANCHOR" >&2; exit 3; }
    depth=0
    close_line=0
    n=0
    while IFS= read -r line || [ -n "$line" ]; do
        n=$((n + 1))
        [ "$n" -ge "$anchor_line" ] || continue
        depth=$((depth + $(line_delta "$line")))
        if [ "$n" -gt "$anchor_line" ] && [ "$depth" -le 0 ]; then
            close_line=$n
            break
        fi
    done < "$FILE"
    if [ "$close_line" = 0 ]; then
        rm -f "$TMP"
        echo "anchor item never closes: id: $ANCHOR (line $anchor_line)" >&2
        exit 3
    fi
    head -n "$close_line" "$FILE" > "$TMP" || { rm -f "$TMP"; echo "insert failed" >&2; exit 3; }
    cat "$BLOCK_CLEAN" >> "$TMP"
    tail -n +$((close_line + 1)) "$FILE" >> "$TMP"
fi

after=$(braces "$TMP")
if [ "$after" -ne $((before + block_depth)) ]; then
    rm -f "$TMP"
    echo "brace balance check failed (before=$before block=$block_depth after=$after) - refusing to write" >&2
    exit 4
fi

if [ "$DRY" = 1 ]; then
    echo "would insert $(basename "$BLOCK") into $FILE (depth $before -> $after)"
    rm -f "$TMP"
    exit 0
fi

label=$(getfattr -n security.SMACK64 --only-values "$FILE" 2>/dev/null || true)
[ -f "$BACKUP" ] || cp -f "$FILE" "$BACKUP"
if ! ensure_writable; then
    rm -f "$TMP"
    echo "root did not settle writable; $FILE left untouched" >&2
    exit 6
fi
if ! write_atomic "$FILE" "$TMP" "$label"; then
    # The store must never be left half-written: the running AppHomeScreen would
    # load a truncated home file on the next restart and show a black screen.
    cp -f "$BACKUP" "$FILE" 2>/dev/null || true
    rm -f "$TMP"
    echo "cannot write $FILE (read-only filesystem?); restored it from the backup" >&2
    exit 5
fi
if ! cmp -s "$TMP" "$FILE" 2>/dev/null; then
    cp -f "$BACKUP" "$FILE" 2>/dev/null || true
    rm -f "$TMP"
    echo "read-back mismatch after writing $FILE; restored the backup" >&2
    exit 5
fi
rm -f "$TMP"
echo "injected $(basename "$BLOCK") into $FILE (backup: $BACKUP)"
