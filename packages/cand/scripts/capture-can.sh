#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# CAN campaign capture on the head unit: record every frame plus the labelled
# markers the Campaign page writes, so the drive can be decoded afterwards.
#
#   capture-can.sh start [file]   default /media/usb/can-campaign-<date>.txt
#   capture-can.sh stop           stop recording, print the file
#   capture-can.sh status
#
# start installs a cand.service drop-in with --record <file> and restarts the
# service; stop removes it again.  Plug the USB stick in first (the vendor
# automounter mounts it at /media/usb).  Decode the result on a host with:
#   cand --replay <file> --mode campaign
set -u
USB_DIR=${USB_DIR:-/media/usb}
DROPIN=/etc/systemd/system/cand.service.d/50-campaign-record.conf
STATE=/rw_data/cand/campaign-file

usage() { sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
[ $# -ge 1 ] || usage
case "$1" in
start)
    [ -d "$USB_DIR" ] || { echo "no USB mount at $USB_DIR" >&2; exit 1; }
    FILE=${2:-$USB_DIR/can-campaign-$(date +%Y%m%d-%H%M%S).txt}
    case "$FILE" in /*) ;; *) FILE=$USB_DIR/$FILE ;; esac
    mkdir -p "$(dirname "$DROPIN")" /rw_data/cand || exit 1
    cat > "$DROPIN" <<EOF
[Service]
ExecStart=
ExecStart=/rw_data/cand/cand --iface can0 --port 8092 --status-file /rw_data/cand/can.json --record $FILE
EOF
    echo "$FILE" > "$STATE"
    systemctl daemon-reload && systemctl restart cand.service || exit 1
    sleep 2
    if systemctl is-active cand.service >/dev/null 2>&1; then
        echo "recording to $FILE"
    else
        echo "cand did not start; see: systemctl status cand.service" >&2
        exit 1
    fi
    ;;
stop)
    rm -f "$DROPIN"
    systemctl daemon-reload
    systemctl restart cand.service
    FILE=$(cat "$STATE" 2>/dev/null)
    rm -f "$STATE"
    [ -n "$FILE" ] && echo "stopped; recording: $FILE ($(wc -l < "$FILE" 2>/dev/null || echo 0) lines)"
    ;;
status)
    FILE=$(cat "$STATE" 2>/dev/null)
    if [ -n "$FILE" ]; then
        echo "recording: $FILE ($(wc -l < "$FILE" 2>/dev/null || echo 0) lines)"
    else
        echo "not recording"
    fi
    systemctl is-active cand.service 2>/dev/null
    ;;
*) usage ;;
esac
