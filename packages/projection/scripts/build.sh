#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build/test fetched Projection+ in the ignored work tree.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
PATCHED="$ROOT/work/projection/patched"
[ -f "$PATCHED/src/projection_daemon.c" ] || { echo "run make prepare first" >&2; exit 1; }
export PROJECTION_COMMON_DIR="$ROOT/packages/common"
cd "$PATCHED"
make -C src
python3 tests/test_daemon.py
sh tests/test_artifacts.sh
sh tests/test_installer.sh
echo "Projection+ daemon/artifact/installer tests: OK"
