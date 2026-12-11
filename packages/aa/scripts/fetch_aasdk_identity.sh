#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Fetch the public AASDK head-unit identity into a private, ignored work directory.
# Source/provenance: https://github.com/alimorgaan/AA-Bridge/tree/main/app/src/main/assets/aa
# The private key is a published JVC Kenwood vendor identity; do not commit or redistribute it.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
REPO=$(CDPATH= cd -- "$HERE/../.." && pwd)
DEST=${1:-"$REPO/work/aa-aasdk-identity"}
PARENT=$(dirname -- "$DEST")
BASE_URL=https://raw.githubusercontent.com/alimorgaan/AA-Bridge/main/app/src/main/assets/aa
CRT_BLOB_SHA1=e6069c75e17ecd66e4fb6f6a1db3f412163e2b20
KEY_BLOB_SHA1=dfdcd08e914bbe560c8f32ada8569e154664532b
LEAF_SHA256=1C0E0EF9E672DD1A63AB4D61AFAA8996A57CA7AA966D1922B97D8F9385EA3C35

[ ! -e "$DEST" ] || { echo "destination already exists; choose a fresh private directory: $DEST" >&2; exit 1; }
command -v python3 >/dev/null 2>&1 || { echo "python3 is required" >&2; exit 1; }
command -v openssl >/dev/null 2>&1 || { echo "host openssl is required to verify the identity" >&2; exit 1; }
mkdir -p "$PARENT"
TMP=$(mktemp -d "$PARENT/.aa-aasdk-identity.XXXXXX")
trap 'if [ -n "${TMP:-}" ] && [ -d "$TMP" ]; then rm -rf "$TMP"; fi' EXIT HUP INT TERM
python3 - "$BASE_URL" "$TMP" "$CRT_BLOB_SHA1" "$KEY_BLOB_SHA1" <<'PY'
import hashlib
import pathlib
import sys
import urllib.request
base, directory, expected_crt, expected_key = sys.argv[1:]
root = pathlib.Path(directory)
for name, expected in (("headunit.crt", expected_crt), ("headunit.key", expected_key)):
    request = urllib.request.Request(base + "/" + name, headers={"User-Agent": "SCOURGE-AA-identity-fetch"})
    with urllib.request.urlopen(request, timeout=30) as response:
        data = response.read()
    blob = hashlib.sha1(b"blob " + str(len(data)).encode() + bytes([0]) + data).hexdigest()
    if blob != expected:
        raise SystemExit("source blob hash mismatch for " + name)
    (root / name).write_bytes(data)
    print(name + " source blob verified")
PY
cert_public=$(openssl x509 -in "$TMP/headunit.crt" -pubkey -noout 2>/dev/null) || { echo "cannot parse AASDK certificate" >&2; exit 1; }
key_public=$(openssl pkey -in "$TMP/headunit.key" -pubout 2>/dev/null) || { echo "cannot parse AASDK private key" >&2; exit 1; }
[ "$cert_public" = "$key_public" ] || { echo "AASDK certificate and private key do not match" >&2; exit 1; }
fingerprint=$(openssl x509 -in "$TMP/headunit.crt" -noout -fingerprint -sha256 2>/dev/null) || { echo "cannot fingerprint AASDK certificate" >&2; exit 1; }
fingerprint=${fingerprint#*=}
fingerprint=$(printf "%s" "$fingerprint" | tr -d ":" | tr "[:lower:]" "[:upper:]")
[ "$fingerprint" = "$LEAF_SHA256" ] || { echo "AASDK leaf fingerprint mismatch" >&2; exit 1; }
chmod 700 "$TMP"
chmod 644 "$TMP/headunit.crt"
chmod 600 "$TMP/headunit.key"
mv "$TMP" "$DEST"
TMP=
trap - EXIT HUP INT TERM
echo "AASDK identity downloaded and verified in: $DEST"
echo "Leaf SHA-256: 1C:0E:0E:F9:E6:72:DD:1A:63:AB:4D:61:AF:AA:89:96:A5:7C:A7:AA:96:6D:19:22:B9:7D:8F:93:85:EA:3C:35"
echo "Use only in a private payload; it identifies this HU as JVC Kenwood."
