#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Prepare the fetched HUD Nav reference and apply SCOURGE's local patch series.
# No upstream source is copied into a tracked path; work/ and third_party/ are ignored.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
HERE="$ROOT/packages/hudnav"
PIN=734dd8b2564decd0df7a07de29c6c7f10fbf3d40
UPSTREAM="$ROOT/third_party/hudnav-upstream"
WORK="$ROOT/work/hudnav"

sh "$ROOT/scripts/00_fetch_third_party.sh" --only hudnav
[ "$(git -C "$UPSTREAM" rev-parse HEAD)" = "$PIN" ] || {
    echo "ERROR: HUD Nav upstream pin mismatch" >&2; exit 1; }

rm -rf "$WORK/pristine" "$WORK/patched"
mkdir -p "$WORK"
cp -a "$UPSTREAM/packages/hudnav" "$WORK/pristine"
cp -a "$WORK/pristine" "$WORK/patched"

for patch in "$HERE"/patches/*.patch; do
    [ -f "$patch" ] || continue
    echo "== applying $(basename "$patch")"
    rel="${WORK#"$ROOT"/}/patched"
    git -C "$ROOT" apply --check --directory="$rel" "$patch"
    git -C "$ROOT" apply --directory="$rel" "$patch"
done

cp "$ROOT/packages/aa/src/aa_cluster.c" "$ROOT/packages/aa/src/aa_cluster.h" "$WORK/patched/src/"
printf '%s\n' "$PIN" > "$WORK/UPSTREAM_COMMIT"
echo "prepared: $WORK/patched"
