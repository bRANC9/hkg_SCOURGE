#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Host tests for the NDG-derived fake-engine synth: profile library, demo
# render levels, settings behaviour and the live feed loop. Offline.
set -u
HERE=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
P=0; F=0
ok(){ echo "  PASS  $*"; P=$((P+1)); }
ko(){ echo "  FAIL  $*"; F=$((F+1)); }
num(){ sed -n "s/.*$1 \([0-9.]*\).*/\1/p" "$2"; }
CC=${CC:-cc}
"$CC" -O2 -std=c11 -w -o "$T/fake_engine_synth" "$HERE/src/fake_engine_synth.c" -lm 2>/dev/null
[ -x "$T/fake_engine_synth" ] && ok "synth builds" || { ko "synth build"; echo "synth: $P passed, $F failed"; exit 1; }
"$CC" -O2 -std=c11 -w -o "$T/AppTestAgent" "$HERE/src/fake_engine_audioch.c" 2>/dev/null
[ -x "$T/AppTestAgent" ] && ok "audioch builds" || ko "audioch build"
n=$("$T/fake_engine_synth" list | wc -l)
[ "$n" = 8 ] && ok "8 profiles: $("$T/fake_engine_synth" list | cut -f2 | tr '\n' ',' | sed 's/,$//')" || ko "profiles: $n"
for i in 1 3 7; do
  NS_SETTINGS=/nonexistent "$T/fake_engine_synth" render demo "$T/d$i.wav" $i 2> "$T/d$i.txt"
  rms=$(num rms "$T/d$i.txt"); pk=$(num peak "$T/d$i.txt"); sh=$(num shifts "$T/d$i.txt")
  awk -v r="$rms" -v p="$pk" 'BEGIN{exit !(r>0.05 && r<0.6 && p<1.0)}' && ok "profile $i: rms $rms peak $pk shifts $sh" || ko "profile $i: rms $rms peak $pk shifts $sh"
done
NS_SETTINGS=/nonexistent NSOUND_VOL=0 "$T/fake_engine_synth" render demo "$T/v0.wav" 1 2> "$T/v0.txt"
r=$(num rms "$T/v0.txt")
awk -v r="$r" 'BEGIN{exit !(r<0.0005)}' && ok "NSOUND_VOL=0 -> silent (rms $r)" || ko "vol 0 rms $r"
printf 'NSOUND_PROFILE=3\nNSOUND_VOL=70\nOTHER=1\n' > "$T/set.conf"
NS_SETTINGS="$T/set.conf" "$T/fake_engine_synth" render demo "$T/sp.wav" 2> "$T/sp.txt"
grep -q "profile 3" "$T/sp.txt" && ok "settings file read (NSOUND_PROFILE=3)" || ko "settings: $(head -1 "$T/sp.txt")"
FEED="$T/fast.json"; ST="$T/st.json"
feed_loop(){ i=0; while [ -f "$T/feed.on" ]; do i=$((i+1)); printf '{"T":%d,"spd":60.0,"lon":0.0,"tq":60.0,"mkw":30.0,"ap":70,"brk":0}\n' $((1000+i*100)) > "$FEED.t"; mv "$FEED.t" "$FEED"; sleep 0.1; done; }
touch "$T/feed.on"; feed_loop & FP=$!
printf 'NSOUND_PROFILE=1\nNSOUND_VOL=60\nNSOUND_IDLE_S=0\n' > "$T/live.conf"
NS_FAST="$FEED" NS_STATUS="$ST" NS_SETTINGS="$T/live.conf" "$T/fake_engine_synth" run > "$T/live.pcm" 2>/dev/null & SP=$!
sleep 3
s=$(cat "$ST" 2>/dev/null)
echo "$s" | grep -q '"st":"run"' && ok "live: following feed ($s)" || ko "live: $s"
kill -TERM $SP 2>/dev/null; wait $SP 2>/dev/null; rc=$?
rm -f "$T/feed.on"; wait $FP 2>/dev/null
[ $rc = 0 ] && grep -q '"st":"stopped"' "$ST" && ok "SIGTERM -> fade + exit 0, status stopped" || ko "live stop rc=$rc"
echo "synth: $P passed, $F failed"
[ $F = 0 ]
