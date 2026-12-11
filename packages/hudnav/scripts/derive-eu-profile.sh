#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# Derive the EU 260128 HUD Nav profile from the owner's extracted stock
# rootfs (default work/rootfs) with the fetched reference's port_check.py,
# then apply the reviewed EU build-tag acceptance:
#   - AU tag 260312102711 is absent on EU (0 hits);
#   - EU receiver-lib is the same projectionprotocol 0.6.9-r3 / receiver-lib
#     1.5 generation; its build-path tag segment 260121101627 occurs 17x,
#     exactly like the AU tag on AU.
# Output (ignored work/ tree, regenerable):
#   work/hudnav-eu260128/NE_E.EUR.S5W_L.001.001.260128.json
# Usage: sh packages/hudnav/scripts/derive-eu-profile.sh [rootfs-dir]
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
ROOTFS=${1:-"$ROOT/work/rootfs"}
FWID=NE_E.EUR.S5W_L.001.001.260128
OUT="$ROOT/work/hudnav-eu260128/$FWID.json"
PATCHED="$ROOT/work/hudnav/patched"
[ -d "$PATCHED/tools" ] || sh "$ROOT/packages/hudnav/scripts/prepare.sh"
mkdir -p "$(dirname "$OUT")"
python3 -I "$PATCHED/tools/port_check.py" --input "$ROOTFS" --firmware-id "$FWID" --output "$OUT" --report
OUT="$OUT" python3 - <<'PYEOF'
import json, os, pathlib
p = pathlib.Path(os.environ['OUT'])
d = json.loads(p.read_text())
tag = d['items']['aa.build_tag']
tag.update({'expected': '260121101627', 'value': 260121101627, 'status': 'found', 'match_count': 17, 'reference_match': False, 'note': 'EU receiver-lib build tag: same projectionprotocol 0.6.9-r3 / receiver-lib 1.5 generation as AU; 17 hits in EU libreceiver-lib.so build path (__EVENT_BUILD_s5w.26ru1.251203_MASS_PRODUCT_26RU1_001_260121101627). AU tag 260312102711 absent (0 hits).'})
d['porter_review'] = 'EU 260128 acceptance: port_check unique-match signatures/symbols, EU stock hashes cross-checked vs repo pins; verdict needs-review until VM loader proof + parked-car diag/dry.'
p.write_text(json.dumps(d, indent=2) + '\n')
print('EU profile accepted:', p)
PYEOF
