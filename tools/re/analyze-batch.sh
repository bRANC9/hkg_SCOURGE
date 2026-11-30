#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Headless Ghidra batch for the vendor binaries that matter to BT/AA/CarPlay.
# One project per binary under /tmp/ghproj-batch, results appended to the log.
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
OUT=${GHIDRA_OUT:-/tmp/ghidra-batch}
PATS="Pairable,Discoverab,BluetoothService,CancelPairing,AddPairedDevice,android_auto,AndroidAuto,carplay,CarPlay,RFCOMM,org.bluez"
mkdir -p "$OUT"
for rel in app/bin/vbtd-63 app/bin/BluetoothHMI app/bin/btsco app/lib/libCarPlayAppFramework.so app/lib/libCarPlayMediaFramework.so; do
    bin="$ROOTFS/$rel"
    [ -f "$bin" ] || { echo "SKIP missing $rel"; continue; }
    name=$(basename "$rel" | tr -c "A-Za-z0-9._-" "_")
    proj="$OUT/proj-$name"
    mkdir -p "$proj"
    echo "=== BEGIN $rel $(date -u) ==="
    "$GH" "$proj" "$name" -import "$bin" -scriptPath "$SCRIPTS" \
        -postScript FindStringXrefs.java "$PATS" decompile || echo "FAILED $rel"
    echo "=== END $rel $(date -u) ==="
done
echo "=== BATCH DONE $(date -u) ==="