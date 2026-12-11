#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# AA_BOOTSTRAP_RESTORE_REV=1
# Remove the dormant AA bootstrap payload.  vbtd and WiFi are untouched.
set -u
PATH="${AA_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}"
USB_DIR="${USB_DIR:-/media/usb}"
RW_DIR="${AA_RW_DIR:-/rw_data/aa}"
ETC_DIR="${AA_ETC_DIR:-/etc}"
LOG="$RW_DIR/restore.log"
OUT="$USB_DIR/run_stuff_result.txt"

mkdir -p "$RW_DIR" 2>/dev/null
: > "$LOG" 2>/dev/null

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
result() {
    {
        echo "AA_BOOTSTRAP_RESTORE"
        echo "time=$(date -u 2>/dev/null)"
        echo "$@"
    } > "$OUT" 2>&1
    cp -f "$OUT" "$RW_DIR/restore_result.txt" 2>/dev/null
}
fail() { log "FAIL: $*"; result "status=FAIL" "error=$*"; exit 1; }

log "=== AA bootstrap restore start ==="
stop_sessiond() {
    pid_file="$RW_DIR/sessiond.pid"
    [ -f "$pid_file" ] || return 0
    pid=""
    IFS= read -r pid < "$pid_file" || true
    case "$pid" in
        ""|*[!0-9]*) pid="" ;;
    esac
    if [ -n "$pid" ] && [ -r "/proc/$pid/exe" ]; then
        executable=$(readlink "/proc/$pid/exe" 2>/dev/null || true)
        case "$executable" in
            "$RW_DIR/bin/aa_sessiond"*)
                log "stopping dormant AA session daemon pid=$pid"
                kill -TERM "$pid" 2>/dev/null || true
                for wait_s in 1 2 3 4 5; do
                    kill -0 "$pid" 2>/dev/null || break
                    sleep 1
                done
                executable=$(readlink "/proc/$pid/exe" 2>/dev/null || true)
                case "$executable" in
                    "$RW_DIR/bin/aa_sessiond"*) kill -KILL "$pid" 2>/dev/null || true ;;
                esac
                ;;
            *) log "sessiond pidfile does not match the AA binary; not killing pid=$pid" ;;
        esac
    fi
    rm -f "$pid_file"
}
stop_sessiond || fail "cannot stop target aa_sessiond"
if [ -f "$RW_DIR/AASDK_COMPAT_INSTALLED" ]; then
    rm -f "$RW_DIR/AASDK_COMPAT" "$RW_DIR/AASDK_COMPAT_INSTALLED" || fail "cannot remove AASDK compatibility opt-in"
fi
boot_restored=no
if [ -x "$RW_DIR/bin/aa-popup-choice.sh" ]; then
    AA_RW_DIR="$RW_DIR" AA_ETC_DIR="$ETC_DIR" "$RW_DIR/bin/aa-popup-choice.sh" revert >> "$LOG" 2>&1 || fail "popup revert failed"
fi
if [ -x "$RW_DIR/bin/aa-disarm.sh" ]; then
    AA_RW_DIR="$RW_DIR" AA_ETC_DIR="$ETC_DIR" "$RW_DIR/bin/aa-disarm.sh" >> "$LOG" 2>&1 || fail "aa-disarm failed"
    boot_restored=yes
elif [ -f "$RW_DIR/backup/setup_bt_patchram.sh.orig" ]; then
    if [ -f "$RW_DIR/lib/install_io.sh" ]; then
        # shellcheck disable=SC1091
        . "$RW_DIR/lib/install_io.sh"
        trap 'io_restore_root' EXIT
        io_init >/dev/null 2>&1 || true
        io_settle_root >/dev/null 2>&1 || true
        io_copy "$RW_DIR/backup/setup_bt_patchram.sh.orig" "$ETC_DIR/setup_bt_patchram.sh" || fail "cannot restore boot script"
    else
        cp -f "$RW_DIR/backup/setup_bt_patchram.sh.orig" "$ETC_DIR/setup_bt_patchram.sh" || fail "cannot restore boot script"
    fi
    boot_restored=yes
fi
rm -f "$RW_DIR/bt/libaa_bootstrap.so" || fail "cannot remove libaa_bootstrap.so"
rm -f "$RW_DIR/bin/aa-vbtd-wrapper.sh" "$RW_DIR/bin/aa-disarm.sh" "$RW_DIR/bin/aa-arm-now.sh" "$RW_DIR/bin/aa-popup-choice.sh" "$RW_DIR/bin/aa_sessiond" 2>/dev/null || true
rm -f "$RW_DIR/ARMED" "$RW_DIR/tries" "$RW_DIR/vbtd_real" "$RW_DIR/reboot_requested" 2>/dev/null || true
rm -f "$RW_DIR/ACTIVATION.txt" || true
for f in aa_guard.log aa_bootstrap.log aa_arm_now.log aa_popup.log; do
    [ ! -f "$RW_DIR/$f" ] || cp -f "$RW_DIR/$f" "$USB_DIR/$f" 2>/dev/null || true
done
rmdir "$RW_DIR/bt" 2>/dev/null || true
rmdir "$RW_DIR/bin" 2>/dev/null || true
result "status=OK" "removed=$RW_DIR/bt/libaa_bootstrap.so" "sessiond=removed" "boot_script=$boot_restored" "vbtd=untouched"
log "=== AA bootstrap restore done ==="
