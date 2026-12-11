#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Use the USB Wi-Fi installer with private, writable staging on an existing HU.
set -euo pipefail
umask 077
usage() {
    echo "usage: $0 install USER@HOST PORT PAYLOAD_DIR BACKUP_PARENT [CONTROL_SOCKET]" >&2
    exit 2
}
die() { printf 'wifi-ssh: %s\n' "$*" >&2; exit 1; }
[ "$#" -ge 5 ] && [ "$#" -le 6 ] && [ "$1" = install ] || usage
host=$2 port=$3 payload=$4 backup_parent=$5
[[ $host =~ ^[a-zA-Z0-9_][a-zA-Z0-9_.-]*@[a-zA-Z0-9][a-zA-Z0-9_.:-]*$ ]] || usage
[[ $port =~ ^[0-9]{1,5}$ ]] && (( 10#$port >= 1 && 10#$port <= 65535 )) || usage
ssh_opts=(-p "$port" -o BatchMode=yes -o StrictHostKeyChecking=yes)
if [ "$#" = 6 ]; then ssh_opts+=(-S "$6"); fi
remote() { ssh "${ssh_opts[@]}" "$host" "$@"; }
[ -f "$payload/run_stuff.sh" ] && [ ! -L "$payload/run_stuff.sh" ] &&
    [ -s "$payload/manifest.md5" ] && [ ! -L "$payload/manifest.md5" ] &&
    [ -d "$payload/payload" ] && [ -d "$payload/backup" ] || die 'use a freshly built Wi-Fi USB payload directory'
(cd "$payload" && md5sum -c manifest.md5 >/dev/null) || die 'Wi-Fi payload manifest mismatch'
printf 'Parked HU only. Wi-Fi/SSH and the UI may restart. Type INSTALL-WIFI-SSH to continue: ' >&2
IFS= read -r answer
[ "$answer" = INSTALL-WIFI-SSH ] || die 'cancelled; HU unchanged'
mkdir -p -- "$backup_parent"
local_dir=$(mktemp -d -- "$backup_parent/wifi-hu.XXXXXXXX")

stage=$(remote 'set -eu; umask 077; [ "$(id -u)" = 0 ]; command -v systemd-run >/dev/null; [ ! -e /run/scourge-aa-radio-guard ] && [ ! -e /rw_data/aa/wireless-aa-state/install.state ]; systemctl is-active --quiet wifi-daemon.service; mktemp -d /rw_data/wifi-ssh.XXXXXXXX') ||
    die 'HU preflight failed (root, installed Wi-Fi service, systemd-run, no AA WIP install required)'
[[ $stage =~ ^/rw_data/wifi-ssh.[a-zA-Z0-9]{8}$ ]] || die 'unexpected HU staging directory'
printf 'HU staging: %s\nLaptop backup: %s\n' "$stage" "$local_dir"

# Snapshot the installed software before uploading or restarting anything. Do
# not download config, keys, or account databases in the standard backup.
remote "sh -s '$stage'" <<'HU'
set -eu
umask 077
stage=$1
cd /
set -- app/share/AppHomeScreen/qml_eco3.0 rw_data/wifi/wifi_daemon etc/systemd/system/wifi-daemon.service
[ ! -d app/share/AppHomeScreen/wifi ] || set -- "$@" app/share/AppHomeScreen/wifi
[ ! -d rw_data/wifi/bin ] || set -- "$@" rw_data/wifi/bin
tar -cf "$stage/before.tar" "$@"
cd "$stage"
sha256sum before.tar > before.sha256
HU
remote "cd '$stage' && cat before.tar" > "$local_dir/before.tar"
remote "cd '$stage' && cat before.sha256" > "$local_dir/before.sha256"
(cd "$local_dir" && sha256sum -c before.sha256 && tar -tf before.tar >/dev/null) || die 'laptop backup verification failed; install not started'
# No stick-root override files are included: existing connection settings stay
# under control of the regular installer's upgrade policy.
tar -C "$payload" -cf - run_stuff.sh manifest.md5 payload backup |
    remote "umask 077; tar -xf - -C '$stage'"
unit="scourge-wifi-ssh-${stage##*.}"
printf '%s\n%s\n' "$stage" "$unit" > "$local_dir/hu-install.txt"
# Once accepted by systemd the installer is not tied to the SSH connection.
remote "sh -s '$stage' '$unit'" <<'HU'
set -eu
stage=$1 unit=$2
[ ! -e /run/scourge-aa-radio-guard ] && [ ! -e /rw_data/aa/wireless-aa-state/install.state ]
cd "$stage"
md5=md5sum
command -v md5sum >/dev/null 2>&1 || md5=md5sum.coreutils
"$md5" -c manifest.md5 >/dev/null
systemd-run --unit="$unit" /bin/sh -c '
    umask 077
    dir=$1
    export USB_DIR="$dir" SCOURGE_STICK_DIR="$dir" SCOURGE_WIFI_SSH_STAGE=1
    /bin/sh "$dir/run_stuff.sh" > "$dir/installer.log" 2>&1
    rc=$?
    printf "%s\n" "$rc" > "$dir/installer.exit"
    exit "$rc"
' sh "$stage"
HU
printf 'Installation queued, not yet verified. After reconnecting: %s/run_stuff_result.txt and %s/installer.exit\n' "$stage" "$stage"
