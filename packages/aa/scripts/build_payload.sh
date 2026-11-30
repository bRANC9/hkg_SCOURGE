#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build the dormant AA Bluetooth bootstrap payload.
#
# Usage: sh scripts/build_payload.sh [output_dir]
#
# The payload is a single target-ABI LD_PRELOAD library.  It is installed into
# /rw_data/aa/bt/ but never armed by the installer: vbtd is not restarted and
# the stock Bluetooth stack keeps running until AA_BOOTSTRAP_RUN=1 is set
# explicitly (see docs/30-vbtd-aa-bootstrap.md).
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
REPO=$(CDPATH= cd -- "$HERE/../.." && pwd)
OUT=${1:-"$HERE/out/usb"}
ROOTFS=${SCOURGE_ROOTFS:-"$REPO/work/rootfs"}

[ -d "$ROOTFS" ] || {
    echo "target rootfs missing: $ROOTFS" >&2
    echo "set SCOURGE_ROOTFS to the decrypted HU rootfs (needs lib/libc-2.25.so)" >&2
    exit 1
}

if [ -e "$OUT" ] && [ ! -d "$OUT" ]; then
    echo "output exists and is not a directory: $OUT" >&2
    exit 1
fi
rm -rf "$OUT"
mkdir -p "$OUT"

echo "== build target-ABI AA bootstrap shim =="
python3 "$REPO/tools/aa/build_target.py" \
    --rootfs "$ROOTFS" --out "$OUT/payload/bin/libaa_bootstrap.so"

mkdir -p "$OUT/payload/bin" "$OUT/payload/docs" "$OUT/docs"
cp -f "$HERE/scripts/run_stuff.sh" "$OUT/run_stuff.sh"
cp -f "$HERE/scripts/run_stuff_restore.sh" "$OUT/run_stuff_restore.sh"
cp -f "$HERE/docs/README_STICK.txt" "$OUT/README.txt"
cp -f "$HERE/docs/README_STICK.txt" "$OUT/docs/README_STICK.txt"
cp -f "$HERE/docs/README_STICK.txt" "$OUT/payload/docs/README.txt"

(
    cd "$OUT"
    find payload -type f -print | sort | while IFS= read -r f; do md5sum "$f"; done > manifest.md5
    md5sum -c manifest.md5 >/dev/null
)

echo "payload built at: $OUT"
echo "AA bootstrap is installed dormant; it is never armed by this payload."
