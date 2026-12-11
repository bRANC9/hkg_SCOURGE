#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Offline QEMU AppProjection startup observation. No BT, camera or WIP installer.
set -eu
if ! grep -qiE 'QEMU|Bochs' /sys/class/dmi/id/{sys_vendor,product_name,bios_vendor} 2>/dev/null; then
    echo 'AA_IDLE_BLOCKED not a QEMU guest'; exit 77
fi
ulimit -c 0
lib=/app/lib/liblinux-head-unit.so
app=/app/bin/AppProjection
stage=/media/payload
candidate=$stage/liblinux-head-unit.candidate.so
[ ! -e /rw_data/aa/aa_autostart_enable ] && [ ! -L /rw_data/aa/aa_autostart_enable ]
printf '%s\n' \
 '11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267  /app/lib/liblinux-head-unit.so' \
 '8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3  /app/bin/AppProjection' | sha256sum -c -
mkdir -p "$stage" /run/dbus /rw_data/aa
for i in {1..8}; do
    for dev in /dev/sd?; do
        [ -b "$dev" ] || continue
        mount -o ro "$dev" "$stage" 2>/dev/null || continue
        [ ! -f "$candidate" ] || break
        umount "$stage"
    done
    [ ! -f "$candidate" ] || break
    sleep 1
done
[ -f "$candidate" ]
export XDG_RUNTIME_DIR=/tmp/aa-ivi-drm WAYLAND_DISPLAY=wayland-aa-vm
export LD_LIBRARY_PATH=/app/lib:/usr/lib QT_QPA_PLATFORM=wayland QT_WAYLAND_SHELL_INTEGRATION=ivi QT_QUICK_BACKEND=software
mkdir -m 700 "$XDG_RUNTIME_DIR"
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
        for i in {1..3}; do kill -0 "$app_pid" 2>/dev/null || break; sleep 1; done
    fi
    umount "$lib" 2>/dev/null || true
    rm -f /rw_data/aa/aa_autostart_enable
    kill "$weston_pid" 2>/dev/null || true
}
trap cleanup EXIT
for i in {1..10}; do [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ] && break; sleep 1; done
[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]
: >/rw_data/aa/aa_autostart_enable
mount --bind "$candidate" "$lib"
sha256sum "$lib"
QT_WAYLAND_SET_SURFACE_ID=2110 "$app" -gui:3 >/tmp/aa-candidate-idle.log 2>&1 &
app_pid=$!
listener=no
alive=no
for i in {1..15}; do
    kill -0 "$app_pid" 2>/dev/null || break
    alive=yes
    if awk '$2 ~ /:149E$/ && $4=="0A" {seen=1} END{exit !seen}' /proc/net/tcp; then listener=yes; break; fi
    sleep 1
done
if ! kill -0 "$app_pid" 2>/dev/null; then alive=no; fi
printf 'AA_IDLE app_alive=%s listener_5278=%s\n' "$alive" "$listener"
if [ -f /tmp/aa_apphook.log ]; then
    # Report frame types only, skipping the whole binary record after each H.
    head -c 16384 /tmp/aa_apphook.log | od -An -v -tu1 | awk '
    {for(i=1;i<=NF;i++){b=$i+0;if(left){if(--left==0) calls++;continue}
       if(b==72)left=63;else if(b==73)init++;else if(b==69)enabled++;else if(b==80)patched++;
       else if(b==77||b==82||b==88)errors++;else {unknown++;exit}}}
    END{printf "AA_IDLE_HOOK init=%d enabled=%d patched=%d calls=%d errors=%d unknown=%d\n",init,enabled,patched,calls,errors,unknown}'
else
    echo 'AA_IDLE_HOOK log=absent'
fi
kill -0 "$weston_pid"
echo 'SCOPE: bounded diagnostic completed; no real phone, AA video or camera validation'
