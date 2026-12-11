#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Laptop-side Bluetooth reconnaissance for the wireless-AA bootstrap.
# Usage: tools/bt_aa_scan.sh [HU-MAC]
set -u
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
MAC=${1:-}

for c in bluetoothctl btmon python3; do
    command -v "$c" >/dev/null 2>&1 || { echo "missing: $c" >&2; exit 1; }
done
command -v sdptool >/dev/null 2>&1 ||     echo "note: sdptool/rfcomm missing; install bluez-deprecated-tools for SDP browsing" >&2

bluetoothctl power on >/dev/null 2>&1 || true
echo "== controller"
bluetoothctl show 2>/dev/null | sed -n '1,12p'
echo "== scan (12 s; put the HU in Settings > Bluetooth discoverable mode)"
bluetoothctl --timeout 12 scan on 2>/dev/null || true
echo "== known devices"
bluetoothctl devices 2>/dev/null || true

if [ -n "$MAC" ]; then
    echo "== device $MAC"
    bluetoothctl info "$MAC" 2>/dev/null || true
    if command -v sdptool >/dev/null 2>&1; then
        echo "== SDP services"
        sdptool browse "$MAC" 2>&1 || true
        echo "== expected AA UUID: 4DE17A00-52CB-11E6-BDF4-0800200C9A66; RFCOMM channel 8"
    fi
fi

echo "== next"
echo "  python3 $HERE/aa_wpp_probe.py <HU-MAC>   # fake-phone WPP bootstrap"
echo "  sudo btmon -w /tmp/aa-bt.log            # optional HCI capture in another terminal"
