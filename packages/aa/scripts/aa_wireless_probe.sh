#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# aa_wireless_probe.sh — read-only boundary check for a wireless-AA attempt.
#
#   sh /rw_data/aa/bin/aa_wireless_probe.sh [output]
#
# It records presence/counts and sanitized logs only. It never calls ListenSPP,
# starts/stops a service, changes radio state, or dumps WPP bytes / AP credentials.
set -u
PATH=${AA_PROBE_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}
OUT=${1:-${USB_DIR:-/media/usb}/aa_wireless.txt}
AA=${AA_PROBE_ROOT:-/rw_data/aa}
WIFI=${WIFI_PROBE_ROOT:-/rw_data/wifi}
UIPC=${AA_PROBE_UIPC_DIR:-/run/iap2bt}

say() { printf '%s\n' "$*" >> "$OUT"; }
sec() { printf '\n== %s ==\n' "$*" >> "$OUT"; }
san() {
    sed -e 's/\(ssid\|key\|psk\|passphrase\|bssid\)=\([^[:space:]]*\)/\1=<redacted>/Ig' \
        -e 's/\([[:xdigit:]][[:xdigit:]]:\)\{5\}[[:xdigit:]][[:xdigit:]]/<mac-redacted>/Ig' \
        -e 's/\([0-9]\{1,3\}\.\)\{3\}[0-9]\{1,3\}/<ip-redacted>/g'
}
tailf() { [ -f "$1" ] && tail -n "${2:-15}" "$1" 2>/dev/null | san >> "$OUT"; }
json_number() {
    [ -s "$WIFI/status.json" ] || return 1
    sed -n "s/.*\"$1\":[[:space:]]*\\([0-9][0-9]*\\).*/\\1/p" "$WIFI/status.json" 2>/dev/null | head -n 1
}

: > "$OUT" 2>/dev/null || exit 1
say "SCOURGE_AA_WIRELESS_PROBE $(date -u 2>/dev/null)"
say "uptime=$(cut -d' ' -f1 /proc/uptime 2>/dev/null)"

sec "markers"
for f in "$AA/ARMED" "$AA/AASDK_COMPAT" "$AA/popup.state" "$WIFI/regd.state"; do
    [ -f "$f" ] && say "$(basename "$f")=present"
done

sec "vendor Bluetooth / shim"
if command -v pidof >/dev/null 2>&1 && pidof vbtd >/dev/null 2>&1; then
    say "vbtd=running"
else
    say "vbtd=not-found"
fi
if [ -f "$AA/bt/libaa_bootstrap.so" ]; then
    say "shim_bytes=$(wc -c < "$AA/bt/libaa_bootstrap.so" 2>/dev/null)"
else
    say "shim=absent"
fi
if [ -f "$AA/aa_stats.txt" ]; then
    cat "$AA/aa_stats.txt" 2>/dev/null | san >> "$OUT"
else
    say "aa_stats=absent"
fi

sec "vendor SPP/UIPC tap metadata (no payload bytes)"
for name in rx tx; do
    path="$UIPC/$name"
    if [ -p "$path" ]; then
        say "$name=fifo-present"
    elif [ -f "$path" ]; then
        say "$name=file-present bytes=$(wc -c < "$path" 2>/dev/null)"
    else
        say "$name=absent"
    fi
done

sec "AP association"
if [ -s "$WIFI/status.json" ]; then
    say "wifi_status_json=present"
    ap_clients=$(json_number ap_clients 2>/dev/null || true)
    ap_leases=$(json_number ap_dhcp_leases 2>/dev/null || true)
    configured_channel=$(json_number carplay_channel 2>/dev/null || true)
    if grep -q '"ap_clients_known":true' "$WIFI/status.json" 2>/dev/null; then clients_known=yes; else clients_known=no; fi
    if grep -q '"ap_dhcp_running":true' "$WIFI/status.json" 2>/dev/null; then dhcp_running=yes; else dhcp_running=no; fi
    say "ap_clients=${ap_clients:-unknown} known=$clients_known configured_channel=${configured_channel:-unknown}"
    say "ap_dhcp_leases=${ap_leases:-unknown} running=$dhcp_running"
else
    say "wifi_status_json=absent"
    if command -v wl >/dev/null 2>&1; then
        assoc_count=$(wl -i wlan0 assoclist 2>/dev/null | awk 'index($0, ":") > 0 {n++} END {print n+0}')
        say "ap_clients=${assoc_count:-0} known=vendor-cli"
    else
        say "ap_clients=unknown"
    fi
fi
if command -v iw >/dev/null 2>&1; then
    wlan_type=$(iw dev wlan0 info 2>/dev/null | awk '/type / {print $2; exit}')
    wlan_channel=$(iw dev wlan0 info 2>/dev/null | awk '/channel / {print $2; exit}')
    say "wlan_type=${wlan_type:-unknown} reported_channel=${wlan_channel:-unknown}"
else
    say "wlan_type=unknown reported_channel=unknown (iw unavailable)"
fi
if [ -s "$WIFI/dhcp.leases" ] || [ -s "$WIFI/ap-udhcpd.leases" ] || [ -s /tmp/ap-udhcpd.leases ]; then say "dhcp_lease_file=present"; else say "dhcp_lease_file=absent"; fi

sec "AA endpoint (credentials redacted)"
if [ -f "$WIFI/aa_endpoint.conf" ]; then
    endpoint_port=$(sed -n 's/^port=//p' "$WIFI/aa_endpoint.conf" 2>/dev/null | head -n 1)
    say "aa_endpoint=present port=${endpoint_port:-unknown} ssid=<redacted> key=<redacted> bssid=<redacted>"
else
    say "aa_endpoint=absent"
fi

sec "TCP/TLS 5288 gate"
if command -v netstat >/dev/null 2>&1; then
    if netstat -ltn 2>/dev/null | grep -q ':5288'; then listening=yes; else listening=no; fi
    established=$(netstat -tn 2>/dev/null | grep -c ':5288' 2>/dev/null || true)
    say "listener_5288=$listening established_5288=${established:-0}"
else
    say "listener_5288=unknown (netstat unavailable)"
fi
if [ -x "$AA/bin/aa_sessiond" ]; then say "aa_sessiond=installed"; else say "aa_sessiond=absent"; fi

sec "AA bootstrap log (last 25; sanitized)"
tailf "$AA/aa_bootstrap.log" 25 || say "aa_bootstrap.log=absent"
sec "session daemon log (last 8; sanitized)"
tailf "$AA/sessiond.log" 8 || say "sessiond.log=absent"
sec "WiFi daemon / AP logs (last 15; sanitized)"
tailf "$WIFI/daemon.log" 15 || say "daemon.log=absent"
tailf "$WIFI/ap.log" 15 || true

say ""
say "Interpretation: AP/WPP success is not a TCP/TLS 5288 session or rendered-video proof."
say "No ListenSPP call, service restart, radio change, raw WPP payload, AP key, SSID or BSSID is emitted."
exit 0
