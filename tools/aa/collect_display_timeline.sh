#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# One SSH call; only existing logs and process metadata. Never contacts Weston.
set -euo pipefail
umask 077
if [ "$#" -lt 4 ] || [ "$#" -gt 5 ]; then
    echo "usage: $0 USER@HOST PORT YYYYMMDD_HHMM OUTPUT [CONTROL_SOCKET]" >&2
    exit 2
fi
host=$1 port=$2 minute=$3 output=$4
[[ $host =~ ^[a-zA-Z0-9_][a-zA-Z0-9_.-]*@[a-zA-Z0-9][a-zA-Z0-9_.:-]*$ ]] || exit 2
[[ $port =~ ^[0-9]{1,5}$ ]] && (( 10#$port >= 1 && 10#$port <= 65535 )) || exit 2
[[ $minute =~ ^[0-9]{8}_[0-9]{4}$ ]] || exit 2
opts=(-p "$port" -o BatchMode=yes -o StrictHostKeyChecking=yes -o ConnectTimeout=5)
if [ "$#" = 5 ]; then opts+=(-S "$5"); fi
# Noclobber protects a previous capture, and mode 0600 is set by umask.
set -C
timeout 40 ssh "${opts[@]}" "$host" "sh -s '$minute'" > "$output" <<'HU'
set -eu
ulimit -c 0
minute=$1
export LC_ALL=C
printf 'dlt_file_minute=%s (HU clock)\n' "$minute"
date -u
uptime
printf 'boot_id='; cat /proc/sys/kernel/random/boot_id
if [ -f /rw_data/aa/wireless-aa-state/install.state ]; then echo aa_wip_state=present; else echo aa_wip_state=absent; fi
printf '\n== current display processes ==\n'
ps -eo pid,etime,stat,comm | awk '$4 ~ /^(weston|AppHomeScreen|AppProjection|AppCamera|AppEarlyCamera)$/ {print}'
printf '\n== current boot reason ==\n'
dmesg | awk '/Boot Reason :/ {s=$0; sub(/^.*Boot Reason : */,"",s); sub(/,.*/,"",s); if (!seen[s]++) print s}'
printf '\n== retained AppProjection backtrace ==\n'
# Keep timestamps and selected function names, not runtime addresses or raw logs.
stamp=$(printf '%s\n' "$minute" | awk '{print substr($0,1,4) "-" substr($0,5,2) "-" substr($0,7,2) " " substr($0,10,2) ":" substr($0,12,2)}')
file=/log_data/backtrace/aprojection_backtrace.txt
if [ -r "$file" ]; then
    tail -c 65536 "$file" | grep -F "$stamp:" | awk '
        $1=="0:" {print $2,$3,"AppProjection backtrace starts"}
        /QWaylandDisplay.*flushRequests/ {print $2,$3,"Qt Wayland flushRequests frame"}
        /libClockWidget\.so/ {print $2,$3,"ClockWidget frame"}'
else echo unavailable; fi
printf '\n== current AppProjection IVI error count ==\n'
if [ -r /tmp/aa_projection.err ]; then
    printf 'recent_ivi_collisions='
    tail -c 131072 /tmp/aa_projection.err | grep -Fc 'surface_id is already assigned by another app' || true
else echo unavailable; fi
printf '\n== retained DLT event markers ==\n'
scanned=0
for file in /log_data/dltlog/dlt_offlinetrace.*."$minute"*.dlt; do
    [ -f "$file" ] || continue
    size=$(wc -c < "$file")
    [ "$size" -le 2097152 ] || continue
    scanned=$((scanned+1))
    # Emit only timestamps and allowlisted labels. Never include full DLT lines.
    dlt-convert -a "$file" 2>/dev/null | awk '
        $7 == "SYS-" && $8 == "SYSL" && /kernel:/ && /send the weston WDT message to MICOM/ {print $2,$3,"Weston WDT sent to MICOM"}
        $7 == "SYS-" && $8 == "SYSL" && /kernel:/ && /Boot Reason : Weston WDT/ {print $2,$3,"Boot reason Weston WDT"}
        $7 == "WINM" && $8 == "IVIS" && /add_surface_id_pc_to_wm_list - P:2110 C:4010/ {print $2,$3,"IVI parent 2110 -> child 4010 registration"}
        $7 == "WINM" && $8 == "IVIS" && /PID\(2110\), CID\(4010\)/ {
            if ($0 ~ /SID\(2080\)/) print $2,$3,"IVI SID 2080 alongside parent 2110 / child 4010";
            else if ($0 ~ /SID\(2110\)/) print $2,$3,"IVI SID 2110 alongside parent 2110 / child 4010";
        }
        $7 != "WTD-" && /surface_id is already assigned by another app/ {print $2,$3,"IVI surface ID collision"}
        $7 != "WTD-" && /AppProjection/ && /SIGSEGV|segfault/ {print $2,$3,"AppProjection crash marker"}'
    [ "$scanned" -lt 12 ] || break
done
printf 'dlt_files_scanned=%s\n' "$scanned"
HU
printf '%s\n' "$output"
