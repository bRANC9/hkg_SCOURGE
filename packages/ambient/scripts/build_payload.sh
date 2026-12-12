#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Assemble a USB payload tree (or a Store stage directory) for the Ambience app.
#
# Usage: sh scripts/build_payload.sh /path/to/output
set -eu
# Keep the cross toolchain reachable: pinning PATH here hid the repo musl-gcc, so
# `command -v musl-gcc` fell back to the host cc and the shipped daemon was a
# glibc x86-64-v3 static binary that dies with SIGILL on the head unit (2026-11-24:
# systemctl restart returned 0, no process, nothing listening on 8094).
PATH=/bin:/sbin:/usr/bin:/usr/sbin

HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${1:-}
if [ -z "$OUT" ]; then
    echo "usage: sh scripts/build_payload.sh /path/to/output" >&2
    exit 2
fi
if [ -e "$OUT" ] && [ ! -d "$OUT" ]; then
    echo "output exists and is not a directory: $OUT" >&2
    exit 1
fi
mkdir -p "$OUT"

if [ -e "$OUT/payload" ] || [ -e "$OUT/run_stuff.sh" ]; then
    echo "refusing to overwrite an existing payload in: $OUT" >&2
    exit 1
fi

# Build luced + the ALSA tap plugin with zig cc for the unit's glibc 2.25
# (the tap loads inside the vendor alsa-lib process, so it must be a glibc
# binary; zig targets x86_64-linux-gnu.2.25 baseline with the unit's own
# libasound/libdbus stubs from the extracted rootfs).  Host or musl builds
# would pull in newer glibc symbols / AVX and die on the Atom-class unit.
ZIG=$(command -v zig 2>/dev/null || true)
[ -n "$ZIG" ] || { [ -x "$HERE/../../work/zig-dist/zig" ] && ZIG="$HERE/../../work/zig-dist/zig"; }
[ -n "$ZIG" ] || {
    echo "ERROR: zig not found (needed for the glibc-2.25 target build)." >&2
    echo "       Download zig 0.14.x into work/zig-dist/ (see docs/25 or the luce README)." >&2
    exit 1
}
ROOTFS="$HERE/../../work/rootfs"
[ -f "$ROOTFS/usr/lib/libasound.so.2.0.0" ] && [ -f "$ROOTFS/usr/lib/libdbus-1.so.3.8.13" ] || {
    echo "ERROR: target stubs missing under $ROOTFS/usr/lib (libasound/libdbus from the extracted rootfs)." >&2
    exit 1
}
SYSROOT="$OUT/.sysroot/lib"
mkdir -p "$SYSROOT" "$OUT/payload/bin" "$OUT/payload/lib"
ln -sf "$ROOTFS/usr/lib/libasound.so.2.0.0" "$SYSROOT/libasound.so.2"
ln -sf libasound.so.2 "$SYSROOT/libasound.so"
ln -sf "$ROOTFS/usr/lib/libdbus-1.so.3.8.13" "$SYSROOT/libdbus-1.so.3"
ln -sf libdbus-1.so.3 "$SYSROOT/libdbus-1.so"
echo "== luce compiler: $ZIG (x86_64-linux-gnu.2.25)"
"$ZIG" cc -target x86_64-linux-gnu.2.25 -mcpu=x86_64 -O2 -Wall -Wextra -Wno-misleading-indentation \
    -I"$HERE/src/include" -shared -fPIC -o "$OUT/payload/lib/libasound_module_pcm_tap.so" \
    "$HERE/src/pcm_tap.c" -L"$SYSROOT" -lasound -Wl,-soname,libasound_module_pcm_tap.so
"$ZIG" cc -target x86_64-linux-gnu.2.25 -mcpu=x86_64 -O2 -Wall -Wextra -Wno-misleading-indentation \
    -I"$HERE/src/include" -o "$OUT/payload/bin/luced" "$HERE/src/luced.c" -L"$SYSROOT" -ldbus-1 -lm -lpthread
"$ZIG" cc -target x86_64-linux-gnu.2.25 -mcpu=x86_64 -O2 -Wall -Wextra \
    -o "$OUT/payload/bin/http_get" "$HERE/src/http_get.c" -lpthread
"$ZIG" cc -target x86_64-linux-gnu.2.25 -mcpu=x86_64 -O2 -Wall -Wextra \
    -o "$OUT/payload/bin/http_get" "$HERE/src/http_get.c" -lpthread
for _bin in "$OUT/payload/bin/luced" "$OUT/payload/lib/libasound_module_pcm_tap.so"; do
    if objdump -d "$_bin" 2>/dev/null | grep -qE '\b(ymm|zmm|vmov|vadd|vmul|vxor|vpadd)'; then
        echo "ERROR: AVX instructions in $_bin (unit has SSE4.2 only)." >&2; exit 1
    fi
    python3 - "$_bin" <<'PYEOF'
import re, sys
data = open(sys.argv[1], "rb").read()
vers = sorted(set(re.findall(rb"GLIBC_([0-9]+\.[0-9]+)", data)))
bad = [v.decode() for v in vers if [int(x) for x in v.split(b".")[:2]] > [2, 25]]
if bad:
    print("ERROR: GLIBC > 2.25 in", sys.argv[1], bad, file=sys.stderr); sys.exit(1)
PYEOF
done
cp -f "$HERE/scripts/luce-start.sh" "$OUT/payload/luce-start.sh"
cp -f "$HERE/scripts/luce-stop.sh" "$OUT/payload/luce-stop.sh"
cp -f "$HERE/artifacts/qml/luce_bridge.snippet.qml" "$OUT/payload/luce_bridge.snippet.qml"
printf 'lang=en\n' > "$OUT/payload/settings.conf"

mkdir -p "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component" \
         "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/HomeScreen" \
         "$OUT/payload/assets/ambient" "$OUT/payload/bin" \
         "$OUT/payload/systemd" "$OUT/payload/lib" "$OUT/docs"

cp "$HERE/../common/install_io.sh" "$OUT/payload/lib/"
# The launcher app registration (docs/33): one manifest, no menu-file tile.
cp "$HERE/../common/apps.sh" "$OUT/payload/lib/"
mkdir -p "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/apps"
cp "$HERE"/apps/*.app "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/apps/"
mkdir -p "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component"
cp -f "$HERE/artifacts/assets/ambient/ambient_icon_n.png" \
    "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component/"
cp "$HERE/scripts/qml_inject.sh" "$OUT/payload/lib/"

cp -a "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/AmbientPage.qml" \
      "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/HomeScreen/"
cp -a "$HERE/artifacts/assets/ambient/cabin_bg.png" \
      "$HERE/artifacts/assets/ambient/cabin_mask_upper.png" \
      "$HERE/artifacts/assets/ambient/cabin_mask_lower.png" \
      "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/HomeScreen/"
cp -a "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/component/AmbientTile.qml" \
      "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/component/AmbientSlider.qml" \
      "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component/"
cp -a "$HERE/artifacts/assets/ambient" "$OUT/payload/assets/"
cp -a "$HERE/artifacts/systemd/ambient-daemon.service" "$OUT/payload/systemd/"
cp -a "$HERE/docs/README_STICK.txt" "$OUT/README.txt"
cp -a "$HERE/docs/README_STICK.txt" "$OUT/docs/README_STICK.txt"

# Instance snippets the installer injects into the live home screen.
cp -a "$HERE/scripts/tile.instance.qml" "$OUT/payload/qml/AmbientTile.instance.qml"
cp -a "$HERE/scripts/page.instance.qml" "$OUT/payload/qml/AmbientPage.instance.qml"

cp -a "$HERE/scripts/run_stuff.sh" "$OUT/run_stuff.sh"
cp -a "$HERE/scripts/payload.sh" "$OUT/payload.sh"
chmod 755 "$OUT/payload.sh" 2>/dev/null || true
cp -a "$HERE/scripts/run_stuff_restore.sh" "$OUT/run_stuff_restore.sh"

# Shared QML components (SButton, SCard, SLabel, SStatusLine): one source, shipped
# by every package that has a page.  Must run BEFORE the manifest is generated so
# the copy is gated too.
sh "$HERE/../common/qml_shared.sh" "$OUT/payload/qml/AppHomeScreen/qml_eco3.0"
(
    cd "$OUT"
    find payload -type f -print | sort | while IFS= read -r f; do md5sum "$f"; done > manifest.md5
    md5sum -c manifest.md5 >/dev/null
)

echo "payload built at: $OUT"
echo "copy run_stuff.sh, payload/, manifest.md5 and README.txt to the stick root."
echo "restore: copy run_stuff_restore.sh over run_stuff.sh and plug the stick in."
