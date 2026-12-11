#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Host-side streamer/controller for the reversible HU Wireless AA WIP test.
set -euo pipefail

usage() {
    echo "usage: $0 status|install|restore --host HOST --user USER --port PORT [--control-path PATH] [--bundle DIR] [--allow-wip]" >&2
    exit 2
}
die() { echo "wireless-aa: $*" >&2; exit 1; }
[ "$#" -ge 1 ] || usage
MODE=$1
shift
HOST=
USER_NAME=
PORT=
BUNDLE=
CONTROL_PATH=
ALLOW_WIP=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --host) [ "$#" -ge 2 ] || usage; HOST=$2; shift 2;;
        --user) [ "$#" -ge 2 ] || usage; USER_NAME=$2; shift 2;;
        --port) [ "$#" -ge 2 ] || usage; PORT=$2; shift 2;;
        --bundle) [ "$#" -ge 2 ] || usage; BUNDLE=$2; shift 2;;
        --control-path) [ "$#" -ge 2 ] || usage; CONTROL_PATH=$2; shift 2;;
        --allow-wip) ALLOW_WIP=1; shift;;
        *) usage;;
    esac
done
set -u
[ -n "$HOST" ] && [ -n "$USER_NAME" ] && [ -n "$PORT" ] || usage
case "$HOST" in -*|*/*|*' '*) die "invalid host argument";; esac
case "$USER_NAME" in -*|*' '*|*'@'*) die "invalid user argument";; esac
case "$PORT" in ''|*[!0-9]*) die "port must be numeric";; esac
[ "$PORT" -ge 1 ] && [ "$PORT" -le 65535 ] || die "port out of range"
DEST=$USER_NAME@$HOST
SSH_OPTS=(-p "$PORT" -o BatchMode=yes)
if [ -n "$CONTROL_PATH" ]; then SSH_OPTS+=(-S "$CONTROL_PATH"); fi
REMOTE_BUNDLE=/rw_data/aa/wireless-aa-bundle
REMOTE_RUNTIME=$REMOTE_BUNDLE/wireless_hu_runtime.sh
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
command -v ssh >/dev/null 2>&1 || die "ssh is required"

case "$MODE" in
    status)
        ssh "${SSH_OPTS[@]}" "$DEST" "test -x '$REMOTE_RUNTIME' && sh '$REMOTE_RUNTIME' status"
        ;;
    install)
        [ "$ALLOW_WIP" = 1 ] || die "install is WIP; pass --allow-wip and confirm interactively"
        [ -n "$BUNDLE" ] || die "--bundle is required for install"
        command -v tar >/dev/null 2>&1 || die "tar is required"
        command -v python3 >/dev/null 2>&1 || die "python3 is required for local bundle verification"
        python3 "$ROOT/tools/aa/build_wireless_bundle.py" verify "$BUNDLE"
        printf 'This will restart Bluetooth and AppProjection. Disconnect wired Android Auto first. Type INSTALL-WIP-AA to continue: '
        IFS= read -r answer
        [ "$answer" = INSTALL-WIP-AA ] || die "confirmation did not match; no HU changes made"
        ssh "${SSH_OPTS[@]}" "$DEST"             "if [ -e /rw_data/aa/wireless-aa-state/install.state ]; then echo 'active installation: restore first' >&2; exit 1; fi; mkdir -p '$REMOTE_BUNDLE'"
        tar -C "$BUNDLE" -cf - . | ssh "${SSH_OPTS[@]}" "$DEST"             "tar -xf - -C '$REMOTE_BUNDLE'"
        ssh "${SSH_OPTS[@]}" "$DEST"             "sh '$REMOTE_RUNTIME' install --apply-experimental"
        ;;
    restore)
        printf 'This restores stock VBTD and AppProjection. Type RESTORE-AA to continue: '
        IFS= read -r answer
        [ "$answer" = RESTORE-AA ] || die "confirmation did not match; no HU changes made"
        ssh "${SSH_OPTS[@]}" "$DEST"             "test -x '$REMOTE_RUNTIME' && sh '$REMOTE_RUNTIME' restore"
        ;;
    *) usage;;
esac
