#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Build an isolated 260820 rooted normal-USB update package.
# WIP: offline build/verification only; no VM or car validation.
# This script never writes to USB, starts a VM, or touches a vehicle.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_TAG="${BUILD_TAG:-260820}"
export FIRMWARE_LOCKS="$ROOT/config/firmware_locks_260820.env"
export SCOURGE_FIRMWARE_PROFILE=260820
export INPUT_DIR="$ROOT/work/build-$BUILD_TAG/input"
export STOCK_PACKAGE="$ROOT/work/fw-260820"
export WORK_DIR="$ROOT/work/build-$BUILD_TAG"
export OUT_DIR="$ROOT/out/fw-$BUILD_TAG"
export PYTHON="$ROOT/.venv/bin/python"
export TOCTOU_REPO="$ROOT/third_party/ioniq5-usb-toctou"

source "$ROOT/scripts/lib.sh"
load_te2_key

[ "$SCOURGE_FIRMWARE_ID" = "NE_E.EUR.S5W_L.001.001.260820" ] || {
    echo "ERROR: wrong firmware profile: $SCOURGE_FIRMWARE_ID" >&2; exit 1; }
[ -d "$STOCK_PACKAGE/HU/images" ] || { echo "missing official package tree: $STOCK_PACKAGE" >&2; exit 1; }
[ ! -e "$WORK_DIR" ] || { echo "refusing to overwrite existing work tree: $WORK_DIR" >&2; exit 1; }
[ ! -e "$OUT_DIR" ] || { echo "refusing to overwrite existing output: $OUT_DIR" >&2; exit 1; }

mkdir -p "$WORK_DIR" "$OUT_DIR"
"$NUDL_BIN" verify -d "$STOCK_PACKAGE"

# Stage and gate only the required package inputs; keep the 27-GB official tree
# in place and reuse its files as the stock package source.
bash "$ROOT/scripts/01_stage_inputs.sh" --from-dir "$STOCK_PACKAGE"

# Reuse the already-decrypted official 260820 rootfs to avoid duplicate work.
[ -f "$ROOT/work/fw-260820/stock-plain.tar.gz" ] || {
    echo "missing verified plaintext: work/fw-260820/stock-plain.tar.gz" >&2; exit 1; }
cp --reflink=auto "$ROOT/work/fw-260820/stock-plain.tar.gz" "$WORK_DIR/stock-plain.tar.gz"
bash "$ROOT/scripts/02_decrypt_rootfs.sh"

"$PYTHON" "$ROOT/scripts/03_patch_payload.py" \
    --stock-tar "$WORK_DIR/stock-plain.tar.gz" \
    --messages "$ROOT/config/messages.json" \
    --out "$WORK_DIR/payload"
bash "$ROOT/scripts/04_repack_rootfs.sh"
"$PYTHON" "$ROOT/scripts/05_verify_rootfs.py" \
    --container "$OUT_DIR/stage1.te2" --work "$WORK_DIR" \
    --toctou "$TOCTOU_REPO"
bash "$ROOT/scripts/07_build_patched_usb_appupgrade.sh"
bash "$ROOT/scripts/06_build_package.sh"
"$PYTHON" "$ROOT/scripts/verify_stage1_260820.py" \
    --package "$OUT_DIR/package_wrapper" --work "$WORK_DIR" \
    --stage1 "$OUT_DIR/stage1.te2" --locks "$FIRMWARE_LOCKS" --stock "$STOCK_PACKAGE" \
    --toctou "$TOCTOU_REPO"

echo "BUILD COMPLETE (offline checks only; vehicle validation still required)"
echo "Update package: $OUT_DIR/package_wrapper"
echo "Do not use package_second for the rooted install; it is the stock-wrapper control variant."
