#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Disposable QEMU-only stock AppLauncher startup variants. No BT or projection.
set -eu
if ! grep -qiE 'QEMU|Bochs' /sys/class/dmi/id/{sys_vendor,product_name,bios_vendor} 2>/dev/null; then
    echo 'AA_LAUNCHER_BLOCKED not a QEMU guest'; exit 77
fi
ulimit -c 0
variant=${1:-0}
case "$variant" in 0|2|3) ;; *) echo 'AA_LAUNCHER_BLOCKED variant must be 0, 2 or 3'; exit 2;; esac
export XDG_RUNTIME_DIR=/tmp/aa-ivi-drm WAYLAND_DISPLAY=wayland-aa-vm
export LD_LIBRARY_PATH=/app/lib:/usr/lib QT_QPA_PLATFORM=wayland-egl QT_WAYLAND_SHELL_INTEGRATION=ivi
export QT_QUICK_BACKEND=software LIBGL_ALWAYS_SOFTWARE=1 MESA_LOADER_DRIVER_OVERRIDE=swrast EGL_PLATFORM=wayland
mkdir -m 700 "$XDG_RUNTIME_DIR"
mkdir -p /run/dbus
cp /etc/passwd.legacy /tmp/passwd
ln -sf /etc/shadow.Global /tmp/shadow
dbus-daemon --system --fork >/tmp/aa-dbus-system.log 2>&1 || true
DBUS_SESSION_BUS_ADDRESS=$(dbus-daemon --session --fork --print-address)
export DBUS_SESSION_BUS_ADDRESS
printf '[core]\nshell=ivi-shell.so\n[ivi-shell]\nivi-module=ivi-window-manager.so,ivi-controller.so\nivi-shell-user-interface=/bin/true\n' >/tmp/aa-ivi-drm.ini
weston --backend=drm-backend.so --use-pixman --tty=1 --config=/tmp/aa-ivi-drm.ini --socket="$WAYLAND_DISPLAY" --idle-time=0 </dev/tty1 >/tmp/aa-ivi-drm.log 2>&1 &
weston_pid=$!
launcher_pid=
cleanup() {
    if [ -n "$launcher_pid" ] && kill -0 "$launcher_pid" 2>/dev/null; then
        kill "$launcher_pid" 2>/dev/null || true
        for i in 1 2 3; do kill -0 "$launcher_pid" 2>/dev/null || break; sleep 1; done
    fi
    kill "$weston_pid" 2>/dev/null || true
}
trap cleanup EXIT
for i in {1..10}; do [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ] && break; sleep 1; done
[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]
sha256sum /app/bin/AppLauncher /app/lib/liblinux-head-unit.so
cd /app/bin
printf 'AA_LAUNCHER_VARIANT=%s surface=missing\n' "$variant"
/app/bin/AppLauncher "$variant" >/tmp/aa-launcher-direct.log 2>&1 & launcher_pid=$!
for i in {1..10}; do kill -0 "$launcher_pid" 2>/dev/null || break; sleep 1; done
if kill -0 "$launcher_pid" 2>/dev/null; then echo 'AA_LAUNCHER_ALIVE_10S'; else echo 'AA_LAUNCHER_EXITED_10S'; fi
kill -0 "$weston_pid"
printf 'AA_LAUNCHER_LOG_LINES='; wc -l </tmp/aa-launcher-direct.log
if [ -f /tmp/aa-direct-qml-crash.log ]; then echo qml_crash_log_present; fi
