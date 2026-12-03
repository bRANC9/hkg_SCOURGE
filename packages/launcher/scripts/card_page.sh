#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# card_page.sh — give SCOURGE apps one carousel launcher with horizontal tile pages.
#
# Why this exists: the Advanced home has exactly three GRID pages
# (AllMenuPage1..3Display; totalPagesNormalMode is C++-owned) and the shared
# allocator firstEmptySlot(N) returns null once their cells are taken, at which
# point every custom tile hides itself (docs/ui/ux-patterns.md §3). A carousel
# hub page can: mode B in
# docs/ui/deployment-modes.md, proven on-car (the swipe-era Battery build ran five
# pages), and it never touches totalPagesNormalMode/numberPage.
#
#   sh card_page.sh --file QHMI_..._Advanced.qml --block card.instance.qml \
#                   [--backup-dir DIR] [--dry-run]
#   sh card_page.sh --file ... --revert
#
# ALL-OR-NOTHING: every anchor below must appear exactly once, or nothing is
# written and the exit code is 4 (the live home file is never touched by a
# partial patch).  The rewrite happens on a sibling temp and is renamed into
# place, so the running AppHomeScreen never reads a half-written file.
# NO AWK, NO PYTHON: the unit's awk aborts (packages/ambient/scripts/qml_inject.sh
# documents the vendor gawk crash) and python3 is not guaranteed.
set -u
PATH=${PATH:-/bin:/sbin:/usr/bin:/usr/sbin}

FILE=""
BLOCK=""
BACKUP_DIR="${CARD_BACKUP_DIR:-/rw_data/launcher/qml-backup}"
REVERT=0
DRY=0
OLD_MARKER="CAND_CARD_260128"
OLD_HUB_MARKER="SCOURGE_APPS_HUB_260128"
# The cand-era hub block: a unit installed before the launcher moved out of the
# cand package still carries it, and two hub pages would be a duplicate.
OLD_CAROUSEL_MARKER="SCOURGE_APPS_CAROUSEL_260128"
# The launcher owns the card page.  The two old markers above are migratable
# predecessors: a unit that still carries the cand-era hub block is upgraded in
# place instead of ending up with two carousel pages.
MARKER="SCOURGE_LAUNCHER_CARD_260128"

while [ $# -gt 0 ]; do
    case "$1" in
        --file) FILE=$2; shift 2 ;;
        --block) BLOCK=$2; shift 2 ;;
        --backup-dir) BACKUP_DIR=$2; shift 2 ;;
        --revert) REVERT=1; shift ;;
        --dry-run) DRY=1; shift ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

[ -n "$FILE" ] || { echo "usage: card_page.sh --file <Advanced.qml> (--block <qml> | --revert)" >&2; exit 2; }
[ -f "$FILE" ] || { echo "no such file: $FILE" >&2; exit 2; }
mkdir -p "$BACKUP_DIR" 2>/dev/null || true
BACKUP="$BACKUP_DIR/$(basename "$FILE")"

if [ "$REVERT" = 1 ]; then
    [ -f "$BACKUP" ] || { echo "no backup to revert to: $BACKUP" >&2; exit 3; }
    label=$(getfattr -n security.SMACK64 --only-values "$FILE" 2>/dev/null || true)
    cp -f "$BACKUP" "$FILE" || { echo "cannot restore $FILE" >&2; exit 5; }
    [ -z "$label" ] || setfattr -n security.SMACK64 -v "$label" "$FILE" 2>/dev/null || true
    echo "reverted $FILE from $BACKUP"
    exit 0
fi

[ -n "$BLOCK" ] || { echo "--block is required (or --revert)" >&2; exit 2; }
[ -f "$BLOCK" ] || { echo "no such block: $BLOCK" >&2; exit 2; }

if grep -q "$MARKER" "$FILE" 2>/dev/null; then
    echo "already patched: $MARKER present in $FILE"
    exit 0
fi

count() { grep -c -F "$1" "$FILE" 2>/dev/null || true; }

line_delta() {
    _clean=$(printf '%s\n' "$1" | sed -e 's://.*$::' -e 's:"[^"]*"::g')
    _o=$(printf '%s\n' "$_clean" | grep -o '{' | wc -l | tr -d ' ')
    _c=$(printf '%s\n' "$_clean" | grep -o '}' | wc -l | tr -d ' ')
    echo $((_o - _c))
}

# Upgrade the former direct card and the first scroll-hub version in place.
# Both used one fixed canCardPage component and totalPagesNormalMode+2. The new
# hub keeps its tiles on native carousel pages, deriving the actual page count
# from the installed app registry instead of nesting a pager inside page 4.
if grep -q "$OLD_MARKER" "$FILE" 2>/dev/null ||
   grep -q "$OLD_HUB_MARKER" "$FILE" 2>/dev/null ||
   grep -q "$OLD_CAROUSEL_MARKER" "$FILE" 2>/dev/null; then
    start_line=$(grep -n -E "$OLD_MARKER|$OLD_HUB_MARKER|$OLD_CAROUSEL_MARKER" "$FILE" | head -n 1 | cut -d: -f1)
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
    if [ "$end_line" -eq 0 ]; then
        echo "old card block never closes (line $start_line); refusing migration" >&2
        exit 4
    fi
    TMP=$(mktemp "$(dirname "$FILE")/.candcard-migrate.XXXXXX") || exit 5
    head -n $((start_line - 1)) "$FILE" > "$TMP" || { rm -f "$TMP"; exit 5; }
    grep -v '^[[:space:]]*import[[:space:]]' "$BLOCK" >> "$TMP" || true
    tail -n +$((end_line + 1)) "$FILE" >> "$TMP" || { rm -f "$TMP"; exit 5; }
    # The existing page-count conversions stay in place; only change their
    # fixed-one-page contract into the registry-backed page count.
    sed -e 's/property int totalPageCount: totalPagesNormalMode + 2/property int totalPageCount: totalPagesNormalMode + 1 + scourgeHubPageCount/' \
        -e 's/return \[pluginPage, listPage1, listPage2, listPage3, canCardPage\]/return appendScourgePages([pluginPage, listPage1, listPage2, listPage3])/' \
        -e 's/return \[pluginPage, listPage1, listPage2, canCardPage\]/return appendScourgePages([pluginPage, listPage1, listPage2])/' \
        -e 's/return \[pluginPage, listPage1, canCardPage\]/return appendScourgePages([pluginPage, listPage1])/' \
        -e 's/currentHomeAdvancedPageIdx <= totalPagesNormalMode + 1/currentHomeAdvancedPageIdx <= totalPagesNormalMode + scourgeHubPageCount/' \
        -e 's/AppHomeModel.currentHomeAdvancedPageIdx = totalPagesNormalMode + 1/AppHomeModel.currentHomeAdvancedPageIdx = totalPagesNormalMode + scourgeHubPageCount/' \
        "$TMP" > "$TMP.new" || { rm -f "$TMP" "$TMP.new"; exit 5; }
    mv -f "$TMP.new" "$TMP" || { rm -f "$TMP" "$TMP.new"; exit 5; }
    grep -q -F "$MARKER" "$TMP" || { rm -f "$TMP"; echo "new hub marker missing" >&2; exit 4; }
    grep -q -F "ScourgeAppsPage" "$TMP" || { rm -f "$TMP"; echo "launcher component missing" >&2; exit 4; }
    grep -q -F "scourgeHubPageCount" "$TMP" || { rm -f "$TMP"; echo "dynamic page count missing" >&2; exit 4; }
    grep -q -F "appendScourgePages" "$TMP" || { rm -f "$TMP"; echo "page-list wiring missing" >&2; exit 4; }
    # The old marker usually lives INSIDE the block being replaced (the block's own
    # header comment carries it), so comparing the whole-file counts rejects every
    # real migration - it failed exactly this way in the car on 2026-12-03
    # ("unexpected old marker count").  Compare what survives outside the replaced
    # range instead.
    _old_total=$(grep -c -F "$OLD_MARKER" "$FILE" 2>/dev/null || true)
    _old_inside=$({ head -n "$end_line" "$FILE" | tail -n +"$start_line"; } 2>/dev/null | grep -c -F "$OLD_MARKER" || true)
    case "$_old_total" in ''|*[!0-9]*) _old_total=0 ;; esac
    case "$_old_inside" in ''|*[!0-9]*) _old_inside=0 ;; esac
    _new=$(grep -c -F "$OLD_MARKER" "$TMP" 2>/dev/null || true)
    case "$_new" in ''|*[!0-9]*) _new=0 ;; esac
    [ $((_old_total - _old_inside)) -eq "$_new" ] || {
        rm -f "$TMP"; echo "unexpected old marker count (outside the block: $((_old_total - _old_inside)), new: $_new)" >&2; exit 4; }
    delta() {
        _o=$(sed -e 's://.*$::' -e 's:"[^"]*"::g' "$1" | grep -o '{' | wc -l | tr -d ' ')
        _c=$(sed -e 's://.*$::' -e 's:"[^"]*"::g' "$1" | grep -o '}' | wc -l | tr -d ' ')
        echo $((_o - _c))
    }
    [ "$(delta "$FILE")" = "$(delta "$TMP")" ] || { rm -f "$TMP"; echo "brace balance changed" >&2; exit 4; }
    if [ "$DRY" = 1 ]; then
        echo "would migrate old card to registry-backed SCOURGE carousel pages"
        rm -f "$TMP"
        exit 0
    fi
    label=$(getfattr -n security.SMACK64 --only-values "$FILE" 2>/dev/null || true)
    [ -f "$BACKUP" ] || cp -f "$FILE" "$BACKUP" || { rm -f "$TMP"; exit 5; }
    [ -z "$label" ] || setfattr -n security.SMACK64 -v "$label" "$TMP" 2>/dev/null || true
    mv -f "$TMP" "$FILE" || { cp -f "$BACKUP" "$FILE" 2>/dev/null || true; rm -f "$TMP"; exit 5; }
    echo "migrated direct card to registry-backed SCOURGE carousel pages: $FILE"
    exit 0
fi

# The anchors are literal text, but sed reads them as BRE patterns: an
# unescaped '*' in "homepage.width*(...)" turns into a quantifier and the
# substitution silently does nothing (caught by the verify step, 2026-12-01).
# Escape the metacharacters once and use the escaped form in every s///.
esc() { printf '%s\n' "$1" | sed -e 's/[][\\.*^$/]/\\&/g'; }
need_one() {
    _n=$(count "$1")
    case "$_n" in
        ''|*[!0-9]*) _n=0 ;;
    esac
    if [ "$_n" -ne 1 ]; then
        echo "anchor not found exactly once ($_n): $1" >&2
        return 1
    fi
    return 0
}

# ---- the anchors, in the order they appear in the stock file ----------------
A1="return [pluginPage, listPage1, listPage2, listPage3]"
A2="return [pluginPage, listPage1, listPage2]"
A3="return [pluginPage, listPage1]"
A4="property int totalPagesNormalMode: 0"
A5="model: totalPagesNormalMode == 0 ? 0: totalPagesNormalMode + 1"
A6="width: ((totalPagesNormalMode + 1) * 39) + (totalPagesNormalMode * 9)"
A7="model: (totalPagesNormalMode + 1)"
A8="displayMarginBeginning: homepage.width*(totalPagesNormalMode + 1)"
A9="displayMarginEnd: homepage.width*(totalPagesNormalMode + 1)"
A10="currentHomeAdvancedPageIdx <= totalPagesNormalMode"
A11="AppHomeModel.currentHomeAdvancedPageIdx = totalPagesNormalMode"

for _a in "$A1" "$A2" "$A3" "$A4" "$A5" "$A6" "$A7" "$A10" "$A11"; do
    need_one "$_a" || exit 4
done
# these two are optional in the wild (the stock file has Beginning, End may be commented)
for _a in "$A8" "$A9"; do
    _n=$(count "$_a")
    case "$_n" in ''|*[!0-9]*) _n=0 ;; esac
    [ "$_n" -le 1 ] || { echo "anchor appears more than once: $_a" >&2; exit 4; }
done

TMP=$(mktemp "$(dirname "$FILE")/.candcard.XXXXXX") || {
    echo "cannot create a temp next to $FILE (read-only rootfs?)" >&2; exit 5; }
cp -f "$FILE" "$TMP" || { rm -f "$TMP"; exit 5; }

# Native AppHomeScreen pages: keep one tile grid per capacity chunk and
# append each chunk to the carousel model. totalPagesNormalMode remains C++-owned.
sed -e "s/$(esc "$A1")/return appendScourgePages([pluginPage, listPage1, listPage2, listPage3])/" \
    -e "s/$(esc "$A2")/return appendScourgePages([pluginPage, listPage1, listPage2])/" \
    -e "s/$(esc "$A3")/return appendScourgePages([pluginPage, listPage1])/" \
    -e "s/$(esc "$A4")/$A4\n    property int totalPageCount: totalPagesNormalMode + 1 + scourgeHubPageCount/" \
    -e "s/$(esc "$A5")/model: totalPagesNormalMode == 0 ? 0 : totalPageCount/" \
    -e "s/$(esc "$A6")/width: (totalPageCount * 39) + ((totalPageCount - 1) * 9)/" \
    -e "s/$(esc "$A7")/model: totalPageCount/" \
    -e "s/$(esc "$A10")/currentHomeAdvancedPageIdx <= totalPagesNormalMode + scourgeHubPageCount/" \
    -e "s/$(esc "$A11")/AppHomeModel.currentHomeAdvancedPageIdx = totalPagesNormalMode + scourgeHubPageCount/" \
    "$TMP" > "$TMP.new" || { rm -f "$TMP" "$TMP.new"; exit 5; }
mv -f "$TMP.new" "$TMP" || { rm -f "$TMP" "$TMP.new"; exit 5; }

# the optional display-margin lines, when present
_n=$(grep -c -F "$A8" "$TMP" 2>/dev/null || true)
case "$_n" in ''|*[!0-9]*) _n=0 ;; esac
if [ "$_n" -ge 1 ]; then
    sed -e "s/$(esc "$A8")/displayMarginBeginning: homepage.width*totalPageCount/" "$TMP" > "$TMP.new" \
        && mv -f "$TMP.new" "$TMP" || { rm -f "$TMP" "$TMP.new"; exit 5; }
fi
_n=$(grep -c -F "$A9" "$TMP" 2>/dev/null || true)
case "$_n" in ''|*[!0-9]*) _n=0 ;; esac
if [ "$_n" -ge 1 ]; then
    sed -e "s/$(esc "$A9")/displayMarginEnd: homepage.width*totalPageCount/" "$TMP" > "$TMP.new" \
        && mv -f "$TMP.new" "$TMP" || { rm -f "$TMP" "$TMP.new"; exit 5; }
fi

# the card component goes in before the file's last closing brace
last_brace=$(grep -n '}' "$TMP" | tail -n 1 | cut -d: -f1)
[ -n "$last_brace" ] && [ "$last_brace" -gt 1 ] || { rm -f "$TMP"; echo "no closing brace" >&2; exit 4; }
head -n $((last_brace - 1)) "$TMP" > "$TMP.new" || { rm -f "$TMP" "$TMP.new"; exit 5; }
# imports in the block are dropped: the host file already imports what it needs
grep -v '^[[:space:]]*import[[:space:]]' "$BLOCK" >> "$TMP.new" || true
tail -n +"$last_brace" "$TMP" >> "$TMP.new" || { rm -f "$TMP" "$TMP.new"; exit 5; }
mv -f "$TMP.new" "$TMP" || { rm -f "$TMP" "$TMP.new"; exit 5; }

# ---- verification before it can reach the live file ------------------------
verify() {
    for _w in "scourgeAppPage0" "ScourgeAppsPage" "$MARKER"               "property var scourgeApps" "property int scourgeHubPageCount"               "appendScourgePages" "model: totalPageCount"               "currentHomeAdvancedPageIdx <= totalPagesNormalMode + scourgeHubPageCount"; do
        grep -q -F "$_w" "$TMP" || { echo "verify failed, missing: $_w" >&2; return 1; }
    done
    # Every grid-page branch now appends the registry-backed carousel pages.
    _branches=$(grep -c -F "return appendScourgePages(" "$TMP" 2>/dev/null || true)
    [ "$_branches" -eq 3 ] || { echo "verify failed: expected 3 page-list branches, got $_branches" >&2; return 1; }
    _bad=0
    for _w in "return [pluginPage, listPage1, listPage2, listPage3]"               "model: totalPagesNormalMode == 0 ? 0: totalPagesNormalMode + 1"               "width: ((totalPagesNormalMode + 1) * 39)"               "canCardPage"; do
        grep -q -F "$_w" "$TMP" && { echo "verify failed, stale direct-card content: $_w" >&2; _bad=1; }
    done
    [ "$_bad" = 0 ] || return 1
    return 0
}
verify || { rm -f "$TMP"; exit 4; }

# brace balance must be identical before and after (comments/strings stripped)
delta() {
    _o=$(sed -e 's://.*$::' -e 's:"[^"]*"::g' "$1" 2>/dev/null | grep -o '{' | wc -l | tr -d ' ')
    _c=$(sed -e 's://.*$::' -e 's:"[^"]*"::g' "$1" 2>/dev/null | grep -o '}' | wc -l | tr -d ' ')
    echo $((_o - _c))
}
if [ "$(delta "$FILE")" != "$(delta "$TMP")" ]; then
    rm -f "$TMP"
    echo "brace balance changed - refusing to write" >&2
    exit 4
fi

if [ "$DRY" = 1 ]; then
    echo "would add the card page to $FILE (dry run)"
    rm -f "$TMP"
    exit 0
fi

label=$(getfattr -n security.SMACK64 --only-values "$FILE" 2>/dev/null || true)
[ -f "$BACKUP" ] || cp -f "$FILE" "$BACKUP" || { rm -f "$TMP"; echo "cannot back up $FILE" >&2; exit 5; }
[ -z "$label" ] || setfattr -n security.SMACK64 -v "$label" "$TMP" 2>/dev/null || true
if ! mv -f "$TMP" "$FILE"; then
    cp -f "$BACKUP" "$FILE" 2>/dev/null || true
    rm -f "$TMP"
    echo "cannot write $FILE (read-only filesystem?); restored the backup" >&2
    exit 5
fi
echo "card page added: $FILE (backup: $BACKUP)"
