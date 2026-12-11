#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Mode V VM fixture: mount a private ext4 payload and run MODE=all after systemd starts.
set -eu
export PATH=/bin:/sbin:/usr/bin:/usr/sbin

modprobe ehci-pci 2>/dev/null || true
modprobe usb-storage 2>/dev/null || true
modprobe sd_mod 2>/dev/null || true
modprobe ext4 2>/dev/null || true
mkdir -p /media/aa-combo
found=0
attempt=0
while [ "$attempt" -lt 30 ]; do
    for device in /dev/sd? /dev/sd?1; do
        [ -b "$device" ] || continue
        mount -t ext4 -o rw,nosuid,nodev "$device" /media/aa-combo 2>/dev/null || continue
        if [ -f /media/aa-combo/run_stuff.sh ] && [ -f /media/aa-combo/MODE ]; then
            found=1
            break 2
        fi
        umount /media/aa-combo 2>/dev/null || true
    done
    sleep 1
    attempt=$((attempt + 1))
done
if [ "$found" != 1 ]; then
    echo 'P28_PREP_FAIL combo payload USB not found'
    exit 1
fi
mode=
IFS= read -r mode < /media/aa-combo/MODE
if [ "$mode" != all ]; then
    echo 'P28_PREP_FAIL payload MODE is not all'
    exit 1
fi
# Test-only: the VM has no WLAN device. Skip the vendor bcmdhd preload/wlan0 wait
# so systemd can launch wifi_daemon and the installer can validate its service.
mkdir -p /etc/systemd/system/wifi-daemon.service.d
printf '%s\n' '[Service]' 'ExecStartPre=' 'ExecStartPre=/bin/true' \
    > /etc/systemd/system/wifi-daemon.service.d/90-aa-combo-vm-no-radio.conf

tee /tmp/aa-combo-all-vm-run.sh >/dev/null <<'RUN'
#!/bin/sh
set -u
printf "AA_COMBO_VM_NO_RADIO_OVERRIDE=1\n" >/dev/ttyS0
USB_DIR=/media/aa-combo
SCOURGE_STICK_DIR=/media/aa-combo
SCOURGE_MODE=all
SCOURGE_REBOOT_DRY_RUN=1
SCOURGE_NO_BEEP=1
export USB_DIR SCOURGE_STICK_DIR SCOURGE_MODE SCOURGE_REBOOT_DRY_RUN SCOURGE_NO_BEEP
mkdir -p /rw_data/combo
# The vendor Stage-3 USB failsafe may have started the same MODE=all bundle
# before systemd/D-Bus was ready. Wait for its per-stick run lock to clear, then
# replay the all-mode run after multi-user rather than racing the early pass.
lock_wait=0
while [ -d "$USB_DIR/.scourge-run" ] && [ "$lock_wait" -lt 120 ]; do
    sleep 1
    lock_wait=$((lock_wait + 1))
done
printf "AA_COMBO_LOCK_WAIT=%s\n" "$lock_wait" >/dev/ttyS0
set +e
sh "$USB_DIR/run_stuff.sh" >/tmp/aa-combo-installer.log 2>&1
installer_rc=$?
set -e
if [ -f "$USB_DIR/run_stuff.sh" ]; then
    printf "AA_COMBO_USB_PATH=ready\n" >/dev/ttyS0
else
    printf "AA_COMBO_USB_PATH=missing\n" >/dev/ttyS0
fi
while IFS= read -r line; do printf "AA_COMBO_LOG:%s\n" "$line" >/dev/ttyS0; done < /tmp/aa-combo-installer.log
for file in /rw_data/combo/stages.log /rw_data/combo/combo.log /rw_data/wifi/install.log /rw_data/wifi/run_stuff_result.txt; do
    [ -f "$file" ] || continue
    printf "AA_COMBO_LOG_BEGIN=%s\n" "$file" >/dev/ttyS0
    while IFS= read -r line; do
        case "$line" in *stage*|*MODE*|*fail*|*FAIL*|*status=*|*installer*)
            printf "AA_COMBO_LOG:%s\n" "$line" >/dev/ttyS0 ;;
        esac
    done < "$file"
    printf "AA_COMBO_LOG_END=%s\n" "$file" >/dev/ttyS0
done
for file in "$USB_DIR"/*_result.txt; do
    [ -f "$file" ] || continue
    printf "AA_COMBO_USB_RESULT=%s\n" "$file" >/dev/ttyS0
done
failed=0
for package in battery wifi aa tweaks ambient fake-engine; do
    result_file="$USB_DIR/${package}_result.txt"
    stage_status=missing
    if [ -f "$result_file" ]; then
        while IFS= read -r line; do
            case "$line" in status=OK*|status=SKIPPED*) stage_status=OK ;; esac
        done < "$result_file"
    fi
    printf "AA_COMBO_STAGE_%s=%s\n" "$package" "$stage_status" >/dev/ttyS0
    [ "$stage_status" = OK ] || failed=1
done
aa_artifacts=OK
for path in /rw_data/aa/bt/libaa_bootstrap.so /rw_data/aa/bin/aa_sessiond \
            /rw_data/aa/tls/headunit.crt /rw_data/aa/tls/headunit.key \
            /rw_data/aa/AASDK_COMPAT /rw_data/aa/ARMED /rw_data/aa/popup.state; do
    [ -e "$path" ] || aa_artifacts=MISSING
done
printf "AA_COMBO_AA_ARTIFACTS=%s\n" "$aa_artifacts" >/dev/ttyS0
[ "$aa_artifacts" = OK ] || failed=1
printf "AA_COMBO_INSTALL_RC=%s\n" "$installer_rc" >/dev/ttyS0
if [ "$installer_rc" -eq 0 ] && [ "$failed" -eq 0 ]; then
    printf "AA_COMBO_INSTALL_DONE\n" >/dev/ttyS0
    exit 0
fi
printf "AA_COMBO_INSTALL_DONE\n" >/dev/ttyS0
exit 1
RUN
chmod 755 /tmp/aa-combo-all-vm-run.sh

mkdir -p /etc/systemd/system/multi-user.target.wants
tee /etc/systemd/system/aa-combo-all-vm.service >/dev/null <<'UNIT'
[Unit]
Description=SCOURGE MODE=all VM installer test
After=multi-user.target

[Service]
Type=oneshot
ExecStart=/bin/sh /tmp/aa-combo-all-vm-run.sh
TimeoutStartSec=1200
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
UNIT
ln -sfn ../aa-combo-all-vm.service /etc/systemd/system/multi-user.target.wants/aa-combo-all-vm.service
sync
echo 'AA_COMBO_PREP_OK'
