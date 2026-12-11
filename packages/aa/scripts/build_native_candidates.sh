#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build isolated native-AA candidates; this script never installs or restarts services.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
SCOURGE_ROOT="$ROOT"
THIRD_PARTY_DIR="${THIRD_PARTY_DIR:-$ROOT/third_party}"
case "$THIRD_PARTY_DIR" in /*) ;; *) THIRD_PARTY_DIR="$ROOT/$THIRD_PARTY_DIR" ;; esac
UPSTREAM="$THIRD_PARTY_DIR/gen5w-wireless-aa"
PIN="85ae4cfa010f343df90bf9de43955e290d9e92ff"
PATCH="$HERE/../patches/native-aa-delta-v5.patch"
ROOTFS="${AA_NATIVE_ROOTFS:-$ROOT/work/rootfs}"
OUT="${AA_NATIVE_OUT:-$ROOT/work/aa-native-candidates}"
case "$ROOTFS" in /*) ;; *) ROOTFS="$ROOT/$ROOTFS" ;; esac
case "$OUT" in /*) ;; *) OUT="$ROOT/$OUT" ;; esac
BASE_LIB="$ROOTFS/app/lib/liblinux-head-unit.so"
BASE_VBTD="$ROOTFS/app/bin/vbtd-51"
BASE_APP="$ROOTFS/app/bin/AppProjection"
LIB_SHA="11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267"
VBTD_SHA="55e21d077082e97f56fb113a1d3b216c0f2e63aa02fc4cd754a6593bc6cec9e0"
APP_PROJECTION_SHA="8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3"

[ -d "$UPSTREAM/.git" ] || {
    echo "missing pinned source; run scripts/00_fetch_third_party.sh --only native-aa" >&2
    exit 1
}
[ "$(git -C "$UPSTREAM" rev-parse HEAD)" = "$PIN" ] || {
    echo "native-AA source is not at pinned commit $PIN" >&2
    exit 1
}
[ -f "$PATCH" ] || { echo "missing audited delta patch: $PATCH" >&2; exit 1; }
[ -f "$BASE_LIB" ] && [ -f "$BASE_VBTD" ] && [ -f "$BASE_APP" ] || {
    echo "own stock rootfs required under $ROOTFS" >&2
    exit 1
}
lib_sha="$(sha256sum "$BASE_LIB" | cut -d' ' -f1)"
vbtd_sha="$(sha256sum "$BASE_VBTD" | cut -d' ' -f1)"
app_sha="$(sha256sum "$BASE_APP" | cut -d' ' -f1)"
[ "$lib_sha" = "$LIB_SHA" ] || { echo "liblinux-head-unit.so stock hash mismatch: $lib_sha" >&2; exit 1; }
[ "$vbtd_sha" = "$VBTD_SHA" ] || { echo "vbtd-51 stock hash mismatch: $vbtd_sha" >&2; exit 1; }
[ "$app_sha" = "$APP_PROJECTION_SHA" ] || { echo "AppProjection hash mismatch: $app_sha" >&2; exit 1; }

mkdir -p "$ROOT/work" "$OUT"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/aa-native-source.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/src"
git -C "$UPSTREAM" archive --format=tar "$PIN" | tar -xf - -C "$TMP/src"
git -C "$TMP/src" apply --check "$PATCH"
git -C "$TMP/src" apply "$PATCH"
sha256sum "$TMP/src/scripts/aa-lib/liblinux_appshim.c"
python3 - "$TMP/src/scripts/aa-lib/liblinux_appshim.c" <<'PY'
from pathlib import Path
import sys
text = Path(sys.argv[1]).read_text()
required = ("app_hook_site_matches", "0x91bb0UL", "sys_mprotect((void *)page, 0x3000, 3)")
missing = [marker for marker in required if marker not in text]
if missing:
    print("APPHOOK_GUARD_MISSING=" + ",".join(missing))
    raise SystemExit("AppProjection hook hardening patch missing from build source")
print("APPHOOK_GUARD=present")
PY

AA_APP_AUTOSTART=1 python3 "$TMP/src/scripts/aa-lib/build_liblinux_aa_tcp.py"     "$BASE_LIB" "$OUT/liblinux-head-unit.candidate.so"     "$OUT/liblinux-head-unit.delta-v4.json"
python3 "$TMP/src/scripts/vbtd/mkpatch.py" "$BASE_VBTD"     "$OUT/vbtd-51.spp-tap.candidate" "$OUT/vbtd.blobs.sh"
sha256sum "$OUT/liblinux-head-unit.candidate.so"           "$OUT/vbtd-51.spp-tap.candidate" > "$OUT/candidate-sha256.txt"
echo "Candidates built in $OUT; NOT installed. Review native-upstream.md before any deployment."
