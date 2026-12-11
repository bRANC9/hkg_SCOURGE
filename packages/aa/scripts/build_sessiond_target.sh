#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build the AA session daemon for the HU's baseline x86-64 musl ABI.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
REPO=$(CDPATH= cd -- "$HERE/../.." && pwd)
WORK=${SCOURGE_WORK:-"$REPO/work"}
OUT=${1:-"$HERE/aa_sessiond.target"}
TARGET_CC=${TARGET_CC:-}
if [ -z "$TARGET_CC" ]; then
    TARGET_CC=$(command -v musl-gcc 2>/dev/null || true)
fi
if [ -z "$TARGET_CC" ] && [ -x "$WORK/x86_64-linux-musl-cross/bin/musl-gcc" ]; then
    TARGET_CC="$WORK/x86_64-linux-musl-cross/bin/musl-gcc"
fi
[ -x "$TARGET_CC" ] || {
    echo "musl-gcc missing; run scripts/00_fetch_third_party.sh first" >&2
    exit 1
}
TARGET_MACHINE=$("$TARGET_CC" -dumpmachine)
case "$TARGET_MACHINE" in
    *x86_64*musl*) ;;
    *) echo "expected x86-64 musl compiler, got $TARGET_MACHINE" >&2; exit 1 ;;
esac

OPENSSL_VERSION=3.5.10
OPENSSL_SHA256=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03
OPENSSL_URL="https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL_VERSION/openssl-$OPENSSL_VERSION.tar.gz"
OPENSSL_ARCHIVE=${OPENSSL_SOURCE_ARCHIVE:-"$WORK/openssl-$OPENSSL_VERSION.tar.gz"}
OPENSSL_PREFIX="$WORK/aa-openssl-$OPENSSL_VERSION-musl"
STAMP="$OPENSSL_PREFIX/.build-stamp"
STAMP_VALUE="$OPENSSL_VERSION $TARGET_MACHINE $TARGET_CC"
mkdir -p "$WORK"
if [ ! -f "$OPENSSL_ARCHIVE" ]; then
    python3 - "$OPENSSL_URL" "$OPENSSL_ARCHIVE" <<'PY'
import os
import sys
import urllib.request
url, path = sys.argv[1:]
temporary = path + ".download"
try:
    urllib.request.urlretrieve(url, temporary)
    os.replace(temporary, path)
finally:
    if os.path.exists(temporary):
        os.unlink(temporary)
PY
fi
printf '%s  %s\n' "$OPENSSL_SHA256" "$OPENSSL_ARCHIVE" | sha256sum -c -

stamp_contents=
if [ -f "$STAMP" ]; then IFS= read -r stamp_contents < "$STAMP" || true; fi
if [ "$stamp_contents" != "$STAMP_VALUE" ] ||
   [ ! -s "$OPENSSL_PREFIX/lib/libssl.a" ] ||
   [ ! -s "$OPENSSL_PREFIX/lib/libcrypto.a" ]; then
    TEMP=$(mktemp -d "$WORK/aa-sessiond-build.XXXXXX")
    trap 'rm -rf "$TEMP"' EXIT HUP INT TERM
    tar -xzf "$OPENSSL_ARCHIVE" -C "$TEMP"
    OPENSSL_SRC="$TEMP/openssl-$OPENSSL_VERSION"
    [ -d "$OPENSSL_SRC" ] || { echo "bad OpenSSL source archive" >&2; exit 1; }
    (
        cd "$OPENSSL_SRC"
        CC="$TARGET_CC" CFLAGS="-O2 -fPIC -march=x86-64 -mtune=generic"             ./Configure linux-x86_64 no-shared no-tests no-asm no-async no-dso no-comp no-zlib             --prefix="$OPENSSL_PREFIX" --openssldir="$OPENSSL_PREFIX/ssl" --libdir=lib
        make -j"${AA_BUILD_JOBS:-2}"
        make install_sw DESTDIR="$TEMP/stage"
    )
    mkdir -p "$OPENSSL_PREFIX"
    cp -R "$TEMP/stage$OPENSSL_PREFIX/." "$OPENSSL_PREFIX/"
    printf '%s\n' "$STAMP_VALUE" > "$STAMP"
    rm -rf "$TEMP"
    trap - EXIT HUP INT TERM
fi

OUT_TMP="$WORK/aa_sessiond.target.$$"
trap 'rm -f "$OUT_TMP"' EXIT HUP INT TERM
"$TARGET_CC" -O2 -std=c11 -march=x86-64 -mtune=generic -static-pie     -Wall -Wextra -Werror -pedantic -Wshadow     -Wl,-z,relro,-z,now,-z,noexecstack     -I"$OPENSSL_PREFIX/include" -o "$OUT_TMP"     "$HERE/daemon/aa_session_daemon.c"     "$HERE/src/aa_wire.c" "$HERE/src/aa_channels.c" "$HERE/src/aa_proto.c"     "$HERE/src/aa_control.c" "$HERE/src/aa_tls.c" "$HERE/src/aa_sensor.c"     "$HERE/src/aa_session.c" "$HERE/src/aa_aoap.c" "$HERE/src/aa_btboot.c"     "$HERE/src/aa_mirror.c" "$HERE/src/aa_mirror_session.c" "$HERE/src/aa_ap.c"     "$HERE/src/aa_wireless.c" "$HERE/src/aa_rfcomm.c" "$HERE/src/aa_sdp.c"     "$HERE/src/aa_nav.c" "$HERE/src/aa_cluster.c" "$HERE/src/aa_bridge.c"     "$HERE/src/aa_bridge_router.c" "$HERE/src/aa_bridge_runtime.c"     "$HERE/src/aa_vehicle_profile.c" "$HERE/src/aa_vehicle_status.c"     "$HERE/transport/aa_tcp.c" "$HERE/transport/aa_tls_openssl.c"     -Wl,--start-group "$OPENSSL_PREFIX/lib/libssl.a" "$OPENSSL_PREFIX/lib/libcrypto.a"     -Wl,--end-group -ldl -pthread

python3 - "$OUT_TMP" <<'PY'
import subprocess
import sys
path = sys.argv[1]
def readelf(*args):
    return subprocess.run(["readelf", *args, path], check=True, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout
header = readelf("-h")
if "ELF64" not in header or "Advanced Micro Devices X86-64" not in header:
    raise SystemExit("session daemon must be ELF64 x86-64")
programs = readelf("-l")
if "INTERP" in programs:
    raise SystemExit("session daemon must not require a dynamic interpreter")
dynamic = readelf("-d")
if "NEEDED" in dynamic:
    raise SystemExit("session daemon must not have shared-library dependencies")
notes = readelf("-n")
if any(level in notes for level in ("x86-64-v2", "x86-64-v3", "x86-64-v4")):
    raise SystemExit("session daemon requires an ISA newer than baseline x86-64")
PY
"$OUT_TMP" --help >/dev/null
mkdir -p "$(dirname -- "$OUT")"
cp -f "$OUT_TMP" "$OUT"
chmod 755 "$OUT"
sha256=$(sha256sum "$OUT" | cut -d' ' -f1)
echo "AA_SESSIOND_TARGET_BUILD=OK path=$OUT machine=$TARGET_MACHINE openssl=$OPENSSL_VERSION sha256=$sha256"
