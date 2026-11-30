#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Headless Ghidra batch for the WiFi side: the kernel driver module, the vendor
# supplicant manager and cfg80211.  Same script/patterns as the BT batch.
#
# The decrypted rootfs is the owner's own (docs/02, gitignored); its location
# comes from SCOURGE_ROOTFS, never from a hardcoded operator path.
set -u
SCRIPTS=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPTS/../.." && pwd)
ROOTFS=${SCOURGE_ROOTFS:-$ROOT/work/rootfs}
export JAVA_HOME=${JAVA_HOME:-${SCOURGE_JDK:-$HOME/opt/jdk-21.0.13.1+2}}
export PATH="$JAVA_HOME/bin:$PATH"
GH=${GHIDRA_HEADLESS:-${GHIDRA_HOME:-$HOME/Development/ioniq-5-Reverse-Engineering/work/tools/ghidra/ghidra_12.2_PUBLIC}/support/analyzeHeadless}
OUT=${GHIDRA_OUT:-/tmp/ghidra-wifi}
PATS="country_code,country,regdomain,regulatory,dhd_country,op_mode,band,5g,80211d,ieee80211_regdomain,SSID,assoc,connman,technology"
mkdir -p "$OUT"
for rel in lib/modules/4.1.27-abl/kernel/drivers/net/wireless/bcmdhd/bcmdhd.ko app/bin/supplicantmanager lib/modules/4.1.27-abl/kernel/net/wireless/cfg80211.ko; do
    bin="$ROOTFS/$rel"
    [ -f "$bin" ] || { echo "SKIP missing $rel"; continue; }
    name=$(basename "$rel" | sed "s/[^A-Za-z0-9._-]/_/g")
    proj="$OUT/proj-$name"
    mkdir -p "$proj"
    echo "=== BEGIN $rel $(date -u) ==="
    "$GH" "$proj" "$name" -import "$bin" -scriptPath "$SCRIPTS" \
        -postScript FindStringXrefs.java "$PATS" > "$OUT/$name.log" 2>&1 \
        && echo "ok $name" || echo "FAILED $rel"
    echo "=== END $rel $(date -u) ==="
done
echo "=== WIFI BATCH DONE $(date -u) ==="