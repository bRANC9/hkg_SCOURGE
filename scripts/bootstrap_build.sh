#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Local, cache-aware bootstrap for the repository's common generators/builds.
# Default/check are read-only; prepare only creates the Python env or fetches
# pinned dependencies when their existing caches are incomplete.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
source "$HERE/lib.sh"

usage() {
    cat <<'EOF'
Usage: bash scripts/bootstrap_build.sh [check|env|sources|prepare] [fetch options]

  check    Read-only prerequisite/cache report (default)
  env      Reuse .venv if its required imports work; otherwise run 00_env.sh
  sources  Run the pinned, cache-aware 00_fetch_third_party.sh
  prepare  Reuse/prepare env and fetch only missing pinned-source caches

Fetch options (prepare/sources): --from-archive PATH, --only toctou|key|nudl
This helper never builds firmware, edits package/runtime/AA sources, or writes to
USB. Build entrypoints below stage only to paths under out/; do not pass a mount.
EOF
}

command_name=check
if [ "$#" -gt 0 ]; then command_name=$1; shift; fi

venv_ready() {
    local py="$SCOURGE_ROOT/.venv/bin/python"
    [ -x "$py" ] && "$py" -c 'import Crypto, deflate, cryptography' >/dev/null 2>&1
}

key_ready() {
    local key=""
    key="$(printenv TE2_CONTENT_KEY 2>/dev/null || true)"
    if [ -z "$key" ] && [ -f "$SCOURGE_ROOT/config/key.local" ]; then
        key="$(head -n 1 "$SCOURGE_ROOT/config/key.local" | tr -d '[:space:]')"
    fi
    [[ "$key" =~ ^[0-9a-fA-F]{32}$ ]] && [ "$key" != 00000000000000000000000000000000 ]
}

sources_ready() {
    [ -f "$TOCTOU_REPO/pizero/te2_encrypt.py" ] &&
    [ -f "$HKG_TOOLS_REPO/xcrypt/xcrypt.py" ] && key_ready
}

report_item() {
    local label=$1 state=$2 detail=$3
    printf '  %-24s %-9s %s\n' "$label" "$state" "$detail"
}

report() {
    local missing=0 tool rootfs
    echo "SCOURGE build bootstrap — $SCOURGE_ROOT"
    echo "Host tools:"
    for tool in python3 git make cc sha256sum; do
        if command -v "$tool" >/dev/null 2>&1; then
            report_item "$tool" ready "$(command -v "$tool")"
        else
            report_item "$tool" missing "required for common builds"
            missing=1
        fi
    done
    command -v curl >/dev/null 2>&1 && report_item curl ready "$(command -v curl)" || report_item curl optional "needed only for an uncached fetch"
    echo "Reusable caches/artifacts:"
    if venv_ready; then report_item python-venv cached "$SCOURGE_ROOT/.venv"; else report_item python-venv missing "run: bash scripts/bootstrap_build.sh env"; fi
    if sources_ready; then report_item pinned-sources cached "third_party + valid key available"; else report_item pinned-sources missing "run: bash scripts/bootstrap_build.sh sources"; fi
    if [ -x "$NUDL_BIN" ]; then report_item nudl cached "$NUDL_BIN"; else report_item nudl optional "needed only to download official firmware"; fi
    if command -v musl-gcc >/dev/null 2>&1; then
        report_item target-musl ready "$(command -v musl-gcc)"
    elif [ -x "$SCOURGE_ROOT/work/x86_64-linux-musl-cross/bin/musl-gcc" ]; then
        report_item target-musl cached "$SCOURGE_ROOT/work/x86_64-linux-musl-cross/bin/musl-gcc"
    else
        report_item target-musl missing "some unit targets require the fetched cross compiler"
    fi
    rootfs="$SCOURGE_ROOT/work/rootfs"
    if [ -n "$(printenv SCOURGE_ROOTFS 2>/dev/null || true)" ]; then rootfs=$(printenv SCOURGE_ROOTFS); fi
    [ -d "$rootfs/app/share/AppHomeScreen" ] && report_item staged-rootfs cached "$rootfs" || report_item staged-rootfs missing "needed by package payload generators"
    [ -f "$SCOURGE_ROOT/work/stock-plain.tar.gz" ] && report_item stock-plain cached "$SCOURGE_ROOT/work/stock-plain.tar.gz" || report_item stock-plain missing "needed by the full stage-1 build"
    [ -f "$SCOURGE_ROOT/out/stage1.te2" ] && report_item stage1-output cached "$SCOURGE_ROOT/out/stage1.te2" || report_item stage1-output absent "not built yet"
    echo "Common entrypoints (local staging only):"
    echo "  WiFi payload: sh packages/wifi/scripts/build_payload.sh out/bootstrap/wifi"
    echo "  Combo bundle: mkdir -p out/bootstrap/combo && sh packages/compose.sh out/bootstrap/combo battery,wifi,tweaks"
    echo "  Full stage-1: bash scripts/build_all.sh"
    echo "  Keep outputs under out/; never pass a mounted USB path to a build command."
    return "$missing"
}

prepare_env() {
    if venv_ready; then
        echo "== reusing .venv (required imports already work)"
    else
        echo "== preparing missing Python build environment"
        bash "$HERE/00_env.sh"
        venv_ready || { echo "Python environment still missing required imports" >&2; return 1; }
    fi
}

prepare_sources() {
    if sources_ready && [ "$#" -eq 0 ]; then
        echo "== reusing pinned third-party caches and local key"
    else
        bash "$HERE/00_fetch_third_party.sh" "$@"
    fi
}

case "$command_name" in
    check) report ;;
    env) prepare_env ;;
    sources) prepare_sources "$@" ;;
    prepare)
        prepare_env
        prepare_sources "$@"
        report
        ;;
    -h|--help|help) usage ;;
    *) usage >&2; exit 2 ;;
esac
