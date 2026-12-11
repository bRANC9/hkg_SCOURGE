#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Stock AppLauncher control in a disposable, offline QEMU guest only.
set -eu
if ! grep -qiE 'QEMU|Bochs' /sys/class/dmi/id/{sys_vendor,product_name,bios_vendor} 2>/dev/null; then
    echo 'PROJECTION_RESTART_BLOCKED not a QEMU guest'
    exit 77
fi
mkdir -p /rw_data/var/run/dbus /run/dbus /tmp/aa-ivi-drm /log_data /tmp/session
chmod 700 /tmp/aa-ivi-drm
cp /etc/passwd.legacy /tmp/passwd
export XDG_RUNTIME_DIR=/tmp/aa-ivi-drm WAYLAND_DISPLAY=wayland-aa-vm
export LD_LIBRARY_PATH=/app/lib:/usr/lib QT_QPA_PLATFORM=wayland
export QT_QUICK_BACKEND=software
unset QT_WAYLAND_SHELL_INTEGRATION
printf '{}\n' >/rw_data/applaunch-config.json
printf '[core]\nshell=ivi-shell.so\n[ivi-shell]\nivi-module=ivi-window-manager.so,ivi-controller.so\nivi-shell-user-interface=/bin/true\n' >/tmp/aa-ivi-drm.ini
dbus-daemon --system --fork
DBUS_SESSION_BUS_ADDRESS=$(dbus-daemon --session --fork --print-address)
export DBUS_SESSION_BUS_ADDRESS
printf 'DBUS_SESSION_BUS_ADDRESS=%s\n' "$DBUS_SESSION_BUS_ADDRESS" >/tmp/session_appmgr.env
weston --backend=drm-backend.so --use-pixman --tty=1 --config=/tmp/aa-ivi-drm.ini --socket="$WAYLAND_DISPLAY" --idle-time=0 </dev/tty1 >/tmp/aa-ivi-drm.log 2>&1 &
weston_pid=$!
launcher_pid=
cleanup() {
    rc=$?
    if [ "$rc" != 0 ]; then
        tail -n 25 /tmp/aa-launcher.log /tmp/aa-ivi-drm.log 2>/dev/null || true
    fi
    if [ -n "$launcher_pid" ]; then kill "$launcher_pid" 2>/dev/null || true; fi
    kill "$weston_pid" 2>/dev/null || true
}
trap cleanup EXIT
for i in {1..10}; do [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ] && break; sleep 1; done
[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]
cd /app/bin
/app/bin/AppLauncher 3 >/tmp/aa-launcher.log 2>&1 &
launcher_pid=$!
has_owner() {
    dbus-send --session --print-reply --reply-timeout=1500 --dest=org.freedesktop.DBus / \
        org.freedesktop.DBus.NameHasOwner string:com.lge.avn.applauncher | grep -q 'boolean true'
}
request() {
    dbus-send --session --print-reply --reply-timeout=2000 --dest=com.lge.avn.applauncher /Request "$@"
}
launch_projection() {
    request com.lge.avn.applauncher.request.launch int32:110 string:AppProjection string:/app/bin/AppProjection
}
for i in {1..12}; do if has_owner; then break; fi; sleep 1; done
has_owner || { echo 'PROJECTION_RESTART_BLOCKED launcher did not acquire its bus name'; exit 77; }
launch_projection
first=
for i in {1..7}; do first=$(pidof AppProjection || true); [ -z "$first" ] || break; sleep 1; done
case "$first" in ''|*[!0-9]*) echo 'PROJECTION_RESTART_BLOCKED no unique initial AppProjection PID'; exit 77;; esac
printf 'PROJECTION_FIRST_PID=%s\n' "$first"
request com.lge.avn.applauncher.request.terminate int32:110
for i in {1..8}; do [ -d "/proc/$first" ] || break; sleep 1; done
[ ! -d "/proc/$first" ] || { echo 'PROJECTION_RESTART_BLOCKED initial AppProjection did not exit'; exit 77; }
launch_projection
second=
for i in {1..7}; do second=$(pidof AppProjection || true); [ -z "$second" ] || break; sleep 1; done
case "$second" in ''|*[!0-9]*) echo 'PROJECTION_RESTART_BLOCKED no unique replacement AppProjection PID'; exit 77;; esac
[ "$first" != "$second" ]
kill -0 "$launcher_pid" "$weston_pid" "$second"
has_owner
printf 'PROJECTION_RESTART_PASS old=%s new=%s launcher=%s weston=%s\n' "$first" "$second" "$launcher_pid" "$weston_pid"
echo 'SCOPE: synthetic startup groups; camera, VBTD and AA video not validated'
