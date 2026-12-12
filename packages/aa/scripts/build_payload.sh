#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build the dormant AA Bluetooth bootstrap payload.
#
# Usage: [AA_INCLUDE_SESSIOND=1] [AA_TLS_IDENTITY_DIR=/private/aasdk/cert] sh scripts/build_payload.sh [output_dir]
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
TLS_IDENTITY_DIR=${AA_TLS_IDENTITY_DIR:-}
INCLUDE_SESSIOND=${AA_INCLUDE_SESSIOND:-0}
case "$INCLUDE_SESSIOND" in
    0|1) ;;
    *) echo "AA_INCLUDE_SESSIOND must be 0 or 1" >&2; exit 1 ;;
esac

[ -d "$ROOTFS" ] || {
    echo "target rootfs missing: $ROOTFS" >&2
    echo "set SCOURGE_ROOTFS to the decrypted HU rootfs (needs lib/libc-2.25.so)" >&2
    exit 1
}

if [ -n "$TLS_IDENTITY_DIR" ]; then
    [ -s "$TLS_IDENTITY_DIR/headunit.crt" ] && [ -s "$TLS_IDENTITY_DIR/headunit.key" ] || {
        echo "TLS identity dir must contain nonempty headunit.crt and headunit.key" >&2
        exit 1
    }
    command -v openssl >/dev/null 2>&1 || {
        echo "host openssl is required to validate the external TLS identity" >&2
        exit 1
    }
    cert_public=$(openssl x509 -in "$TLS_IDENTITY_DIR/headunit.crt" -pubkey -noout 2>/dev/null) || {
        echo "cannot read TLS identity certificate" >&2
        exit 1
    }
    key_public=$(openssl pkey -in "$TLS_IDENTITY_DIR/headunit.key" -pubout 2>/dev/null) || {
        echo "cannot read TLS identity private key" >&2
        exit 1
    }
    [ "$cert_public" = "$key_public" ] || {
        echo "TLS identity certificate and private key do not match" >&2
        exit 1
    }
fi

if [ -e "$OUT" ] && [ ! -d "$OUT" ]; then
    echo "output exists and is not a directory: $OUT" >&2
    exit 1
fi
rm -rf "$OUT"
mkdir -p "$OUT"

echo "== build target-ABI AA bootstrap shim =="
python3 "$REPO/tools/aa/build_target.py" \
    --rootfs "$ROOTFS" --out "$OUT/payload/bin/libaa_bootstrap.so"
if [ "$INCLUDE_SESSIOND" = 1 ]; then
    echo "== build baseline x86-64 musl AA session daemon =="
    make -C "$HERE" target-aa-sessiond
fi

mkdir -p "$OUT/payload/bin" "$OUT/payload/docs" "$OUT/payload/lib" "$OUT/docs"
if [ "$INCLUDE_SESSIOND" = 1 ]; then
    cp -f "$HERE/aa_sessiond.target" "$OUT/payload/bin/aa_sessiond"
    chmod 755 "$OUT/payload/bin/aa_sessiond"
fi
if [ -n "$TLS_IDENTITY_DIR" ]; then
    mkdir -p "$OUT/payload/aa/tls"
    cp -f "$TLS_IDENTITY_DIR/headunit.crt" "$OUT/payload/aa/tls/headunit.crt"
    cp -f "$TLS_IDENTITY_DIR/headunit.key" "$OUT/payload/aa/tls/headunit.key"
    chmod 644 "$OUT/payload/aa/tls/headunit.crt"
    chmod 600 "$OUT/payload/aa/tls/headunit.key"
fi
cp -f "$REPO/packages/common/install_io.sh" "$OUT/payload/lib/"
cp -f "$HERE/scripts/aa-vbtd-wrapper.sh" "$OUT/payload/bin/aa-vbtd-wrapper.sh"
cp -f "$HERE/scripts/aa-disarm.sh" "$OUT/payload/bin/aa-disarm.sh"
cp -f "$HERE/scripts/aa-arm-now.sh" "$OUT/payload/bin/aa-arm-now.sh"
cp -f "$HERE/scripts/aa-popup-choice.sh" "$OUT/payload/bin/aa-popup-choice.sh"
cp -f "$HERE/scripts/aa_wireless_probe.sh" "$OUT/payload/bin/aa_wireless_probe.sh"
cp -f "$HERE/scripts/run_stuff.sh" "$OUT/run_stuff.sh"
cp -f "$HERE/scripts/payload.sh" "$OUT/payload.sh"
chmod 755 "$OUT/payload.sh" 2>/dev/null || true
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
if [ "$INCLUDE_SESSIOND" = 1 ]; then
    echo "Target AA session daemon is included but not started by this payload."
else
    echo "AA session daemon omitted (set AA_INCLUDE_SESSIOND=1 to build/include it)."
fi
if [ -n "$TLS_IDENTITY_DIR" ]; then
    echo "External head-unit TLS identity is included; protect the USB media."
else
    echo "No TLS credentials included (default)."
fi
