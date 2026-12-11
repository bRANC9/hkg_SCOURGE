#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# luce-start - runtime start for the NDG-derived ambient daemon (SCOURGE
# adaptation of luce's RAM-only start: tmpfs bind-mounts for the ALSA tap
# config and the AppSetup bridge snippet, then luced in the background).
# The factory home-screen tile patch is intentionally NOT done here: the
# SCOURGE launcher is the only entry point (AmbientPage.qml via manifest).
set -eu
BASE="${LUCE_BASE:-/rw_data/ambient}"
RUN="/run/luce"
MAIN_QML="/app/share/AppSetup/qml_eco3.0/main.qml"
ASOUND_CONF="/etc/asound.conf"
TAP_SO="$BASE/lib/libasound_module_pcm_tap.so"
SNIPPET="$BASE/luce_bridge.snippet.qml"
DAEMON="$BASE/luced"
PORT="${LUCE_PORT:-8790}"

smack_open() {
    if command -v chsmack >/dev/null 2>&1; then
        chsmack -a "_" "$1" 2>/dev/null || true
    fi
}

mkdir -p "$RUN"
smack_open "$RUN"

# 1. Shared-memory ring for the ALSA tap (created by luced on first start
#    if absent; pre-create with the open label so the tap plugin can open it).
mkdir -p /dev/shm 2>/dev/null || true
if [ ! -e /dev/shm/ambient_pcm_ring ]; then
    : > /dev/shm/ambient_pcm_ring
fi
chmod 0666 /dev/shm/ambient_pcm_ring 2>/dev/null || true
smack_open /dev/shm/ambient_pcm_ring

# 2. ALSA extplug tap overlay on /etc/asound.conf (once).
if [ -f "$ASOUND_CONF" ] && ! grep -q " $ASOUND_CONF " /proc/mounts 2>/dev/null; then
    HW_PCM="hw:0,2"
    if [ -r /proc/asound/pcm ] && ! grep -q "^00-02:" /proc/asound/pcm; then
        HW_PCM="hw:0,0"
    fi
    cp "$ASOUND_CONF" "$RUN/asound.conf"
    cat >> "$RUN/asound.conf" <<EOF

# === LUCE_ALSA_TAP ===
pcm_type.tap {
    lib "$TAP_SO"
}

pcm.main_48k_dmix {
    type dmix
    ipc_key 5678293
    ipc_key_add_uid 0
    slave {
        pcm "$HW_PCM"
        period_time 10000
        buffer_time 120000
        format S16_LE
        rate 48000
    }
}

pcm.!main_48k {
    type tap
    slave.pcm "main_48k_dmix"
}
EOF
    chmod 0644 "$RUN/asound.conf"
    smack_open "$RUN/asound.conf"
    mount --bind "$RUN/asound.conf" "$ASOUND_CONF"
fi

# 3. AppSetup bridge overlay (pure-sh insertion before the root closing
#    brace; the unit's awk aborts on some inputs, so no awk here).
if [ -f "$MAIN_QML" ] && [ -f "$SNIPPET" ] && ! grep -q " $MAIN_QML " /proc/mounts 2>/dev/null; then
    if ! grep -q "GEN5W_AMBIENT_SYNC_BRIDGE_START" "$MAIN_QML"; then
        _total=$(wc -l < "$MAIN_QML")
        _last=$(grep -n '^[[:space:]]*}[[:space:]]*$' "$MAIN_QML" | tail -n 1 | cut -d: -f1)
        if [ -n "$_last" ] && [ "$_total" -ge 1 ]; then
            head -n $((_last - 1)) "$MAIN_QML" > "$RUN/main.qml"
            cat "$SNIPPET" >> "$RUN/main.qml"
            tail -n "+$_last" "$MAIN_QML" >> "$RUN/main.qml"
            chmod 0644 "$RUN/main.qml"
            smack_open "$RUN/main.qml"
            mount --bind "$RUN/main.qml" "$MAIN_QML"
        else
            echo "luce: bridge overlay skipped (no closing-brace line found)" >&2
        fi
    fi
fi

# 4. Start luced (settings preserved across installs).
if [ -f "$RUN/luced.pid" ] && kill -0 "$(cat "$RUN/luced.pid")" 2>/dev/null; then
    echo "luced already running (pid $(cat "$RUN/luced.pid"))"
    exit 0
fi
smack_open "$TAP_SO"
smack_open "$DAEMON"
"$DAEMON" --port "$PORT" --settings "$BASE/settings.conf" >> "$RUN/luced.log" 2>&1 &
echo $! > "$RUN/luced.pid"
echo "luce started (pid $!, port=$PORT, settings=$BASE/settings.conf)"
