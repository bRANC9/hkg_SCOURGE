#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Assemble the cleaning package: every other package's USB tree nested under
# payload/pkgs/, plus the orchestrating run_stuff.sh at the tree root.
# Usage: sh scripts/build_payload.sh [outdir]
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=$1
if [ -z "$OUT" ]; then OUT=$HERE/out/usb; fi
REPO=$(CDPATH= cd -- "$HERE/../.." && pwd)

if [ -e "$OUT/payload" ] || [ -e "$OUT/run_stuff.sh" ]; then
    echo "refusing to overwrite an existing payload in: $OUT" >&2
    exit 1
fi
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$OUT/payload/pkgs" "$OUT/docs"

build_pkg() {
    _name=$1; shift
    echo "== build $_name payload"
    rm -rf "$STAGE/$_name"
    "$@" "$STAGE/$_name"
    [ -f "$STAGE/$_name/run_stuff_restore.sh" ] || {
        echo "no restore script in $_name payload" >&2; exit 1; }
    mkdir -p "$OUT/payload/pkgs/$_name"
    # Dereference symlinks and drop modes: payloads also land on FAT/exFAT
    # sticks, which cannot store links or hardlinks (see DEVELOPING notes).
    cp -rL "$STAGE/$_name/." "$OUT/payload/pkgs/$_name/"
}

build_pkg launcher sh "$REPO/packages/launcher/scripts/build_payload.sh"
build_pkg wifi sh "$REPO/packages/wifi/scripts/build_payload.sh"
build_pkg battery sh "$REPO/packages/battery/scripts/build_payload.sh"
SCOURGE_ROOTFS=${SCOURGE_ROOTFS:-$REPO/work/rootfs} \
    build_pkg tweaks sh "$REPO/packages/tweaks/scripts/build_payload.sh"
build_pkg ambient sh "$REPO/packages/ambient/scripts/build_payload.sh"
build_pkg fake-engine sh "$REPO/packages/fake-engine/scripts/build_payload.sh"
build_pkg cand sh "$REPO/packages/cand/scripts/build_payload.sh"
build_pkg aa sh "$REPO/packages/aa/scripts/build_payload.sh"

cp -f "$HERE/scripts/run_stuff.sh" "$OUT/run_stuff.sh"
cp -f "$HERE/scripts/payload.sh" "$OUT/payload.sh"
chmod 755 "$OUT/run_stuff.sh" "$OUT/payload.sh"
printf '%s\n' "SCOURGE cleaning package: removes every SCOURGE package with its own" \
    "restore script, backs up the Wi-Fi config to the stick first, and sweeps" \
    "store state and QML caches.  Unzip onto a stick root and plug it in (or" \
    "run under SINON/usb2root via payload.sh).  Result: run_stuff_result.txt." \
    > "$OUT/README.txt"

( cd "$OUT" && find payload -type f | LC_ALL=C sort | xargs md5sum > manifest.md5 )
( cd "$OUT" && md5sum -c manifest.md5 >/dev/null )
echo "clean payload built at: $OUT"
