#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# WIP keepalive for this bundle's aa_vbtd_spp_daemon, not aa_spp_bridge.
set -eu

UUID=4DE17A00-52CB-11E6-BDF4-0800200C9A66
ADAPTER=org.bluez.Adapter.Adapter.v2_0_lge1
SPP_UNIT=scourge-aa-vbtd-spp-test.service
LOG=/rw_data/aa/wireless-aa-state/keepalive.log
READY=/run/scourge-aa-keepalive-ready
LAST_VBTD_PID=
LAST_LISTEN_PID=

log() {
    printf '%s event=%s
' "$(date -u 2>/dev/null)" "$1" >> "$LOG" 2>/dev/null || true
}
read_bus() {
    BUS=
    if [ -r /tmp/session_appmgr.env ]; then
        while IFS='=' read -r key value; do
            case "$key" in DBUS_SESSION_BUS_ADDRESS) BUS=$value;; esac
        done < /tmp/session_appmgr.env
    fi
}
call_dbus() {
    method=$1
    shift
    DBUS_SESSION_BUS_ADDRESS="$BUS" dbus-send --session --print-reply --reply-timeout=1500 --dest="$ADAPTER" /lge1 "$method" "$@" 2>/dev/null
}
restart_spp_reader() {
    rm -f /run/iap2bt/txlock
    if systemctl is-active "$SPP_UNIT" >/dev/null 2>&1; then
        systemctl restart "$SPP_UNIT"
    else
        systemctl reset-failed "$SPP_UNIT" 2>/dev/null || true
        systemctl start "$SPP_UNIT"
    fi
    systemctl is-active "$SPP_UNIT" >/dev/null 2>&1
}

mkdir -p /rw_data/aa/wireless-aa-state
rm -f "$READY" "$READY.new"
cleanup() { rm -f "$READY" "$READY.new"; log stop; }
trap cleanup EXIT
trap 'exit 0' HUP INT TERM
log start
while :; do
    VBTD_PID=$(pidof vbtd 2>/dev/null || true)
    if [ -z "$VBTD_PID" ]; then
        LAST_VBTD_PID=
        LAST_LISTEN_PID=
        rm -f "$READY"
        sleep 2
        continue
    fi
    restart_needed=0
    if [ "$VBTD_PID" != "$LAST_VBTD_PID" ] || ! systemctl is-active "$SPP_UNIT" >/dev/null 2>&1; then restart_needed=1; fi
    if [ "$restart_needed" = 1 ]; then
        rm -f "$READY"
        if restart_spp_reader; then
            LAST_VBTD_PID=$VBTD_PID
            LAST_LISTEN_PID=
            log "vbtd_or_spp_changed pid=$VBTD_PID spp_reader_restarted"
        else
            log "spp_reader_restart_failed pid=$VBTD_PID"
            sleep 2
            continue
        fi
    fi
    read_bus
    if [ -n "$BUS" ]; then
        if [ "$VBTD_PID" != "$LAST_LISTEN_PID" ]; then
            call_dbus org.bluez.Adapter.Adapter.v2_0.StopListenSPP string:"$UUID" string:"Android Auto" >/dev/null 2>&1 || true
            reply=$(call_dbus org.bluez.Adapter.Adapter.v2_0.ListenSPP string:"$UUID" string:"Android Auto" 2>&1) || reply=
            case "$reply" in
                *"method return"*)
                    if (umask 077; printf '%s\n' "$VBTD_PID" > "$READY.new") && mv -f "$READY.new" "$READY"; then
                        LAST_LISTEN_PID=$VBTD_PID
                        log "listen_registered pid=$VBTD_PID"
                    fi;;
                *) rm -f "$READY"; log "listen_registration_retry pid=$VBTD_PID";;
            esac
        fi
        reply=$(call_dbus org.bluez.Adapter.Adapter.v2_0.setConnectableAttribute boolean:true 2>&1) || reply=
        case "$reply" in *"boolean true"*) ;; *) log connectable_retry;; esac
    fi
    sleep 5
done
