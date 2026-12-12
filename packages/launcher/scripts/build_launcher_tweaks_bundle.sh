#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build the Launcher + Tweaks bundle zip: both USB trees nested under
# payload/pkgs/, the bundle orchestrator at the root (with the UI restart),
# and the SINON/usb2root payload.sh shim.  Usage:
#   sh scripts/build_launcher_tweaks_bundle.sh [out-zip]
# Unzip onto a stick root and plug it in (or run via payload.sh runners).
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
REPO=$(CDPATH= cd -- "$HERE/../.." && pwd)
OUTZIP=${1:-$HERE/out/launcher-tweaks.zip}
[ -n "$OUTZIP" ] || OUTZIP=$HERE/out/launcher-tweaks.zip
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
TREE=$STAGE/tree
mkdir -p "$TREE/payload/pkgs"

sh "$REPO/packages/launcher/scripts/build_payload.sh" "$STAGE/launcher"
SCOURGE_ROOTFS=${SCOURGE_ROOTFS:-$REPO/work/rootfs} sh "$REPO/packages/tweaks/scripts/build_payload.sh" "$STAGE/tweaks"

cp -a "$STAGE/launcher/." "$TREE/payload/pkgs/launcher/"
cp -a "$STAGE/tweaks/." "$TREE/payload/pkgs/tweaks/"
cp -f "$HERE/scripts/bundle_run_stuff.sh" "$TREE/run_stuff.sh"
cp -f "$REPO/packages/launcher/scripts/payload.sh" "$TREE/payload.sh"
chmod 755 "$TREE/run_stuff.sh" "$TREE/payload.sh"
printf '%s\n' "SCOURGE Launcher + Tweaks bundle: installs the hub, then Tweaks," \
    "restarts the launcher UI, and beeps 1x at start / 5x when done." \
    > "$TREE/README.txt"

mkdir -p "$(dirname "$OUTZIP")"
python3 - "$TREE" "$OUTZIP" <<'PY'
import os, sys, zipfile
src, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zf:
    for dp, dns, fns in os.walk(src):
        dns.sort()
        for fn in sorted(fns):
            full = os.path.join(dp, fn)
            zf.write(full, os.path.relpath(full, src))
print(out, os.path.getsize(out))
PY
echo "bundle zip built at: $OUTZIP"
