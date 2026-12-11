#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# HUD Nav VM loader proof (EU 260128 profile): the EU aa_shim.so, preloaded
# into AppLauncher's environment, must load into the stock AppProjection
# in a disposable vendor-kernel QEMU guest and leave it running.
# Payload (mounted at /media/hudnav): aa_shim.so from the EU car kit.
set -u
case "$(uname -r)" in *abl*) : ;; *) echo 'HUDNAV_VM_BLOCKED not the vendor kernel guest'; exit 77;; esac
modprobe ehci-pci 2>/dev/null || true
modprobe usb-storage 2>/dev/null || true
modprobe sd_mod 2>/dev/null || true
modprobe ext4 2>/dev/null || true
mkdir -p /media/hudnav
if [ ! -f /media/hudnav/aa_shim.so ]; then
    attempt=0
    while [ "$attempt" -lt 30 ]; do
        for device in /dev/sd? /dev/sd?1; do
            [ -b "$device" ] || continue
            mount -t ext4 -o ro,nosuid,nodev "$device" /media/hudnav 2>/dev/null || continue
            [ -f /media/hudnav/aa_shim.so ] && break 2
            umount /media/hudnav 2>/dev/null || true
        done
        sleep 1; attempt=$((attempt + 1))
    done
fi
[ -f /media/hudnav/aa_shim.so ] || { echo 'HUDNAV_VM_BLOCKED payload aa_shim.so not found'; exit 77; }
cp /media/hudnav/aa_shim.so /tmp/aa_shim.so && chmod 755 /tmp/aa_shim.so
mkdir -p /rw_data/var/run/dbus /run/dbus /tmp/aa-ivi-drm /log_data /tmp/session
chmod 700 /tmp/aa-ivi-drm
cp /etc/passwd.legacy /tmp/passwd
export XDG_RUNTIME_DIR=/tmp/aa-ivi-drm WAYLAND_DISPLAY=wayland-aa-vm
export LD_LIBRARY_PATH=/app/lib:/usr/lib QT_QPA_PLATFORM=wayland
export QT_QUICK_BACKEND=software
export LD_PRELOAD=/tmp/aa_shim.so
unset QT_WAYLAND_SHELL_INTEGRATION
printf '{}\n' >/rw_data/applaunch-config.json
printf '[core]\nshell=ivi-shell.so\n[ivi-shell]\nivi-module=ivi-window-manager.so,ivi-controller.so\nivi-shell-user-interface=/bin/true\n' >/tmp/aa-ivi-drm.ini
dbus-daemon --system --fork
DBUS_SESSION_BUS_ADDRESS=$(dbus-daemon --session --fork --print-address)
export DBUS_SESSION_BUS_ADDRESS
weston --backend=drm-backend.so --use-pixman --tty=1 --config=/tmp/aa-ivi-drm.ini --socket="$WAYLAND_DISPLAY" --idle-time=0 </dev/tty1 >/tmp/aa-ivi-drm.log 2>&1 &
weston_pid=$!
launcher_pid=
cleanup() {
    rc=$?
    if [ "$rc" != 0 ]; then tail -n 25 /tmp/aa-launcher.log /tmp/aa-ivi-drm.log 2>/dev/null || true; fi
    [ -n "$launcher_pid" ] && kill "$launcher_pid" 2>/dev/null || true
    kill "$weston_pid" 2>/dev/null || true
}
trap cleanup EXIT
for i in {1..10}; do [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ] && break; sleep 1; done
[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]
cd /app/bin
/app/bin/AppLauncher 3 >/tmp/aa-launcher.log 2>&1 &
launcher_pid=$!
has_owner() { dbus-send --session --print-reply --reply-timeout=1500 --dest=org.freedesktop.DBus / org.freedesktop.DBus.NameHasOwner string:com.lge.avn.applauncher | grep -q 'boolean true'; }
for i in {1..12}; do has_owner && break; sleep 1; done
has_owner || { echo 'HUDNAV_VM_BLOCKED launcher did not acquire its bus name'; exit 77; }
dbus-send --session --print-reply --reply-timeout=2000 --dest=com.lge.avn.applauncher /Request com.lge.avn.applauncher.request.launch int32:110 string:AppProjection string:/app/bin/AppProjection
pid=
for i in {1..15}; do pid=$(pidof AppProjection || true); [ -n "$pid" ] && break; sleep 1; done
case "$pid" in ''|*[!0-9]*) echo 'HUDNAV_VM_BLOCKED no AppProjection PID with shim preloaded'; exit 77;; esac
sleep 10
kill -0 "$pid" "$launcher_pid" "$weston_pid" || { echo 'HUDNAV_VM_FAIL AppProjection died with shim loaded'; exit 1; }
grep -q 'aa_shim.so' "/proc/$pid/maps" || { echo 'HUDNAV_VM_FAIL aa_shim.so not mapped in AppProjection'; exit 1; }
tr '\0' '\n' < "/proc/$pid/environ" | grep -q '^LD_PRELOAD=.*aa_shim.so' || { echo 'HUDNAV_VM_FAIL LD_PRELOAD missing in AppProjection environ'; exit 1; }
printf 'HUDNAV_VM_LOADER_OK pid=%s\n' "$pid"
echo 'SCOPE: loader/binding proof only; no AA session, camera or cluster TX validated'
