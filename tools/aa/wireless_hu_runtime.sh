#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# WIP, reversible in-session Wireless AA test runtime. Does not write /app.
set -eu
if [ "$#" -lt 1 ]; then echo "usage: $0 status | install --apply-experimental | enable-autostart | disable-autostart | restore | boot" >&2; exit 2; fi
MODE=$1
shift
BUNDLE_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
STATE_DIR=/rw_data/aa/wireless-aa-state
WPP_EVENT_LOG=$STATE_DIR/wpp.log
RELAY_EVENT_LOG=$STATE_DIR/tcp-relay.log
STATE_FILE=$STATE_DIR/install.state
STATE_TMP=$STATE_DIR/install.state.new
GATE=/rw_data/aa/aa_autostart_enable
SINK_OVERRIDE=/rw_data/aa/aa_sink_surface_id
RUN_GATE=/run/aa_autostart_enable
RADIO_GUARD=/run/scourge-aa-radio-guard
LIB=/app/lib/liblinux-head-unit.so
STOCK_LIB_SHA=11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267
STOCK_VBTD_SHA=55e21d077082e97f56fb113a1d3b216c0f2e63aa02fc4cd754a6593bc6cec9e0
STOCK_APP_SHA=8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3
CANDIDATE_LIB=liblinux-head-unit.candidate.so
CANDIDATE_VBTD=vbtd-51.spp-tap.candidate
SPP_BIN=$BUNDLE_DIR/aa_vbtd_spp_daemon.target
RELAY_BIN=$BUNDLE_DIR/aa_native_relay.target
KEEPALIVE_BIN=$BUNDLE_DIR/wireless_aa_keepalive.sh
ORIG_LINK=
BACKUP_DIR=
TEST_DIR=
GATE_CREATED=1
PROJECTION_TOUCHED=0
LIB_MOUNTED=0
VBTD_CHANGED=0
ROLLBACK_ARMED=0
FW_CHAIN=SCOURGE_AA_WIP
FW_MANAGED=0
AUTOSTART_ENABLED=0
ROOT_REMOUNTED=0
KEEP_AUTOSTART_UNIT=0
AUTOSTART_UNIT=/etc/systemd/system/scourge-aa-autostart.service
AUTOSTART_LINK=/etc/systemd/system/multi-user.target.wants/scourge-aa-autostart.service

fail() { printf 'wireless-aa: %s
' "$*" >&2; return 1; }
log() { printf '%s
' "$*"; }
sha_of() {
    sum_line=$(sha256sum "$1") || return 1
    sum_value=${sum_line%% *}
    [ "${#sum_value}" -eq 64 ] || return 1
    case "$sum_value" in *[!0-9a-f]*) return 1;; esac
    printf '%s\n' "$sum_value"
}
root_options() {
    root_opts=
    while read -r dev mnt fs opts rest; do [ "$mnt" = / ] && root_opts=$opts; done < /proc/mounts
    printf '%s
' "$root_opts"
}
mount_present() {
    target=$1
    while read -r dev mnt fs opts rest; do [ "$mnt" = "$target" ] && return 0; done < /proc/mounts
    return 1
}
root_is_ro() { case "$(root_options)" in ro,*|ro) return 0;; *) return 1;; esac; }
# The unit symlink lives in /etc on the read-only root, so it is written inside a
# short rw window and the root is put back read-only immediately afterwards.
root_rw_begin() {
    ROOT_REMOUNTED=0
    root_is_ro || return 0
    mount -o remount,rw / >/dev/null 2>&1 || { fail "cannot remount / rw for the autostart unit"; return 1; }
    ROOT_REMOUNTED=1
    root_is_ro && { fail "root is still read-only after remount"; return 1; }
    return 0
}
root_rw_end() {
    [ "$ROOT_REMOUNTED" = 1 ] || return 0
    sync
    mount -o remount,ro / >/dev/null 2>&1 || { ROOT_REMOUNTED=0; fail "cannot remount / read-only again"; return 1; }
    ROOT_REMOUNTED=0
    root_is_ro || { fail "root is not read-only after the remount back"; return 1; }
    return 0
}
tcp_listener() {
    port_hex=$1
    for table in /proc/net/tcp /proc/net/tcp6; do
        [ -r "$table" ] || continue
        while read -r slot local remote state rest; do
            if [ "$state" = 0A ]; then case "$local" in *:"$port_hex") return 0;; esac; fi
        done < "$table"
    done
    return 1
}
report_wpp_status() {
    status=/tmp/scourge-aa-wpp-status
    [ -r "$status" ] || { echo wpp_debug=unavailable; return; }
    while IFS='=' read -r key value; do
        case "$key" in
            version|fifo_rx_bytes|fifo_errors|last_records_read|records_received|last_event|last_arg|last_channel|last_payload_len|last_result|last_result_name|wpp_packets_received|last_wpp_rx_id|tx_frames_sent|last_wpp_tx_id|session_open|rfcomm_channel|wpp_v41|wpp_state)
                printf 'wpp_%s=%s\n' "$key" "$value";;
        esac
    done < "$status"
}
verify_bundle() {
    [ -r "$BUNDLE_DIR/bundle.json" ] && [ -r "$BUNDLE_DIR/SHA256SUMS" ] || fail "bundle files are missing"
    (cd "$BUNDLE_DIR" && sha256sum -c SHA256SUMS >/dev/null) || fail "bundle SHA-256 verification failed"
    wip=0
    while IFS= read -r line; do case "$line" in *WIP_NOT_CAR_VALIDATED*) wip=1;; esac; done < "$BUNDLE_DIR/bundle.json"
    [ "$wip" = 1 ] || fail "bundle is not marked WIP_NOT_CAR_VALIDATED"
    for file in "$BUNDLE_DIR/$CANDIDATE_LIB" "$BUNDLE_DIR/$CANDIDATE_VBTD" "$SPP_BIN" "$RELAY_BIN"; do
        [ -f "$file" ] && [ ! -L "$file" ] || fail "bundle artifact is missing or not a regular file"
    done
}
aa_iptables() {
    if command -v iptables >/dev/null 2>&1; then iptables "$@"
    elif [ -x /usr/sbin/iptables ]; then /usr/sbin/iptables "$@"
    elif [ -x /sbin/iptables ]; then /sbin/iptables "$@"
    elif [ -x /usr/sbin/xtables-multi ]; then /usr/sbin/xtables-multi iptables "$@"
    else return 127; fi
}
aa_firewall_policy_ok() {
    fw_mode=
    if [ -r /rw_data/firewall/firewall_mode ]; then
        IFS= read -r fw_mode < /rw_data/firewall/firewall_mode || true
    fi
    [ "$fw_mode" != 1 ] || fail "offline firewall mode is active; refusing to override it"
}
aa_firewall_active() {
    aa_iptables -C INPUT -p tcp --dport 5277 -j "$FW_CHAIN" &&
        aa_iptables -C "$FW_CHAIN" -i lo -j ACCEPT &&
        aa_iptables -C "$FW_CHAIN" -i wlan0 -j ACCEPT
}
aa_firewall_open() {
    aa_firewall_policy_ok || return 1
    aa_iptables -N "$FW_CHAIN" &&
        aa_iptables -A "$FW_CHAIN" -i lo -j ACCEPT &&
        aa_iptables -A "$FW_CHAIN" -i wlan0 -j ACCEPT &&
        aa_iptables -I INPUT 1 -p tcp --dport 5277 -j "$FW_CHAIN" &&
        aa_firewall_active
}
aa_firewall_close() {
    # Inspect the table first so an unavailable firewall isn't mistaken for a
    # clean reboot where the nonpersistent rules are already gone.
    aa_iptables -S INPUT >/dev/null || return 1
    if ! aa_iptables -S "$FW_CHAIN" >/dev/null 2>&1; then return 0; fi
    if aa_iptables -C INPUT -p tcp --dport 5277 -j "$FW_CHAIN" 2>/dev/null; then
        aa_iptables -D INPUT -p tcp --dport 5277 -j "$FW_CHAIN" || return 1
    fi
    for iface in lo wlan0; do
        if aa_iptables -C "$FW_CHAIN" -i "$iface" -j ACCEPT 2>/dev/null; then
            aa_iptables -D "$FW_CHAIN" -i "$iface" -j ACCEPT || return 1
        fi
    done
    aa_iptables -X "$FW_CHAIN"
}
service_active() { systemctl is-active "$1" >/dev/null 2>&1; }
read_bus() {
    BUS=
    if [ -r /tmp/session_appmgr.env ]; then
        while IFS='=' read -r key value; do case "$key" in DBUS_SESSION_BUS_ADDRESS) BUS=$value;; esac; done < /tmp/session_appmgr.env
    fi
    [ -n "$BUS" ] || fail "session D-Bus address is unavailable"
}
stop_test_units() {
    systemctl stop scourge-aa-wireless-keepalive-test.service 2>/dev/null || true
    rm -f /run/scourge-aa-keepalive-ready
    systemctl stop scourge-aa-native-relay-test.service 2>/dev/null || true
    systemctl stop scourge-aa-vbtd-spp-test.service 2>/dev/null || true
}
stop_spp_listener() {
    if [ -n "$BUS" ]; then
        DBUS_SESSION_BUS_ADDRESS="$BUS" dbus-send --session --reply-timeout=1500 --dest=org.bluez.Adapter.Adapter.v2_0_lge1 /lge1 org.bluez.Adapter.Adapter.v2_0.StopListenSPP string:4DE17A00-52CB-11E6-BDF4-0800200C9A66 string:"Android Auto" >/dev/null 2>&1 || true
    fi
}
remove_fifo_dir() {
    rm -f /run/iap2bt/rx /run/iap2bt/tx /run/iap2bt/txlock
    rm -f /tmp/scourge-aa-wpp-status /tmp/scourge-aa-wpp-status.tmp
    rmdir /run/iap2bt 2>/dev/null || true
}
current_boot_id() {
    IFS= read -r current_boot < /proc/sys/kernel/random/boot_id || return 1
    [ -n "$current_boot" ] || return 1
    printf '%s\n' "$current_boot"
}
report_install_state() {
    if [ ! -f "$STATE_FILE" ] || [ -L "$STATE_FILE" ]; then
        echo install_state=absent
        return
    fi
    echo install_state=present
    if grep -qx 'autostart_enabled=1' "$STATE_FILE"; then echo autostart=enabled; else echo autostart=disabled; fi
    saved_boot=$(awk -F= '$1 == "boot_id" {print $2; exit}' "$STATE_FILE") || return 1
    live_boot=$(current_boot_id) || return 1
    if [ -z "$saved_boot" ]; then echo install_boot=unknown
    elif [ "$saved_boot" = "$live_boot" ]; then echo install_boot=current
    else echo install_boot=stale_after_reboot; fi
}
write_state() {
    status_value=$1
    state_boot_id=$(current_boot_id) || return 1
    {
        printf 'state_version=1\n'; printf 'boot_id=%s\n' "$state_boot_id"; printf 'backup_dir=%s\n' "$BACKUP_DIR"; printf 'test_dir=%s\n' "$TEST_DIR";
        printf 'original_vbtd_link=%s\n' "$ORIG_LINK"; printf 'gate_created=1\n'; printf 'status=%s\n' "$status_value"; printf 'firewall_managed=%s\n' "$FW_MANAGED"; printf 'projection_touched=%s\n' "$PROJECTION_TOUCHED"; printf 'autostart_enabled=%s\n' "$AUTOSTART_ENABLED";
    } > "$STATE_TMP"
    chmod 600 "$STATE_TMP"
    mv -f "$STATE_TMP" "$STATE_FILE"
}
read_state() {
    [ -f "$STATE_FILE" ] && [ ! -L "$STATE_FILE" ] || fail "no regular Wireless AA install state; nothing to restore"
    state_version=
    while IFS='=' read -r key value; do
        case "$key" in state_version) state_version=$value;; original_vbtd_link) ORIG_LINK=$value;; backup_dir) BACKUP_DIR=$value;; test_dir) TEST_DIR=$value;; gate_created) GATE_CREATED=$value;; firewall_managed) FW_MANAGED=$value;; projection_touched) PROJECTION_TOUCHED=$value;; autostart_enabled) AUTOSTART_ENABLED=$value;; esac
    done < "$STATE_FILE"
    [ "$state_version" = 1 ] || fail "unsupported recovery-state version"
    [ "$ORIG_LINK" = /app/bin/vbtd-51 ] || fail "saved VBTD recovery target is not the stock link"
    case "$BACKUP_DIR" in "$STATE_DIR"/backup-*) ;; *) fail "saved stock backup path is outside the expected state directory";; esac
    case "$TEST_DIR" in "$STATE_DIR"/endpoint-*) ;; *) fail "saved endpoint path is outside the expected state directory";; esac
    [ -d "$BACKUP_DIR" ] || fail "saved stock backup directory is missing"
    [ "$(sha_of "$BACKUP_DIR/liblinux-head-unit.so.stock")" = "$STOCK_LIB_SHA" ] || fail "saved stock DSO backup hash mismatch"
}
read_state_field() {
    # busybox awk crashed on "-v key=...", so the field is read with grep and cut.
    [ -f "$STATE_FILE" ] && [ ! -L "$STATE_FILE" ] || return 1
    grep -m 1 "^$1=" "$STATE_FILE" | cut -d= -f2-
}
# A state file whose boot_id is not the running boot is what a crash, a power cut
# or a plain power-off leaves behind. It is stale, not a reason to refuse boot.
state_is_stale() {
    saved_boot_id=$(read_state_field boot_id) || return 1
    live_boot_id=$(current_boot_id) || return 1
    [ -n "$saved_boot_id" ] && [ "$saved_boot_id" != "$live_boot_id" ]
}
projection_request() {
    [ -n "$BUS" ] || return 1
    DBUS_SESSION_BUS_ADDRESS="$BUS" dbus-send --session --print-reply --reply-timeout=2000 \
        --dest=com.lge.avn.applauncher /Request "$@" >/dev/null
}
projection_stop() {
    stopped_projection_pid=$(pidof AppProjection 2>/dev/null || true)
    case "$stopped_projection_pid" in '') return 0;; *[!0-9]*) return 1;; esac
    projection_request com.lge.avn.applauncher.request.terminate int32:110 || return 1
    projection_wait=0
    while [ -d "/proc/$stopped_projection_pid" ] && [ "$projection_wait" -lt 12 ]; do
        sleep 1
        projection_wait=$((projection_wait+1))
    done
    [ ! -d "/proc/$stopped_projection_pid" ]
}
freeze_new_projection() {
    # The candidate hook's trial needs >= 5 s since DSO init to take its
    # direct warm-up path; callbacks that fire earlier take the deferred
    # path against the not-yet-started engine and can leave the AA
    # interface unstarted for the whole process. Hold a just-started
    # candidate process briefly so the first trial callback lands past
    # the delay. Stock starts (no bind mount) are never frozen.
    mount_present "$LIB" || return 0
    kill -STOP "$1" 2>/dev/null || return 1
    sleep 6
    kill -CONT "$1" 2>/dev/null || return 1
}
projection_start() {
    if ! pidof AppProjection >/dev/null 2>&1; then
        projection_request com.lge.avn.applauncher.request.launch int32:110 string:AppProjection string:/app/bin/AppProjection || return 1
    fi
    projection_wait=0
    while [ "$projection_wait" -lt 12 ]; do
        projection_pid=$(pidof AppProjection 2>/dev/null || true)
        case "$projection_pid" in
            '') ;;
            *[!0-9]*) return 1;;
            *) if [ "$projection_pid" != "${stopped_projection_pid:-}" ]; then
                   freeze_new_projection "$projection_pid" || return 1
                   return 0
               fi;;
        esac
        sleep 1
        projection_wait=$((projection_wait+1))
    done
    return 1
}
wired_aa_present() {
    for usb in /sys/bus/usb/devices/*; do
        [ -r "$usb/idVendor" ] && [ -r "$usb/idProduct" ] || continue
        IFS= read -r usb_vendor < "$usb/idVendor" || continue
        [ "$usb_vendor" = 18d1 ] || continue
        IFS= read -r usb_product < "$usb/idProduct" || continue
        case "$usb_product" in 2d00|2d01|2d04|2d05) return 0;; esac
    done
    return 1
}
projection_peers() {
    for peer in AppLauncher AppCamera AppEarlyCamera AppHomeScreen weston vbtd; do
        peer_pid=$(pidof "$peer" 2>/dev/null) || return 1
        [ -n "$peer_pid" ] || return 1
        printf '%s=%s\n' "$peer" "$peer_pid"
    done
}
unmount_candidate() {
    # The launcher can report stopped slightly before its children release
    # the mount. Retry normal unmount only; never force or detach it lazily.
    attempt=1
    while [ "$attempt" -le 5 ]; do
        if ! mount_present "$LIB" || umount "$LIB"; then return 0; fi
        if [ "$attempt" -lt 5 ]; then sleep 1; fi
        attempt=$((attempt + 1))
    done
    return 1
}
restore_runtime() {
    stop_test_units
    for unit in scourge-aa-wireless-keepalive-test.service scourge-aa-native-relay-test.service scourge-aa-vbtd-spp-test.service; do
        if service_active "$unit"; then fail "could not stop $unit; recovery state retained"; return 1; fi
    done
    fw_cleanup_failed=0
    if [ "$FW_MANAGED" = 1 ]; then aa_firewall_close || fw_cleanup_failed=1; fi
    read_bus 2>/dev/null || BUS=
    stop_spp_listener
    if mount_present "$LIB"; then
        PROJECTION_TOUCHED=1
        projection_stop || { fail "cannot stop only AppProjection; recovery state retained"; return 1; }
        unmount_candidate || { fail "candidate library bind mount is busy; recovery state retained"; return 1; }
    fi
    if [ -n "$ORIG_LINK" ]; then
        systemctl stop vbtd.service 2>/dev/null || true
        if service_active vbtd.service; then fail "could not stop VBTD"; return 1; fi
        rm -f /tmp/vbtd /tmp/vbtd.new || return 1
        ln -s "$ORIG_LINK" /tmp/vbtd || return 1
        systemctl reset-failed vbtd.service 2>/dev/null || true
        systemctl start vbtd.service || { fail "cannot start stock VBTD"; return 1; }
        n=0
        pid=
        while [ "$n" -lt 12 ]; do pid=$(pidof vbtd 2>/dev/null || true); [ -n "$pid" ] && break; sleep 1; n=$((n+1)); done
        [ -n "$pid" ] || { fail "stock VBTD did not start"; return 1; }
        [ "$(sha_of "/proc/$pid/exe")" = "$STOCK_VBTD_SHA" ] || { fail "running VBTD is not stock"; return 1; }
    fi
    if [ "$GATE_CREATED" = 1 ]; then
        if [ -L "$GATE" ] && [ "$(readlink "$GATE")" = "$RUN_GATE" ]; then rm -f "$GATE"; fi
        rm -f "$RUN_GATE"
    fi
    remove_fifo_dir
    if [ -n "$TEST_DIR" ] && [ -d "$TEST_DIR" ]; then rm -f "$TEST_DIR/endpoint.conf"; rmdir "$TEST_DIR" 2>/dev/null || true; fi
    [ "$(sha_of "$LIB")" = "$STOCK_LIB_SHA" ] || { fail "stock DSO is not visible after unmount"; return 1; }
    if [ "$PROJECTION_TOUCHED" = 1 ]; then
        projection_start || { fail "cannot start only stock AppProjection; recovery state retained"; return 1; }
    fi
    [ "$fw_cleanup_failed" = 0 ] || { fail "AA firewall cleanup incomplete; recovery state retained"; return 1; }
    if [ "$AUTOSTART_ENABLED" = 1 ]; then remove_autostart_unit || { fail "could not remove Wireless AA autostart"; return 1; }; fi
    rm -f "$RADIO_GUARD" || return 1
    rm -f "$STATE_FILE" "$STATE_TMP" || return 1
    log "Wireless AA test state removed; stock VBTD and DSO restored. Backup retained at $BACKUP_DIR."
}
rollback_on_exit() {
    rc=$?
    trap - EXIT HUP INT TERM
    if [ "$rc" -ne 0 ] && [ "$ROLLBACK_ARMED" = 1 ]; then
        printf 'wireless-aa: install failed; attempting automatic recovery
' >&2
        restore_runtime || printf 'wireless-aa: automatic recovery incomplete; run restore mode
' >&2
    fi
    exit "$rc"
}
APPHOOK_LOG=/tmp/aa_apphook.log
apphook_start_offset() {
    apphook_offset=0
    if [ -f "$APPHOOK_LOG" ] && [ ! -L "$APPHOOK_LOG" ]; then
        apphook_offset=$(wc -c < "$APPHOOK_LOG") || return 1
        apphook_offset=$((apphook_offset + 0))
    elif [ -e "$APPHOOK_LOG" ] || [ -L "$APPHOOK_LOG" ]; then
        return 1
    fi
}
report_apphook_trial() {
    if [ ! -f "$APPHOOK_LOG" ] || [ -L "$APPHOOK_LOG" ]; then echo apphook_trial=unavailable; return; fi
    apphook_size=$(wc -c < "$APPHOOK_LOG") || return 1
    if [ "$apphook_size" -lt "$apphook_offset" ]; then echo apphook_trial=log_changed; return; fi
    if [ "$apphook_size" -eq "$apphook_offset" ]; then echo apphook_trial=no_new_records; return; fi
    # The format is single-byte markers plus 64-byte H records. Only count
    # known phases and flags; never print pointers, raw records or process data.
    dd if="$APPHOOK_LOG" bs=1 skip="$apphook_offset" count=16384 2>/dev/null | od -An -v -tu1 | awk '
    function bit(x,n) {return int(x/n)%2}
    {
      for(i=1;i<=NF;i++) {
        b=$i+0;
        if(left) {
          if(left==62) flags=b;
          if(--left==0) {
            calls++; main_calls+=bit(flags,1); eligible+=bit(flags,2);
            enabled_calls+=bit(flags,128); start_calls+=bit(flags,8); iface_returned+=bit(flags,16);
          }
        } else if(b==72) {left=63}
        else if(b==73) {init++} else if(b==69) {enabled++} else if(b==80) {patched++}
        else if(b==77) {protect_error++} else if(b==88) {guard_error++} else if(b==82) {rx_error++}
        else if(b!=83) {unknown=1; exit}
      }
    }
    END {
      printf "apphook_trial_init=%d enabled=%d patched=%d protect_error=%d guard_error=%d rx_error=%d\n",init,enabled,patched,protect_error,guard_error,rx_error;
      printf "apphook_trial_calls=%d main_thread=%d past_delay=%d gate_seen=%d start_calls=%d interface_returned=%d incomplete=%d unknown=%d\n",calls,main_calls,eligible,enabled_calls,start_calls,iface_returned,left!=0,unknown!=0;
    }'
    if [ "$((apphook_size - apphook_offset))" -gt 16384 ]; then echo apphook_trial_truncated=yes; fi
}
unit_state() {
    current_state=$(systemctl is-active "$1" 2>/dev/null) || true
    printf '%s\n' "${current_state:-unknown}"
}
report_status() {
    printf 'root_mount=%s
' "$(root_options)"
    if [ "$(sha_of "$LIB" 2>/dev/null || true)" = "$STOCK_LIB_SHA" ]; then echo stock_dso_visible=yes; else echo stock_dso_visible=no; fi
    printf 'ApplicationLauncher=%s
' "$(unit_state ApplicationLauncher.service)"
    printf 'vbtd=%s
' "$(unit_state vbtd.service)"
    printf 'spp_test=%s
' "$(unit_state scourge-aa-vbtd-spp-test.service)"
    printf 'relay_test=%s
' "$(unit_state scourge-aa-native-relay-test.service)"
    printf 'keepalive_test=%s
' "$(unit_state scourge-aa-wireless-keepalive-test.service)"
    if tcp_listener 149D; then echo listener_5277=yes; else echo listener_5277=no; fi
    if tcp_listener 149E; then echo listener_5278=yes; else echo listener_5278=no; fi
    if aa_firewall_active >/dev/null 2>&1; then echo aa_firewall_5277=yes; else echo aa_firewall_5277=no; fi
    report_wpp_status
    report_install_state
}
prepare_endpoint() {
    endpoint=/rw_data/wifi/aa_endpoint.conf
    config=/rw_data/wifi/config.conf
    [ -r "$endpoint" ] && [ -r "$config" ] || fail "Wi-Fi AA endpoint/config is unavailable"
    ap_info=$(iw dev wlan0 info 2>/dev/null || true)
    case "$ap_info" in *"type AP"*) ;; *) fail "wlan0 is not confirmed as an AP";; esac
    channel=
    band=
    while IFS='=' read -r key value; do case "$key" in carplay_channel|cp_channel) channel=$value;; carplay_band|cp_band) band=$value;; esac; done < "$config"
    case "$channel" in ''|*[!0-9]*) fail "numeric Wi-Fi channel missing from config";; esac
    if [ "$channel" -ge 1 ] && [ "$channel" -le 13 ]; then freq=$((2407 + channel * 5));
    elif [ "$channel" -eq 14 ]; then freq=2484;
    elif [ "$channel" -ge 32 ] && [ "$channel" -le 177 ]; then freq=$((5000 + channel * 5));
    else fail "unsupported AP channel; refusing to guess frequency"; fi
    wl_out=$(wl -i wlan0 channel 2>/dev/null) || fail "vendor radio channel readback failed"
    actual_channel=
    set -- $wl_out
    while [ "$#" -ge 4 ]; do if [ "$1" = current ] && [ "$2" = mac ] && [ "$3" = channel ]; then actual_channel=$4; break; fi; shift; done
    [ "$actual_channel" = "$channel" ] || fail "config channel differs from the active radio channel"
    ssid= key= bssid= address= port= existing_channel=
    seen_ssid=0 seen_key=0 seen_bssid=0 seen_address=0 seen_port=0 seen_channel=0
    while IFS='=' read -r key_name value; do
        case "$key_name" in
            ssid) ssid=$value; seen_ssid=$((seen_ssid+1));;
            key) key=$value; seen_key=$((seen_key+1));;
            bssid) bssid=$value; seen_bssid=$((seen_bssid+1));;
            address) address=$value; seen_address=$((seen_address+1));;
            port) port=$value; seen_port=$((seen_port+1));;
            channel_mhz) existing_channel=$value; seen_channel=$((seen_channel+1));;
        esac
    done < "$endpoint"
    [ "$seen_ssid" -eq 1 ] && [ -n "$ssid" ] || fail "AA endpoint SSID missing or duplicated"
    [ "$seen_key" -eq 1 ] && [ -n "$key" ] || fail "AA endpoint key missing or duplicated"
    key_len=$(printf '%s' "$key" | wc -c)
    [ "$key_len" -ge 8 ] && [ "$key_len" -le 63 ] || fail "AA endpoint key length is invalid"
    [ "$seen_bssid" -eq 1 ] && [ "$seen_address" -eq 1 ] && [ "$seen_port" -eq 1 ] || fail "AA endpoint fields missing or duplicated"
    [ "$seen_channel" -le 1 ] || fail "AA endpoint has duplicate channel_mhz fields"
    if [ "$seen_channel" -eq 1 ] && [ "$existing_channel" != "$freq" ]; then fail "endpoint channel_mhz disagrees with live channel"; fi
    mkdir -m 700 "$TEST_DIR"
    cp "$endpoint" "$TEST_DIR/endpoint.conf"
    if [ "$seen_channel" -eq 0 ]; then printf '
channel_mhz=%s
' "$freq" >> "$TEST_DIR/endpoint.conf"; fi
    chmod 600 "$TEST_DIR/endpoint.conf"
    log "endpoint_ready=1 channel_mhz=$freq band=$band"
}
spp_ready_for_candidate() {
    ready_pid=$(pidof vbtd 2>/dev/null || true)
    case "$ready_pid" in ''|*[!0-9]*) return 1;; esac
    [ -r /run/scourge-aa-keepalive-ready ] &&
        IFS= read -r registered_pid < /run/scourge-aa-keepalive-ready &&
        [ "$ready_pid" = "$registered_pid" ] &&
        service_active scourge-aa-vbtd-spp-test.service || return 1
    running_sha=$(sha_of "/proc/$ready_pid/exe") || return 1
    candidate_sha=$(sha_of "$BUNDLE_DIR/$CANDIDATE_VBTD") || return 1
    [ -n "$candidate_sha" ] && [ "$running_sha" = "$candidate_sha" ] &&
        [ "$(pidof vbtd 2>/dev/null || true)" = "$ready_pid" ]
}
wait_spp_ready() {
    ready_wait=0
    while [ "$ready_wait" -lt 25 ]; do
        spp_ready_for_candidate && return 0
        sleep 1
        ready_wait=$((ready_wait+1))
    done
    return 1
}
wait_projection_startup() {
    # The D-Bus launch reply only proves AppProjection was requested, not
    # that its library had time to arm the five-second startup guard.
    startup_wait=0
    while [ "$startup_wait" -lt 7 ]; do
        pidof AppProjection >/dev/null 2>&1 || return 1
        sleep 1
        startup_wait=$((startup_wait+1))
    done
    pidof AppProjection >/dev/null 2>&1
}
wait_projection_listener() {
    listener_wait=0
    while [ "$listener_wait" -lt 60 ]; do
        if tcp_listener 149E; then return 0; fi
        pidof AppProjection >/dev/null 2>&1 || return 1
        sleep 1
        listener_wait=$((listener_wait+1))
    done
    tcp_listener 149E
}
autostart_log() {
    printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || echo unknown-time)" "$*" >> "$STATE_DIR/autostart.log" 2>/dev/null || true
}
autostart_unit_path() {
    printf '%s\n' "$AUTOSTART_UNIT"
}
write_autostart_unit() {
    dest=$(autostart_unit_path)
    link=$AUTOSTART_LINK
    if [ -f "$dest" ] && [ ! -L "$dest" ] && [ -L "$link" ] && [ "$(readlink "$link")" = "$dest" ]; then
        systemctl is-enabled scourge-aa-autostart.service >/dev/null 2>&1 && return 0
    fi
    [ ! -e "$dest" ] && [ ! -L "$dest" ] || return 1
    [ ! -e "$link" ] && [ ! -L "$link" ] || return 1
    tmp=$dest.new
    root_rw_begin || return 1
    unit_rc=0
    {
        printf '[Unit]\n'
        printf 'Description=Scourge Wireless Android Auto (opt-in)\n'
        printf 'After=multi-user.target\n'
        printf 'Wants=ApplicationLauncher.service vbtd.service wifi-daemon.service\n'
        printf '\n[Service]\n'
        printf 'Type=oneshot\n'
        printf 'ExecStart=/bin/sh %s/wireless_hu_runtime.sh boot\n' "$BUNDLE_DIR"
        printf 'RemainAfterExit=yes\n'
        printf '\n[Install]\n'
        printf 'WantedBy=multi-user.target\n'
    } > "$tmp" || unit_rc=1
    if [ "$unit_rc" = 0 ]; then chmod 644 "$tmp" || unit_rc=1; fi
    if [ "$unit_rc" = 0 ]; then mv -f "$tmp" "$dest" || unit_rc=1; fi
    if [ "$unit_rc" = 0 ]; then mkdir -p "$(dirname "$link")" || unit_rc=1; fi
    if [ "$unit_rc" = 0 ]; then ln -s "$dest" "$link" || unit_rc=1; fi
    if [ "$unit_rc" = 0 ]; then systemctl daemon-reload || unit_rc=1; fi
    if [ "$unit_rc" != 0 ]; then rm -f "$tmp" "$dest" "$link"; fi
    root_rw_end || unit_rc=1
    [ "$unit_rc" = 0 ] || return 1
    # "systemctl enable" refuses this unit on the HU's systemd, so the wants
    # symlink is created by hand above and only the resulting state is checked.
    systemctl is-enabled scourge-aa-autostart.service >/dev/null 2>&1
}
remove_autostart_unit() {
    unit=$(autostart_unit_path)
    link=$AUTOSTART_LINK
    # The boot path runs inside this very unit; deleting and reloading it there
    # would reload systemd from inside its own ExecStart.
    if [ "$KEEP_AUTOSTART_UNIT" = 1 ]; then return 0; fi
    if [ ! -e "$unit" ] && [ ! -L "$unit" ] && [ ! -e "$link" ] && [ ! -L "$link" ]; then return 0; fi
    root_rw_begin || return 1
    unit_rc=0
    rm -f "$link" || unit_rc=1
    rm -f "$unit" || unit_rc=1
    rm -f "$unit.new" || unit_rc=1
    if [ "$unit_rc" = 0 ]; then systemctl daemon-reload || unit_rc=1; fi
    root_rw_end || unit_rc=1
    [ "$unit_rc" = 0 ]
}

wait_boot_services() {
    wait_limit=${1:-120}
    waited=0
    while :; do
        if service_active ApplicationLauncher.service && service_active vbtd.service; then return 0; fi
        [ "$waited" -lt "$wait_limit" ] || return 1
        sleep 2
        waited=$((waited + 2))
    done
}
wait_ap_ready() {
    wait_limit=${1:-120}
    waited=0
    while :; do
        ap_readback=$(iw dev wlan0 info 2>/dev/null || true)
        case "$ap_readback" in *"type AP"*) return 0;; esac
        [ "$waited" -lt "$wait_limit" ] || return 1
        sleep 2
        waited=$((waited + 2))
    done
}
start_boot_runtime() {
    autostart_log "boot_start bundle=$BUNDLE_DIR"
    AUTOSTART_ENABLED=0
    if [ -f "$STATE_FILE" ] && [ ! -L "$STATE_FILE" ] && ! state_is_stale; then
        autostart_log "boot_runtime_already_installed"
        return 0
    fi
    wait_boot_services 120 || { autostart_log "boot_services_timeout"; return 1; }
    wait_ap_ready 120 || { autostart_log "boot_ap_timeout"; return 1; }
    if install_runtime --apply-experimental --enable-autostart; then
        autostart_log "boot_active"
        return 0
    else
        boot_rc=$?
    fi
    autostart_log "boot_failed rc=$boot_rc"
    read_state 2>/dev/null || true
    if [ "$AUTOSTART_ENABLED" = 1 ]; then
        if restore_runtime; then
            autostart_log "boot_recovered_stock"
        else
            autostart_log "boot_recovery_failed"
        fi
    fi
    return 1
}
install_runtime() {
    [ "$#" -ge 1 ] && [ "$#" -le 2 ] && [ "$1" = --apply-experimental ] || fail "install requires --apply-experimental [--enable-autostart]"
    if [ "$#" -eq 2 ]; then
        [ "$2" = --enable-autostart ] || fail "unsupported install option: $2"
        AUTOSTART_ENABLED=1
    fi
    [ "$(id -u)" = 0 ] || fail "run as root on the HU"
    if [ -e "$STATE_FILE" ] || [ -L "$STATE_FILE" ]; then
        state_is_stale || fail "an install state already exists; run restore first"
        # Only a state file left by an earlier boot is cleaned here, so a power cut
        # before or during a trial still ends in a working stock unit next boot.
        autostart_log "stale_state_recovery saved_boot=$saved_boot_id"
        keep_autostart=$AUTOSTART_ENABLED
        read_state || fail "cannot read the stale install state"
        KEEP_AUTOSTART_UNIT=1
        restore_runtime
        stale_rc=$?
        KEEP_AUTOSTART_UNIT=0
        [ "$stale_rc" = 0 ] || fail "stale install state could not be cleaned; run restore by hand"
        AUTOSTART_ENABLED=$keep_autostart
    fi
    [ ! -e "$RADIO_GUARD" ] && [ ! -L "$RADIO_GUARD" ] || fail "AA radio guard already exists; inspect recovery state"
    case "$(root_options)" in ro,*|ro) ;; *) fail "root filesystem is not read-only; refusing install";; esac
    service_active ApplicationLauncher.service || fail "ApplicationLauncher is not active"
    if wired_aa_present; then fail "disconnect wired Android Auto before the WIP trial"; fi
    service_active vbtd.service || fail "VBTD is not active"
    command -v systemd-run >/dev/null 2>&1 || fail "systemd-run unavailable"
    command -v chsmack >/dev/null 2>&1 || fail "chsmack unavailable"
    command -v sha256sum >/dev/null 2>&1 || fail "sha256sum unavailable"
    aa_firewall_policy_ok
    aa_iptables -S INPUT >/dev/null || fail "cannot inspect IPv4 firewall"
    if aa_iptables -S "$FW_CHAIN" >/dev/null 2>&1; then fail "AA firewall chain already exists; refusing to reuse it"; fi
    verify_bundle
    [ "$(sha_of "$LIB")" = "$STOCK_LIB_SHA" ] || fail "stock DSO hash mismatch"
    [ "$(sha_of /app/bin/vbtd-51)" = "$STOCK_VBTD_SHA" ] || fail "stock VBTD hash mismatch"
    [ "$(sha_of /app/bin/AppProjection)" = "$STOCK_APP_SHA" ] || fail "AppProjection hash mismatch"
    [ ! -e "$SINK_OVERRIDE" ] && [ ! -L "$SINK_OVERRIDE" ] || fail "AA surface override exists; preserve and inspect it first"
    ORIG_LINK=$(readlink /tmp/vbtd 2>/dev/null || true)
    [ "$ORIG_LINK" = /app/bin/vbtd-51 ] || fail "unexpected /tmp/vbtd target; refusing to replace it"
    if [ -e "$GATE" ] || [ -L "$GATE" ]; then
        if [ -L "$GATE" ] && [ "$(readlink "$GATE")" = "$RUN_GATE" ]; then rm -f "$GATE"; else fail "AA autostart gate already exists; preserve and inspect it first"; fi
    fi
    [ ! -e "$RUN_GATE" ] || fail "runtime autostart marker already exists; inspect it first"
    if mount_present "$LIB"; then fail "library path is already a mount point"; fi
    if service_active scourge-aa-vbtd-spp-test.service; then fail "test SPP unit already active"; fi
    if service_active scourge-aa-native-relay-test.service; then fail "test relay unit already active"; fi
    read_bus
    BACKUP_DIR=$STATE_DIR/backup-$(date -u +%Y%m%dT%H%M%SZ)
    TEST_DIR=$STATE_DIR/endpoint-$(date -u +%Y%m%dT%H%M%SZ)
    mkdir -p "$STATE_DIR" "$BACKUP_DIR"
    chmod 700 "$STATE_DIR" "$BACKUP_DIR"
    cp -p "$LIB" "$BACKUP_DIR/liblinux-head-unit.so.stock"
    [ "$(sha_of "$BACKUP_DIR/liblinux-head-unit.so.stock")" = "$STOCK_LIB_SHA" ] || fail "stock DSO backup hash mismatch"
    FW_MANAGED=1
    write_state INSTALLING
    ROLLBACK_ARMED=1
    trap 'rollback_on_exit' EXIT
    trap 'exit 130' HUP INT TERM
    (umask 077; set -C; : > "$RADIO_GUARD") || fail "could not reserve Wi-Fi mode for the AA test"
    prepare_endpoint
    [ ! -e /run/iap2bt ] || fail "/run/iap2bt already exists; refusing to reuse FIFOs"
    mkdir -m 755 /run/iap2bt
    mkfifo /run/iap2bt/rx /run/iap2bt/tx
    chmod 666 /run/iap2bt/rx /run/iap2bt/tx
    systemd-run --unit=scourge-aa-vbtd-spp-test "$SPP_BIN" --endpoint "$TEST_DIR/endpoint.conf" --rx /run/iap2bt/rx --tx /run/iap2bt/tx --event-log "$WPP_EVENT_LOG"
    systemctl is-active scourge-aa-vbtd-spp-test.service >/dev/null || fail "SPP/WPP daemon did not start"
    systemd-run --unit=scourge-aa-native-relay-test "$RELAY_BIN" --event-log "$RELAY_EVENT_LOG"
    systemctl is-active scourge-aa-native-relay-test.service >/dev/null || fail "native relay did not start"
    cp "$BUNDLE_DIR/$CANDIDATE_VBTD" /tmp/vbtd.new
    chmod 755 /tmp/vbtd.new
    chsmack -e App::bluetooth /tmp/vbtd.new >/dev/null 2>&1 || fail "cannot set VBTD executable label"
    chsmack -a '_' /tmp/vbtd.new >/dev/null 2>&1 || fail "cannot set VBTD access label"
    mv -f /tmp/vbtd.new /tmp/vbtd
    VBTD_CHANGED=1
    rm -f /run/iap2bt/txlock
    systemctl restart vbtd.service || fail "patched VBTD restart failed"
    n=0
    pid=
    while [ "$n" -lt 12 ]; do pid=$(pidof vbtd 2>/dev/null || true); [ -n "$pid" ] && break; sleep 1; n=$((n+1)); done
    [ -n "$pid" ] || fail "patched VBTD did not start"
    [ "$(sha_of "/proc/$pid/exe")" = "$(sha_of "$BUNDLE_DIR/$CANDIDATE_VBTD")" ] || fail "running VBTD hash is not the candidate"
    rm -f /run/scourge-aa-keepalive-ready
    systemd-run --unit=scourge-aa-wireless-keepalive-test "$KEEPALIVE_BIN"
    wait_spp_ready || fail "SPP/ListenSPP did not register on the candidate VBTD"
    : > "$RUN_GATE"
    chmod 644 "$RUN_GATE"
    chsmack -a '_' "$RUN_GATE" >/dev/null 2>&1 || fail "cannot label runtime gate"
    ln -s "$RUN_GATE" "$GATE"
    peers_before=$(projection_peers) || fail "camera/display peers unavailable; refusing projection restart"
    PROJECTION_TOUCHED=1
    write_state INSTALLING
    if wired_aa_present; then fail "wired Android Auto connected during preparation"; fi
    projection_stop || fail "could not stop only AppProjection"
    if pidof AppProjection >/dev/null 2>&1; then fail "AppProjection respawned before candidate bind"; fi
    mount --bind "$BUNDLE_DIR/$CANDIDATE_LIB" "$LIB"
    LIB_MOUNTED=1
    [ "$(sha_of "$LIB")" = "$(sha_of "$BUNDLE_DIR/$CANDIDATE_LIB")" ] || fail "candidate DSO bind hash mismatch"
    apphook_start_offset || fail "cannot mark apphook log baseline"
    projection_start || fail "could not start only AppProjection"
    wait_projection_startup || fail "AppProjection exited during startup settle"
    peers_after=$(projection_peers) || fail "camera/display peers missing after AppProjection restart"
    [ "$peers_before" = "$peers_after" ] || fail "camera/display peers changed during AppProjection restart"
    log "projection_restart=targeted peer_pids=unchanged"
    log "projection_listener=waiting max_seconds=60; allow a normal Bluetooth reconnect without opening AA video"
    projection_listener_ready=0
    if wait_projection_listener; then projection_listener_ready=1; fi
    # Keep only the redacted summary on the HU, even if the SSH session drops.
    if report_apphook_trial > "$BACKUP_DIR/apphook-summary.txt"; then
        cat "$BACKUP_DIR/apphook-summary.txt" || true
    else
        log "apphook_trial=read_failed"
    fi
    tcp_listener 149D || fail "relay port 5277 did not listen"
    [ "$projection_listener_ready" = 1 ] && tcp_listener 149E ||
        fail "native AppProjection port 5278 did not listen; test rolled back"
    systemctl is-active scourge-aa-wireless-keepalive-test.service >/dev/null || fail "SPP/ListenSPP keepalive stopped unexpectedly"
    wait_spp_ready || fail "SPP/ListenSPP did not recover after AppProjection restart"
    aa_firewall_open || fail "could not open TCP 5277 for loopback and the Wi-Fi AP"
    if [ "$AUTOSTART_ENABLED" = 1 ]; then write_autostart_unit || fail "could not enable Wireless AA autostart"; fi
    write_state ACTIVE
    ROLLBACK_ARMED=0
    trap - EXIT HUP INT TERM
    log "Wireless AA WIP runtime active; 5277/5278 listeners, IPv4 5277 firewall rules, and SPP keepalive verified. No phone session or display is implied."
    log "restore with: sh $BUNDLE_DIR/wireless_hu_runtime.sh restore"
}
set_autostart() {
    want=$1
    case "$want" in 0|1) ;; *) fail "set_autostart takes 0 or 1";; esac
    [ "$(id -u)" = 0 ] || fail "run as root on the HU"
    read_state
    saved_status=$(read_state_field status) || fail "install state has no status field"
    [ "$saved_status" = ACTIVE ] || fail "install state is not ACTIVE; run restore first"
    if [ "$want" = 1 ]; then
        write_autostart_unit || fail "cannot write the autostart unit"
        AUTOSTART_ENABLED=1
    else
        remove_autostart_unit || fail "cannot remove the autostart unit"
        AUTOSTART_ENABLED=0
    fi
    write_state "$saved_status" || fail "cannot update the install state"
    if [ "$want" = 1 ]; then
        log "Wireless AA autostart enabled; the next boot installs the trial. disable-autostart or restore removes it."
    else
        log "Wireless AA autostart disabled; the running trial is untouched."
    fi
}
case "$MODE" in
    status) [ "$#" -eq 0 ] || fail "status takes no arguments"; report_status;;
    install) install_runtime "$@";;
    enable-autostart) [ "$#" -eq 0 ] || fail "enable-autostart takes no arguments"; set_autostart 1;;
    disable-autostart) [ "$#" -eq 0 ] || fail "disable-autostart takes no arguments"; set_autostart 0;;
    restore) [ "$#" -eq 0 ] || fail "restore takes no arguments"; read_state; restore_runtime;;
    boot) [ "$#" -eq 0 ] || fail "boot takes no arguments"; start_boot_runtime;;
    *) echo "usage: $0 status | install --apply-experimental [--enable-autostart] | enable-autostart | disable-autostart | restore | boot" >&2; exit 2;;
esac
