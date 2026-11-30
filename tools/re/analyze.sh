#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# One-shot Ghidra headless helper.
#
#   tools/re/analyze.sh <binary> [pattern,pattern] [decompile]
#   tools/re/analyze.sh --process <location> <project> <program> [patterns] [decompile]
#
# Import + full analysis into /tmp/ghidra-<name>/proj-<name>, then run
# FindStringXrefs.java: every string containing a pattern, its references, the
# containing function, and with "decompile" the C of those functions.
#
# Toolchain locations are the operator's, never the repo's: override
# JAVA_HOME / GHIDRA_HEADLESS (or GHIDRA_HOME) instead of editing this file.
set -eu
export JAVA_HOME=${JAVA_HOME:-${SCOURGE_JDK:-$HOME/opt/jdk-21.0.13.1+2}}
export PATH="$JAVA_HOME/bin:$PATH"
GH=${GHIDRA_HEADLESS:-${GHIDRA_HOME:-$HOME/Development/ioniq-5-Reverse-Engineering/work/tools/ghidra/ghidra_12.2_PUBLIC}/support/analyzeHeadless}
SCRIPTS=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
POST=FindStringXrefs.java
if [ "${1:-}" = --process ]; then
    [ $# -ge 4 ] || { echo "usage: $0 --process <location> <project> <program> [patterns] [decompile]" >&2; exit 2; }
    loc=$2; proj=$3; prog=$4; pats=${5:-Pairable,Discoverab}; mode=${6:-}
    exec "$GH" "$loc" "$proj" -process "$prog" -noanalysis -scriptPath "$SCRIPTS" -postScript "$POST" "$pats" $mode
fi
[ $# -ge 1 ] || { echo "usage: $0 <binary> [patterns] [decompile]" >&2; exit 2; }
bin=$(CDPATH= cd -- "$(dirname -- "$1")" && pwd)/$(basename -- "$1")
[ -f "$bin" ] || { echo "no such binary: $1" >&2; exit 1; }
pats=${2:-Pairable,Discoverab,BluetoothService,android_auto,carplay}
mode=${3:-}
name=$(basename "$bin" | sed "s/[^A-Za-z0-9._-]/_/g")
loc=/tmp/ghidra-$name
mkdir -p "$loc"
echo "== $bin"
"$GH" "$loc" "proj-$name" -import "$bin" -scriptPath "$SCRIPTS" -postScript "$POST" "$pats" $mode 2>&1 | tee "$loc/$name.log" | grep -E "string hits|FindStringXrefs.java> (STRING|   ref|===== )|ANALYZING all|REPORT: (Analysis|Import) (succeeded|failed)|ERROR"
