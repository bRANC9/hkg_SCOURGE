#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Disposable QEMU-only read-only CAAPCtrl observation of vendor AppProjection.
set -eu
if ! grep -qiE 'QEMU|Bochs' /sys/class/dmi/id/{sys_vendor,product_name,bios_vendor} 2>/dev/null; then
    echo 'CAAPCTRL_OBSERVE_BLOCKED not a QEMU guest'
    exit 77
fi
ulimit -c 0
export LD_LIBRARY_PATH=/app/lib:/usr/lib
export QT_QPA_PLATFORM=wayland QT_WAYLAND_SHELL_INTEGRATION=ivi QT_QUICK_BACKEND=software
export XDG_RUNTIME_DIR=/tmp/aa-ivi-drm WAYLAND_DISPLAY=wayland-aa-vm
mkdir -m 700 "$XDG_RUNTIME_DIR"
mkdir -p /run/dbus /media/payload
cp /etc/passwd.legacy /tmp/passwd
dbus-daemon --system --fork >/tmp/aa-dbus-system.log 2>&1 || true
DBUS_SESSION_BUS_ADDRESS=$(dbus-daemon --session --fork --print-address)
export DBUS_SESSION_BUS_ADDRESS
printf '[core]\nshell=ivi-shell.so\n[ivi-shell]\nivi-module=ivi-window-manager.so,ivi-controller.so\nivi-shell-user-interface=/bin/true\n' >/tmp/aa-ivi-drm.ini
weston --backend=drm-backend.so --use-pixman --tty=1 --config=/tmp/aa-ivi-drm.ini --socket="$WAYLAND_DISPLAY" --idle-time=0 </dev/tty1 >/tmp/aa-ivi-drm.log 2>&1 &
weston_pid=$!
app_pid=
cleanup() {
    if [ -n "$app_pid" ] && kill -0 "$app_pid" 2>/dev/null; then
        kill "$app_pid" 2>/dev/null || true
        for i in 1 2 3; do kill -0 "$app_pid" 2>/dev/null || break; sleep 1; done
    fi
    kill "$weston_pid" 2>/dev/null || true
}
trap cleanup EXIT
for i in {1..10}; do [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ] && break; sleep 1; done
[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]
for attempt in {1..6}; do
    for dev in /dev/sd?; do
        [ -b "$dev" ] || continue
        mount -o ro "$dev" /media/payload 2>/dev/null || continue
        [ -x /media/payload/aa-caapctrl-readonly ] && break 2
        umount /media/payload
    done
    sleep 1
done
[ -x /media/payload/aa-caapctrl-readonly ]
QT_WAYLAND_SET_SURFACE_ID=2110 /app/bin/AppProjection -gui:3 >/tmp/aa-candidate-idle.log 2>&1 &
app_pid=$!
for i in {1..10}; do kill -0 "$app_pid" 2>/dev/null || break; sleep 1; done
scan_pid=$app_pid
if ! kill -0 "$scan_pid" 2>/dev/null; then echo 'AA_CAAPCTRL app_left='$scan_pid; exit 77; fi
printf 'AA_CAAPCTRL_GUEST pid=%s\n' "$app_pid"
# The final command below is the read-only external target scan.
/media/payload/aa-caapctrl-readonly "$app_pid"
