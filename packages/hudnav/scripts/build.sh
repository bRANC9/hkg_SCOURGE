#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build and test the patched HUD Nav reference in the ignored work tree.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
PATCHED="$ROOT/work/hudnav/patched"
[ -f "$PATCHED/src/daemon.c" ] || { echo "run make prepare first" >&2; exit 1; }
export HUDNAV_REFERENCE_BUILD=1
export HUDNAV_ALLOW_REFERENCE=1
cd "$PATCHED"
sh scripts/test.sh
# Package-shape check only: this reference kit is not deployable.
sh scripts/make-car-kit.sh out/reference-kit >/dev/null
(cd out/reference-kit && sha256sum -c SHA256SUMS >/dev/null)
echo "HUD Nav reference build/tests/package shape: OK"
