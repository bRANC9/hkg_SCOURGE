#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# aa_wireless_probe.sh — one file that answers "did the phone even try wireless AA?"
#
#   sh /rw_data/aa/bin/aa_wireless_probe.sh [output]
#
# Reads (never changes) the live state and writes $USB_DIR/aa_wireless.txt by
# default.  The AP PSK never appears: the endpoint and config are filtered.
set -u
PATH=${AA_PROBE_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}
OUT=${1:-${USB_DIR:-/media/usb}/aa_wireless.txt}
AA=/rw_data/aa
WIFI=/rw_data/wifi
say() { printf '%s\n' "$*" >> "$OUT"; }
sec() { printf '\n== %s ==\n' "$*" >> "$OUT"; }
tailf() { [ -f "$1" ] && tail -n "${2:-15}" "$1" 2>/dev/null; }

: > "$OUT" 2>/dev/null || exit 1
say "SCOURGE_AA_WIRELESS_PROBE $(date -u 2>/dev/null)"
say "boot=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null) uptime=$(cut -d' ' -f1 /proc/uptime 2>/dev/null)"

sec "markers"
for f in "$AA/ARMED" "$AA/AASDK_COMPAT" "$AA/popup.state" "$WIFI/regd.state"; do
    [ -f "$f" ] && say "$(basename "$f")=$(head -c 200 "$f" 2>/dev/null | tr '\n' ' ')"
done

sec "shim"
V=$(pidof vbtd 2>/dev/null)
say "vbtd_pid=${V:-none}"
[ -n "$V" ] && say "libaa_bootstrap_maps=$(grep -c libaa_bootstrap "/proc/$V/maps" 2>/dev/null)"
say "shim_size=$(wc -c < "$AA/bt/libaa_bootstrap.so" 2>/dev/null)"

sec "stats (written by the shim)"
cat "$AA/aa_stats.txt" 2>/dev/null || echo "aa_stats.txt absent (the shim never registered)"

sec "ap"
grep -E '"(ap_[a-z_]*|mode|wlan_on|client_[a-z_]*)"[[:space:]]*:' \
    "$WIFI/status.json" 2>/dev/null | grep -v -i -e key -e pass | tr -d '",' | head -20
say "wl_ap=$(wl -i wlan0 2>/dev/null | sed -n 's/^Current [A-Z]*: //p' | head -n 1)"
say "wl_channel=$(wl -i wlan0 channel 2>/dev/null | sed -n 's/target channel[[:space:]]*//p')"
say "assoclist:"; wl -i wlan0 assoclist 2>/dev/null | head -5
say "arp:"; tail -n +2 /proc/net/arp 2>/dev/null | head -5

sec "endpoint (key redacted)"
sed -e 's/\(psk\|key\|passphrase\)=.*/\1=<redacted>/I' "$WIFI/aa_endpoint.conf" 2>/dev/null || say "aa_endpoint.conf absent"

sec "sessiond"
say "pid=$(cat "$AA/sessiond.pid" 2>/dev/null)"
say "listening: $(netstat -ltn 2>/dev/null | grep 5288 | head -1)"
tailf "$AA/sessiond.log" 8

sec "aa bootstrap log (last 25)"
tailf "$AA/aa_bootstrap.log" 25

sec "popup log (last 8)"
tailf "$AA/aa_popup.log" 8

sec "wifi daemon (last 15)"
tailf "$WIFI/daemon.log" 15

say ""
say "READ THIS FIRST: sdp_attributes>0 means the record was published; rfcomm_opens>0 means"
say "a phone actually opened the AA channel.  opens=0 with a phone that just paired is the"
say "phone side (pairing cache / AA app setting), not this side."
exit 0
