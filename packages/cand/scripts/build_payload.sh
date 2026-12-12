#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Assemble the cand payload.  Usage: sh scripts/build_payload.sh [outdir]
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${1:-$HERE/out/usb}

if [ -e "$OUT/payload" ] || [ -e "$OUT/run_stuff.sh" ]; then
    echo "refusing to overwrite an existing payload in: $OUT" >&2
    exit 1
fi
mkdir -p "$OUT/payload/bin" "$OUT/payload/systemd" "$OUT/payload/lib" "$OUT/docs" \
         "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component"

# The cross toolchain lives at <repo>/work/, TWO levels up from packages/cand.
# A host -static glibc build is x86-64-v3 and SIGILLs on the head unit's
# Atom-class CPU (that is what killed every daemon on 2026-11-22).
export PATH="$HERE/../../work/x86_64-linux-musl-cross/bin:/usr/bin:/bin:/usr/sbin:/sbin"
CC=$(command -v musl-gcc || true)
if [ -z "$CC" ]; then
    echo "no musl-gcc: a host -static build is AVX-tainted and SIGILLs on the unit." >&2
    echo "fetch the cross toolchain (work/x86_64-linux-musl-cross)." >&2
    exit 1
fi

"$CC" -O2 -Wall -Wextra -Werror -std=c11 -march=x86-64 -mtune=generic -static \
    -o "$OUT/payload/bin/cand" "$HERE/src/cand.c" "$HERE/src/can_decode.c"

# Anything VEX-encoded means the wrong libc was linked and the unit (SSE4.2
# max) will die with SIGILL at startup.
if objdump -d "$OUT/payload/bin/cand" 2>/dev/null | grep -qE '\bv(pxor|movdq|zero|movdqu)'; then
    echo "AVX instructions in cand: the unit has none; build with the musl toolchain." >&2
    exit 1
fi

cp -f "$HERE/artifacts/systemd/cand.service" "$OUT/payload/systemd/"

# QML: the monitor page (overlay), its tile, the shared client, and the two
# injection blocks.  Model A per docs/ui/deployment-modes.md.
QML_OUT="$OUT/payload/qml/AppHomeScreen/qml_eco3.0"
mkdir -p "$QML_OUT/HomeScreen" "$QML_OUT/component"
cp -f "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/CanPage.qml" \
    "$QML_OUT/HomeScreen/"
# The hub page/registry are the launcher package's single source (no divergent
# cand copy): stage them from there so standalone cand installs carry the
# same hub the combo installs.
cp -f "$HERE/../launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ScourgeAppsPage.qml" \
    "$QML_OUT/HomeScreen/"
cp -f "$HERE/../launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ScourgeAppsRegistry.qml" \
    "$QML_OUT/HomeScreen/"
cp -f "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/component/SCanModel.qml" \
    "$QML_OUT/component/"
cp -f "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/component/CanTile.qml" \
    "$QML_OUT/component/"
cp -f "$HERE/scripts/page.instance.qml" "$OUT/payload/qml/CanPage.instance.qml"
cp -f "$HERE/scripts/tile.instance.qml" "$OUT/payload/qml/CanTile.instance.qml"
# The page-capacity patch: the home has three grid pages and a full grid hides
# every custom tile, so the installer gives the monitor its own carousel page.
cp -f "$HERE/scripts/card.instance.qml" "$OUT/payload/qml/CanCard.instance.qml"
cp -f "$HERE/scripts/card_page.sh" "$OUT/payload/lib/card_page.sh"
# The injection helper is the ambient one: brace-matched insertion, backup and
# --revert.  Copied (not linked) so this package stands alone.
cp -f "$HERE/../ambient/scripts/qml_inject.sh" "$OUT/payload/lib/"
# Shared components (SButton/SCard/SLabel/SStatusLine): one source of truth.
# Must run BEFORE the manifest is generated so the copy is digested too.
sh "$HERE/../common/qml_shared.sh" "$QML_OUT"
cp -f "$HERE/docs/README_STICK.txt" "$OUT/README.txt"

# Root-mount helper: /etc is on the read-only rootfs and this stage runs after
# the other packages restored their own read-only state.
[ -f "$HERE/../common/install_io.sh" ] || {
    echo "missing $HERE/../common/install_io.sh (install_io helper)" >&2
    exit 1
}
cp -f "$HERE/../common/install_io.sh" "$OUT/payload/lib/"
# The launcher app registration (docs/33): the CAN page declares itself in a
# manifest, so the hub lists it without any menu-file tile.
cp -f "$HERE/../common/apps.sh" "$OUT/payload/lib/"
mkdir -p "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/apps"
cp -f "$HERE"/apps/*.app "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/apps/"
mkdir -p "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component" \
         "$OUT/payload/assets/cand"
cp -f "$HERE/artifacts/assets/cand/can_icon_n.png" \
    "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component/"
cp -f "$HERE/artifacts/assets/cand/can_icon_n.png" "$OUT/payload/assets/cand/"
cp -f "$HERE/scripts/capture-can.sh" "$OUT/payload/bin/capture-can.sh"
chmod 755 "$OUT/payload/bin/capture-can.sh"
cp -f "$HERE/scripts/run_stuff.sh" "$OUT/run_stuff.sh"
cp -f "$HERE/scripts/payload.sh" "$OUT/payload.sh"
chmod 755 "$OUT/payload.sh" 2>/dev/null || true
cp -f "$HERE/scripts/run_stuff_restore.sh" "$OUT/run_stuff_restore.sh"

( cd "$OUT" && find payload -type f | LC_ALL=C sort | xargs md5sum > manifest.md5 )
( cd "$OUT" && md5sum -c manifest.md5 >/dev/null )
echo "payload built at: $OUT"
