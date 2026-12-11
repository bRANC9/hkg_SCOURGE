#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Luce ambient VM probe: stage the luce files from the payload USB, run
# luce-start (ALSA tap + AppSetup bridge binds, luced), and exercise the
# HTTP/sim surface. Disposable vendor-kernel QEMU guest only.
set -u
case "$(uname -r)" in *abl*) : ;; *) echo 'LUCE_VM_BLOCKED not the vendor kernel guest'; exit 77;; esac
modprobe ehci-pci 2>/dev/null || true
modprobe usb-storage 2>/dev/null || true
modprobe sd_mod 2>/dev/null || true
modprobe ext4 2>/dev/null || true
mkdir -p /media/luce
found=0
[ -f /media/luce/luced ] && found=1
attempt=0
while [ "$attempt" -lt 30 ]; do
    for device in /dev/sd? /dev/sd?1; do
        [ -b "$device" ] || continue
        mount -t ext4 -o ro,nosuid,nodev "$device" /media/luce 2>/dev/null || continue
        if [ -f /media/luce/luced ] && [ -f /media/luce/luce-start.sh ]; then found=1; break 2; fi
        umount /media/luce 2>/dev/null || true
    done
    sleep 1; attempt=$((attempt + 1))
done
[ "$found" = 1 ] || { echo 'LUCE_VM_BLOCKED payload not found'; exit 77; }
# The vendor-boot guest has a read-only /run and /tmp in this boot mode;
# luce needs both writable (pidfile/log + shm ring staging).
mount -t tmpfs tmpfs /run 2>/dev/null || true
mount -t tmpfs tmpfs /tmp 2>/dev/null || true
mkdir -p /dev/shm
mount -t tmpfs tmpfs /dev/shm 2>/dev/null || true
ip link set lo up 2>/dev/null || ifconfig lo up 2>/dev/null || true
SRC=/media/luce
BASE=/rw_data/luce
mkdir -p "$BASE/lib" "$BASE/bin"
cp "$SRC/luced" "$BASE/luced" && chmod 755 "$BASE/luced"
cp "$SRC/libasound_module_pcm_tap.so" "$BASE/lib/libasound_module_pcm_tap.so" && chmod 755 "$BASE/lib/libasound_module_pcm_tap.so"
cp "$SRC/http_get" "$BASE/bin/http_get" && chmod 755 "$BASE/bin/http_get"
cp "$SRC/luce-start.sh" "$SRC/luce-stop.sh" "$SRC/luce_bridge.snippet.qml" "$BASE/"
cp "$SRC/settings.conf" "$BASE/settings.conf" 2>/dev/null || true
chmod 755 "$BASE/luce-start.sh" "$BASE/luce-stop.sh"
# Best-effort page install for screenshots (launcher is not in the VM image).
QMLH=/app/share/AppHomeScreen/qml_eco3.0/HomeScreen
if mount -o remount,rw / 2>/dev/null; then
    cp "$SRC/AmbientPage.qml" "$QMLH/AmbientPage.qml" 2>/dev/null || true
    cp "$SRC"/cabin_*.png "$QMLH/" 2>/dev/null || true
    mount -o remount,ro / 2>/dev/null || true
    echo 'page install: attempted'
else
    echo 'page install: root remount failed (skipped)'
fi
echo '--- tools available:'
command -v curl wget python3 aplay 2>/dev/null || true
LUCE_BASE=$BASE sh "$BASE/luce-start.sh"
sleep 3
echo '--- mounts (luce binds):'
grep -E 'asound|main.qml' /proc/mounts || echo 'no luce binds found'
echo '--- luced pid:'
cat /run/luce/luced.pid 2>/dev/null || { echo 'LUCE_VM_FAIL no pidfile (luced did not start)'; tail -20 /run/luce/luced.log 2>/dev/null; exit 1; }
echo '--- status before sim:'
$BASE/bin/http_get 127.0.0.1 8790 /status | head -c 600; echo
$BASE/bin/http_get 127.0.0.1 8790 "/sim?speed=120" >/dev/null 2>&1 || true
sleep 2
echo '--- status after sim speed=120:'
$BASE/bin/http_get 127.0.0.1 8790 /status | head -c 600; echo
$BASE/bin/http_get 127.0.0.1 8790 /status | grep -q '"speed_kmh": 120' || { echo 'LUCE_VM_FAIL sim speed not reflected'; tail -20 /run/luce/luced.log 2>/dev/null; exit 1; }
echo 'LUCE_VM_OK'
