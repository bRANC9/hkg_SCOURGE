#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build the dormant AA Bluetooth bootstrap payload.
#
# Usage: sh scripts/build_payload.sh [output_dir]
#
# The payload is a target-ABI LD_PRELOAD library, installed into /rw_data/aa/bt/
# dormant.  An optional empty `aa_arm` file at the stick root makes the installer
# patch the vendor boot script for a trial boot; without it nothing is armed and
# the stock Bluetooth stack keeps running.  See docs/30-vbtd-aa-bootstrap.md.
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

mkdir -p "$OUT/payload/bin" "$OUT/payload/docs" "$OUT/payload/lib" "$OUT/docs"
cp -f "$REPO/packages/common/install_io.sh" "$OUT/payload/lib/"
cp -f "$HERE/scripts/aa-vbtd-wrapper.sh" "$OUT/payload/bin/aa-vbtd-wrapper.sh"
cp -f "$HERE/scripts/aa-disarm.sh" "$OUT/payload/bin/aa-disarm.sh"
cp -f "$HERE/scripts/aa-arm-now.sh" "$OUT/payload/bin/aa-arm-now.sh"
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
echo "AA bootstrap is installed dormant unless an aa_arm marker is present."
