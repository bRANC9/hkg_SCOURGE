#!/bin/sh
# Pin the compiler: the host glibc is x86-64-v3 and any -static glibc build
# faults on the head unit (Atom-class CPU). musl-gcc keeps the baseline ISA.
MUSL_CC="$(command -v musl-gcc 2>/dev/null || true)"

# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Assemble a USB payload tree for the Battery app.
#
# Usage: sh scripts/build_payload.sh /path/to/output
set -eu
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

# Build the daemon.
( cd "$HERE/src" && make CC="${MUSL_CC:-cc}" )

mkdir -p "$OUT/payload/qml" "$OUT/payload/assets" "$OUT/payload/bin" \
         "$OUT/payload/systemd" "$OUT/backup" "$OUT/backup_current" "$OUT/docs"
mkdir -p "$OUT/payload/lib"
cp "$HERE/../common/install_io.sh" "$OUT/payload/lib/"
cp "$HERE/../common/components.sh" "$OUT/payload/lib/"
# The launcher app registration (docs/33): one manifest, no menu-file tile.
cp "$HERE/../common/apps.sh" "$OUT/payload/lib/"
mkdir -p "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/apps"
cp "$HERE"/apps/*.app "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/apps/"
# The hub tile shows the same icon as the factory tile: one PNG, both places.
mkdir -p "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component"
cp -f "$HERE/artifacts/assets/battery/battery_icon_n.png" \
    "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component/"

# OEM home-screen QML is never committed and never copied from the repo: the
# page set travels as first-party files only, and the four Advanced variants are
# taken from the owner's own capture (docs/12). BATTERY_VARIANT_DIR defaults to
# the legacy in-tree artifacts so a checkout that still carries them builds
# unchanged; a fresh clone must point it at its own derived variants (docs/07).
VARIANT_DIR=${BATTERY_VARIANT_DIR:-$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen}
cp -a "$HERE/artifacts/qml/AppHomeScreen" "$OUT/payload/qml/"
rm -f "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced"*.qml
for variant in "" ".hello" ".wifi" ".hello_wifi"; do
    source_qml="$VARIANT_DIR/QHMI_HomeScreenMain_Advanced$variant.qml"
    [ -f "$source_qml" ] || {
        echo "missing Advanced variant: $source_qml" >&2
        echo "  the vendor home screen is generated from your own capture (docs/07, docs/12)." >&2
        echo "  point BATTERY_VARIANT_DIR at it, or keep the legacy artifacts in place." >&2
        exit 1
    }
    cp -f "$source_qml" \
        "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced$variant.qml"
done
cp -a "$HERE/artifacts/assets/battery" "$OUT/payload/assets/"
cp -a "$HERE/artifacts/systemd/battery-daemon.service" "$OUT/payload/systemd/"
cp -a "$HERE/src/battery_daemon" "$OUT/payload/bin/battery_daemon"
# The passive CAN probe travels with the daemon: dormant, run only when the
# stick root carries a can_probe marker (see scripts/run_stuff.sh).
cp -a "$HERE/src/can_sniff" "$OUT/payload/bin/can_sniff"
# Passive micom-UART sniffer (docs/34): dormant unless the stick carries hud_tap.
[ -f "$HERE/src/micom_tap" ] && cp -a "$HERE/src/micom_tap" "$OUT/payload/bin/micom_tap" || true
cp -a "$HERE/src/can_uds" "$OUT/payload/bin/can_uds"
# Restore snapshot for the stick: the pre-install home screen, from the owner's
# own capture - never from a committed vendor copy (docs/12).
STOCK_QML=${BATTERY_STOCK_QML:-$HERE/backup/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.qml}
[ -f "$STOCK_QML" ] || STOCK_QML=$HERE/base/stock/HomeScreen/QHMI_HomeScreenMain_Advanced.qml
[ -f "$STOCK_QML" ] || {
    echo "missing the stock Advanced QML for the restore snapshot" >&2
    echo "  set BATTERY_STOCK_QML, or stage packages/battery/base/stock/ (docs/07)" >&2
    exit 1
}
mkdir -p "$OUT/backup/AppHomeScreen/qml_eco3.0/HomeScreen"
cp -f "$STOCK_QML" "$OUT/backup/AppHomeScreen/qml_eco3.0/HomeScreen/"
cp -a "$HERE/docs/README_STICK.txt" "$OUT/README.txt"
cp -a "$HERE/docs/MICOM_WHITELIST.md" "$OUT/docs/"

# Hash of the Hello-patched Advanced file this payload was generated from, when
# the capture has one (run_stuff.sh treats an absent file as "unknown base").
HELLO_QML=${BATTERY_HELLO_QML:-$HERE/backup/hello/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.qml}
[ -f "$HELLO_QML" ] || HELLO_QML=$HERE/base/hello/HomeScreen/QHMI_HomeScreenMain_Advanced.qml
if [ -f "$HELLO_QML" ]; then
    md5sum "$HELLO_QML" | cut -d' ' -f1 > "$OUT/payload/hello_base.md5"
fi

cp -a "$HERE/scripts/run_stuff.sh" "$OUT/run_stuff.sh"
cp -a "$HERE/scripts/payload.sh" "$OUT/payload.sh"
chmod 755 "$OUT/payload.sh" 2>/dev/null || true
cp -a "$HERE/scripts/run_stuff_restore.sh" "$OUT/run_stuff_restore.sh"
cp -a "$HERE/scripts/run_stuff_diag.sh" "$OUT/run_stuff_diag.sh"

# Shared QML components (SButton, SCard, SLabel, SStatusLine): one source, shipped
# by every package that has a page.  Must run BEFORE the manifest is generated so
# the copy is gated too.
sh "$HERE/../common/qml_shared.sh" "$OUT/payload/qml/AppHomeScreen/qml_eco3.0"
(
    cd "$OUT"
    find payload backup/AppHomeScreen -type f -print \
        | sort \
        | while IFS= read -r f; do md5sum "$f"; done \
        > manifest.md5
    md5sum -c manifest.md5 >/dev/null
)

echo "payload built at: $OUT"
echo "copy run_stuff.sh, payload/, backup/, backup_current/, manifest.md5 and README.txt to the stick root."
echo "restore: copy run_stuff_restore.sh over run_stuff.sh and plug the stick in."
