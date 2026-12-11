#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Host smoke test for the luce daemon (NDG-derived): zig build (glibc 2.25
# target), ABI gate, then live HTTP/sim behaviour on loopback. Skips when
# zig or the extracted rootfs stubs are unavailable.
set -u
HERE=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)
T=$(mktemp -d)
trap 'kill $(cat "$T/luced.pid" 2>/dev/null) 2>/dev/null; rm -rf "$T"' EXIT INT TERM
ZIG=$(command -v zig 2>/dev/null || true)
[ -n "$ZIG" ] || { [ -x "$ROOT/work/zig-dist/zig" ] && ZIG="$ROOT/work/zig-dist/zig"; }
if [ -z "$ZIG" ] || [ ! -f "$ROOT/work/rootfs/usr/lib/libasound.so.2.0.0" ]; then
    echo "SKIP: zig or rootfs stub libs unavailable"
    exit 0
fi
SYSROOT="$T/sysroot"
mkdir -p "$SYSROOT"
ln -sf "$ROOT/work/rootfs/usr/lib/libasound.so.2.0.0" "$SYSROOT/libasound.so.2"
ln -sf libasound.so.2 "$SYSROOT/libasound.so"
ln -sf "$ROOT/work/rootfs/usr/lib/libdbus-1.so.3.8.13" "$SYSROOT/libdbus-1.so.3"
ln -sf libdbus-1.so.3 "$SYSROOT/libdbus-1.so"
"$ZIG" cc -target x86_64-linux-gnu.2.25 -mcpu=x86_64 -O2 -Wall -Wextra -Wno-misleading-indentation \
    -I"$HERE/src/include" -shared -fPIC -o "$T/libasound_module_pcm_tap.so" \
    "$HERE/src/pcm_tap.c" -L"$SYSROOT" -lasound -Wl,-soname,libasound_module_pcm_tap.so || { echo "FAIL: tap build"; exit 1; }
"$ZIG" cc -target x86_64-linux-gnu.2.25 -mcpu=x86_64 -O2 -Wall -Wextra -Wno-misleading-indentation \
    -I"$HERE/src/include" -o "$T/luced" "$HERE/src/luced.c" -L"$SYSROOT" -ldbus-1 -lm -lpthread || { echo "FAIL: luced build"; exit 1; }
echo "ok - zig builds (tap + luced)"
for _bin in "$T/luced" "$T/libasound_module_pcm_tap.so"; do
    if objdump -d "$_bin" 2>/dev/null | grep -qE '\b(ymm|zmm|vmov|vadd|vmul|vxor|vpadd)'; then
        echo "FAIL: AVX in $_bin"; exit 1
    fi
    python3 - "$_bin" <<'PYEOF'
import re, sys
data = open(sys.argv[1], "rb").read()
vers = sorted(set(re.findall(rb"GLIBC_([0-9]+\.[0-9]+)", data)))
bad = [v.decode() for v in vers if [int(x) for x in v.split(b".")[:2]] > [2, 25]]
if bad:
    print("FAIL: GLIBC > 2.25 in", sys.argv[1], bad); sys.exit(1)
PYEOF
done
echo "ok - ABI gate (GLIBC<=2.25, no AVX)"
printf 'lang=en\n' > "$T/settings.conf"
"$T/luced" --port 18790 --settings "$T/settings.conf" > "$T/luced.log" 2>&1 &
echo $! > "$T/luced.pid"
sleep 2
curl -s --max-time 5 http://127.0.0.1:18790/status > "$T/st0.json" || { echo "FAIL: /status unreachable"; cat "$T/luced.log"; exit 1; }
grep -q '"mode": "dual"' "$T/st0.json" || { echo "FAIL: default mode"; cat "$T/st0.json"; exit 1; }
curl -s --max-time 5 "http://127.0.0.1:18790/sim?speed=120" >/dev/null || { echo "FAIL: /sim"; exit 1; }
sleep 1
curl -s --max-time 5 http://127.0.0.1:18790/status > "$T/st1.json"
grep -q '"speed_kmh": 120' "$T/st1.json" || { echo "FAIL: sim speed not reflected"; cat "$T/st1.json"; exit 1; }
echo "ok - /status + /sim speed"
curl -s --max-time 5 "http://127.0.0.1:18790/mode?set=off" >/dev/null || { echo "FAIL: /mode off"; exit 1; }
sleep 1
curl -s --max-time 5 http://127.0.0.1:18790/status | grep -q '"mode": "off"' || { echo "FAIL: mode off not reflected"; exit 1; }
echo "ok - /mode?set=off"
echo "luce: all checks passed"
