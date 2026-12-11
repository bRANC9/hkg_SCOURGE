#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# luce-stop - clean stop: restore the car's original ambient colour via
# the daemon (/mode?set=off through the bundled http_get helper), stop
# luced, and unmount the runtime bind-mounts. Settings are kept.
set -u
BASE="${LUCE_BASE:-/rw_data/ambient}"
RUN="/run/luce"
PORT="${LUCE_PORT:-8790}"

if [ -f "$RUN/luced.pid" ] && kill -0 "$(cat "$RUN/luced.pid")" 2>/dev/null; then
    if [ -x "$BASE/bin/http_get" ]; then
        "$BASE/bin/http_get" 127.0.0.1 "$PORT" "/mode?set=off" >/dev/null 2>&1 || true
    fi
    sleep 1
    kill -TERM "$(cat "$RUN/luced.pid")" 2>/dev/null || true
    sleep 1
    kill -KILL "$(cat "$RUN/luced.pid")" 2>/dev/null || true
    rm -f "$RUN/luced.pid"
fi

for target in /app/share/AppSetup/qml_eco3.0/main.qml /etc/asound.conf; do
    if grep -q " $target " /proc/mounts 2>/dev/null; then
        umount "$target" 2>/dev/null || umount -l "$target" 2>/dev/null || true
    fi
done

rm -f /dev/shm/ambient_pcm_ring
rm -rf "$RUN"
echo "luce stopped cleanly."
