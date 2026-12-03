#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# compose.sh — assemble ONE combo USB stick with the selected SCOURGE packages.
#
# Proven pattern (combo v3): each package ships its own installer as
# combo/<pkg>/stage.sh (+ restore.sh); the master run_stuff.sh runs the
# selected installers in a fixed dependency order — battery -> wifi -> tweaks
# -> wifi1b -> migrate — because each installer detects the current QML base
# and picks a matching variant.  A Wifi1b selection without wifi/migrate is
# the standalone layout and is marked combo/standalone.
# Restore runs in reverse. The failsafe's md5 gate re-runs the master script
# whenever its content (the MODE= line) changes.
#
# Usage:
#   compose.sh /path/to/mounted/stick [battery,wifi,tweaks]
#   (no package list = interactive prompt)
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
# Build the car daemons against musl when the cross toolchain is present: the host
# glibc on a rolling distro is built for x86-64-v3, and a -static binary carries
# those routines with it. The head unit is an Atom-class CPU and faults with SIGILL
# (exit 132) on the first v3 instruction, which is what killed every daemon.
MUSL_BIN="$HERE/../work/x86_64-linux-musl-cross/bin"
if [ -x "$MUSL_BIN/musl-gcc" ]; then
    PATH="$MUSL_BIN:$PATH"
    export PATH
fi
TARGET="${1:?usage: compose.sh /path/to/stick [pkg,pkg,...]}"
SELECTION="${2:-}"

# Battery builds into a private tree; clean it up no matter where a later
# step aborts.  Re-installed below once the staging tree exists.
trap '[ -z "${BATTERY_BUILD:-}" ] || rm -rf "$BATTERY_BUILD"' EXIT

[ -d "$TARGET" ] || { echo "not a directory: $TARGET" >&2; exit 1; }
[ "$TARGET" != "/" ] || { echo "refusing to deploy to /" >&2; exit 1; }

# Private AA input is an explicit build override; normal package outputs and order stay unchanged.
AA_PAYLOAD_OVERRIDE=""
if [ -n "${SCOURGE_AA_PAYLOAD_DIR:-}" ]; then
    AA_PAYLOAD_OVERRIDE=$(CDPATH= cd -- "$SCOURGE_AA_PAYLOAD_DIR" && pwd) || {
        echo "invalid SCOURGE_AA_PAYLOAD_DIR: $SCOURGE_AA_PAYLOAD_DIR" >&2; exit 1; }
    for required in payload manifest.md5 run_stuff.sh run_stuff_restore.sh; do
        [ -e "$AA_PAYLOAD_OVERRIDE/$required" ] || {
            echo "private AA payload is missing $required" >&2; exit 1; }
    done
fi
# --- package selection -----------------------------------------------------------
# Order = dependency order, and it is the INSTALL order, not the daemon start
# order.  It is derived from packages/common/components.sh, the one registry of
# components, their requirements and the home-screen blocks they own.  cand goes
# last: battery/wifi/tweaks replace the shared menu files with their own variant,
# and cand injects a block into the live file (docs/33).  The bus ownership that
# made cand-first tempting is a systemd ordering concern (cand.service before the
# battery/AA daemons), not a stick order.
AVAILABLE="battery wifi aa tweaks ambient fake-engine wifi1b migrate java cand launcher button-gate applauncher dmclient-gate"
DEFAULT_ORDER="battery wifi tweaks"
WIP_STAGES="button-gate applauncher dmclient-gate"

if [ -z "$SELECTION" ]; then
    echo "Which packages should go on the stick?"
    echo "  battery — Battery tile + preconditioning/charge-door daemon"
    echo "  wifi    — WiFi client / CarPlay AP / SSH (dropbear)"
    echo "  aa      — dormant Android Auto Bluetooth bootstrap (libaa_bootstrap.so)"
    echo "  tweaks  — night-mode fixes, auto-DST, OTA block, disclaimer, Reboot app"
    echo "  ambient — Ambience: ambient-light page/tile, reactive to music levels"
    echo "  fake-engine — parked engine sound (own synthesised loop, 127.0.0.1:8095)"
    echo "  wifi1b  — separate CarPlay AP/client app beside WiFi (or standalone)"
    echo "  migrate — one-way: remove WiFi, keep Battery/Tweaks and rebase Wifi1b"
    echo "  java    — headless Temurin 25 runtime for JAR apps/daemons (WIP, VM-validated, car-pending)"
    echo "  cand    — CAN bus owner: decodes the whole known I-CAN map, serves all pages (RX only, 127.0.0.1:8092)"
  echo "  launcher — the SCOURGE app hub: one carousel card, one tile per installed apps/<id>.app"
    echo "  [WIP, signatureless-update research — docs/08; VM-validated, car-pending]"
    echo "  button-gate   — AppScomoDM stubs + drive wrapper + watcher (tools/update-debug)"
    echo "  applauncher   — AppLauncher .sign stubs"
    echo "  dmclient-gate  — the REAL button gate (AppDMClient) + launcher prerequisite"
    printf 'comma-separated list (default: the three packages; Tweaks includes Reboot): '
    read -r SELECTION
    [ -n "$SELECTION" ] || SELECTION="$DEFAULT_ORDER"
fi

SELECTED=""
for pkg in $(echo "$SELECTION" | tr ',' ' '); do
    echo "$AVAILABLE" | grep -qw "$pkg" || {
        echo "unknown package: $pkg (available: $AVAILABLE)" >&2; exit 1; }
    [ -n "$SELECTED" ] && SELECTED="$SELECTED "
    SELECTED="$SELECTED$pkg"
done
# The install order comes from the component registry (common/components.sh), not
# from a hardcoded list: dependencies first, and the packages that inject a block
# into the live home screen last, so a whole-file menu swap cannot drop them.  A
# missing hard requirement stops the composition; a runtime-only one is a note.
. "$HERE/common/components.sh"
SELECTED=$(components_order $(echo "$SELECTION" | tr ',' ' ') | tr '\n' ' ')
SELECTED=${SELECTED% }
[ -n "$SELECTED" ] || { echo "empty selection" >&2; exit 1; }
_missing=$(components_missing $SELECTED)
[ -z "$_missing" ] || {
    echo "missing dependency:" >&2
    printf '  %s\n' $_missing >&2
    echo "add the package that provides it to the selection" >&2
    exit 1; }
_soft_missing=$(components_soft_missing $SELECTED)
[ -z "$_soft_missing" ] || {
    echo "note: these components need a capability this bundle does not carry (runtime dependency, unit must already have it):"
    printf '  %s\n' $_soft_missing; }

# A Wifi1b-only selection beside Battery/Tweaks is the standalone layout: it
# never reinstalls WiFi and has no one-way migration stage.  build_flat.sh
# requests this explicitly; an interactive selection gets the same treatment.
STANDALONE=0
case " $SELECTED " in
    *" wifi1b "*)
        case " $SELECTED " in
            *" wifi "*|*" migrate "*) ;;
            *) STANDALONE=1 ;;
        esac ;;
esac
if [ "${SCOURGE_STANDALONE:-0}" = 1 ]; then
    case " $SELECTED " in
        *" wifi "*|*" migrate "*)
            echo "standalone bundle must not include wifi or migrate" >&2; exit 1 ;;
    esac
    for required in battery tweaks wifi1b; do
        case " $SELECTED " in
            *" $required "*) ;;
            *) echo "standalone bundle requires $required" >&2; exit 1 ;;
        esac
    done
    STANDALONE=1
fi

# --- build each selected package -------------------------------------------------
if [ "${SCOURGE_SKIP_BUILD:-0}" != "1" ]; then
    for pkg in $SELECTED; do
        case "$pkg" in
        battery|wifi|aa|tweaks|wifi1b|migrate|ambient|fake-engine|java|cand|launcher)
            echo "== building package: $pkg"
            if [ "$pkg" = aa ] && [ -n "$AA_PAYLOAD_OVERRIDE" ]; then
                echo "== using private AA payload: $AA_PAYLOAD_OVERRIDE"
            elif [ "$pkg" = battery ]; then
                mkdir -p "$HERE/battery/out"
                BATTERY_BUILD=$(mktemp -d "$HERE/battery/out/compose.XXXXXX")
                sh "$HERE/battery/scripts/build_payload.sh" "$BATTERY_BUILD"
            elif [ "$pkg" = ambient ] || [ "$pkg" = fake-engine ] || [ "$pkg" = cand ] || [ "$pkg" = launcher ]; then
                rm -rf "$HERE/$pkg/out/usb"
                sh "$HERE/$pkg/scripts/build_payload.sh" "$HERE/$pkg/out/usb"
            else
                sh "$HERE/$pkg/scripts/build_payload.sh"
            fi || {
                echo "package build failed: $pkg" >&2; exit 1; } ;;
        *)  : ;;   # WIP gate stages stage from tools/update-debug below
        esac
    done
else
    echo "== SCOURGE_SKIP_BUILD=1 — using existing out/usb trees"
fi

# --- stage ----------------------------------------------------------------------
# Product path: never depend on a harness-specific temp directory.
STAGE=$(mktemp -d "${TMPDIR:-/tmp}/scourge_compose.XXXXXX")
trap 'rm -rf "$STAGE"; [ -z "${BATTERY_BUILD:-}" ] || rm -rf "$BATTERY_BUILD"' EXIT
mkdir -p "$STAGE/combo"
# Independently manifest the preflight helpers; verify them before sourcing
# on-car.  runtime_cleanup.sh is shared by the wrapper and the master so the
# cleanup policy has one implementation and one integrity gate.
cp "$HERE/common/install_io.sh" "$STAGE/combo/install_io.sh"
cp "$HERE/common/runtime_cleanup.sh" "$STAGE/combo/runtime_cleanup.sh"
cp "$HERE/common/boot_profile.sh" "$STAGE/combo/boot_profile.sh"
cp "$HERE/common/perf_snapshot.sh" "$STAGE/combo/perf_snapshot.sh"
RUNTIME_CLEANUP_MD5=$(md5sum "$STAGE/combo/runtime_cleanup.sh" | cut -d' ' -f1)
# The helpers are also verified by their own hashes baked into the master: the
# preflight manifest is a tiny file and this stick corrupts tiny files in combo/
# (seen 2026-11-22, twice), which failed the run before a single stage started.
INSTALL_IO_MD5=$(md5sum "$STAGE/combo/install_io.sh" | cut -d' ' -f1)

BOOT_PROFILE_MD5=$(md5sum "$STAGE/combo/boot_profile.sh" | cut -d' ' -f1)

# Minimal HTTP client: the unit has neither wget nor nc, so the installer could
# not drive the daemon API (every api_walk step said "no wget/nc").  Static,
# baseline ISA, next to the helpers it belongs with.
if [ -f "$HERE/../tools/httpreq.c" ]; then
    mkdir -p "$STAGE/combo/bin"
    _cc=$(command -v musl-gcc 2>/dev/null || echo cc)
    "$_cc" -O2 -static -march=x86-64 -o "$STAGE/combo/bin/httpreq" "$HERE/../tools/httpreq.c" 2>/dev/null || \
        echo "warning: httpreq not built" >&2
fi

# Audible fallback assets.  Start/done are short stage signals; ready-to-pull is
# a distinct 1.2 s continuous tone, generated into combo/bin and preflight-hashed.
# Keep the final tone clearly separate from stage success/failure beeps.
if command -v python3 >/dev/null 2>&1; then
    python3 - "$STAGE/combo/bin" <<'PY'
import struct, sys, math, os
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
def wav(path, freq, ms=150, rate=44100):
    n = int(rate * ms / 1000)
    data = b"".join(struct.pack("<h", int(12000 * math.sin(2 * math.pi * freq * i / rate))) for i in range(n))
    hdr = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16) + b"data" + struct.pack("<I", len(data))
    open(path, "wb").write(hdr + data)
wav(os.path.join(out, "beep-start.dat"), 1000)
wav(os.path.join(out, "beep-done.dat"), 1400)
wav(os.path.join(out, "beep-ready.dat"), 740, 1200)
PY
fi
if [ "$STANDALONE" = 1 ]; then
    printf 'standalone=1\nlayout=battery,tweaks,wifi1b\n' > "$STAGE/combo/standalone"
    STANDALONE_MD5=$(md5sum "$STAGE/combo/standalone" | cut -d' ' -f1)
else
    STANDALONE_MD5=""
fi
(
    cd "$STAGE" &&
    md5sum combo/install_io.sh combo/runtime_cleanup.sh combo/boot_profile.sh > combo/preflight.md5 &&
    if [ -f combo/bin/beep-ready.dat ]; then
        md5sum combo/bin/beep-ready.dat >> combo/preflight.md5
    fi &&
    { [ -z "$STANDALONE_MD5" ] || md5sum combo/standalone >> combo/preflight.md5; }
)
BUNDLE_LAYOUT=combo
[ "$STANDALONE" = 0 ] || BUNDLE_LAYOUT=standalone
# Only a bundle that installs or removes a radio owner may stop WiFi.  A
# battery,tweaks-only bundle must leave a working WiFi app alone.
#
# A SINGLE-package run must not stop the service it is about to restart either:
# on 2026-11-25 a "MODE=wifi" run stopped wifi-daemon in the preflight, then the
# wifi stage never ran (its digest gate refused), and the head unit was left with
# the radio down and no daemon - "restart does not bring it back", hours lost.
# With this only full/restore runs stop it up front; a single stage handles its
# own service, so a failed stage leaves the box exactly as it was.
STOPS_WIFI=0
case " $SELECTED " in
    *" wifi "*|*" wifi1b "*|*" migrate "*) STOPS_WIFI=1 ;;
esac

stage_pkg() {
    name="$1"
    if [ "$name" = aa ] && [ -n "$AA_PAYLOAD_OVERRIDE" ]; then
        src="$AA_PAYLOAD_OVERRIDE"
    else
        src="$HERE/$name/out/usb"
        [ -d "$src" ] || src="$HERE/$name/out/battery_usb"
    fi
    if [ "$name" = battery ] && [ -n "${BATTERY_BUILD:-}" ]; then src=$BATTERY_BUILD; fi
    dst="$STAGE/combo/$name"
    mkdir -p "$dst"
    cp -R "$src/payload" "$dst/"
    cp -R "$src/backup" "$dst/" 2>/dev/null || true
    mkdir -p "$dst/backup_current"
    cp -f "$src/manifest.md5" "$dst/"
    cp -f "$src/run_stuff.sh" "$dst/stage.sh"
    # The per-package manifest never covered stage.sh, so a stage corrupted on
    # the medium only showed up in the car as "cannot execute binary file" or a
    # digest-gate refusal.  Add it here: the host-side copy -> remount -> verify
    # then catches it before the stick leaves the desk (3rd corruption, 2026-11-23).
    ( cd "$dst" && md5sum stage.sh >> manifest.md5 )
    cp -f "$src/run_stuff_restore.sh" "$dst/restore.sh" 2>/dev/null || true
    # The launcher's card re-ensure step: the master runs it after the last stage,
    # so a whole-file menu variant swap cannot leave the hub without its card.
    if [ -f "$src/card.sh" ]; then
        cp -f "$src/card.sh" "$dst/card.sh"   # already covered by payload manifest.md5
    fi
    # Unchanged-stage skip data (see the master's stage_skippable) allows a
    # rebuilt bundle to leave already-installed packages untouched.
    for extra in skip.map skip.services; do
        [ ! -f "$HERE/$name/$extra" ] || cp -f "$HERE/$name/$extra" "$dst/$extra"
    done
    (cd "$dst" && md5sum -c manifest.md5 >/dev/null) || exit 1
    if [ "$name" = aa ] && [ -n "$AA_PAYLOAD_OVERRIDE" ]; then
        for marker in aa_arm aa_aasdk_compat aa_select; do
            [ ! -f "$src/$marker" ] || cp -f "$src/$marker" "$STAGE/$marker"
        done
    fi
    if [ "$name" = tweaks ]; then
        # The layout check wanted one specific variant, which only exists when the
        # base matrix was generated for that combination. Check the richest
        # Advanced variant the payload actually carries; skip when it carries none.
        # The check asserts the placement bindings of the Battery/WiFi/Tweaks
        # tiles, so it only means anything on a variant that carries all three;
        # a stock/wifi-only variant has no tweaksTile to check.
        layout_sample=""
        for prefer in battery_tile_wifi hello_battery_tile_wifi; do
            cand="$dst/payload/qml/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.$prefer.qml"
            [ -f "$cand" ] && { layout_sample="$cand"; break; }
        done
        if [ -n "$layout_sample" ]; then
            python3 "$HERE/common/check_layout.py" "$layout_sample"
        else
            echo "  (no Advanced variant in the tweaks payload - layout check skipped)"
        fi
    fi
}

stage_wip() {
    # WIP signatureless-update stages (docs/08): staged from tools/update-debug.
    name="$1"
    src="$HERE/../tools/update-debug"
    dst="$STAGE/combo/$name"
    mkdir -p "$dst"
    case "$name" in
    button-gate)   deploy="$src/button_gate.sh" ;;
    applauncher)   deploy="$src/applauncher_sigstub.sh"
                   cp -f "$src/applauncher_sigstub_restore.sh" "$dst/restore.sh"
                   cp -f "$src/applauncher_sigstub_diag.sh" "$dst/diag.sh" ;;
    dmclient-gate) deploy="$src/dmclient_gate.sh" ;;
    esac
    cp -f "$deploy" "$dst/stage.sh"
    # The gate deployers need the patched wrapper container next to them.
    wrapper="$HERE/../out/AppUpgrade.patched.te2"
    if [ -f "$wrapper" ]; then
        cp -f "$wrapper" "$dst/AppUpgrade.patched.te2"
    else
        echo "WARNING: $dst is missing AppUpgrade.patched.te2 —" >&2
        echo "  run scripts/07_build_patched_usb_appupgrade.sh first" >&2
    fi
}

for pkg in $SELECTED; do
    case "$pkg" in
    battery|wifi|aa|tweaks|wifi1b|migrate|ambient|fake-engine|java|cand|launcher) stage_pkg "$pkg" ;;
    *) stage_wip "$pkg" ;;
    esac
done

# --- master run_stuff.sh (MODE= pattern) -------------------------------------------
ORDER=$(echo "$SELECTED" | tr ' ' ',')
ORDER_SPACES="$SELECTED"

# Digest of every staged installer/manifest/helper. The loader re-runs the
# master script when its bytes change, so a same-selection rebuild with
# different package payloads still triggers an install on the next plug-in.
PAYLOAD_ID=$(cd "$STAGE" && find combo -type f \( -name manifest.md5 -o -name stage.sh -o -name restore.sh \
    -o -name runtime_cleanup.sh -o -name standalone -o -name boot_profile.sh -o -name beep-ready.dat \) -print0 \
    | LC_ALL=C sort -z | xargs -0 md5sum | md5sum | cut -c1-16)

# Per-installer digests, baked into the master.  The per-package manifest
# cannot protect an installer whose own bytes (or the manifest itself) came
# back corrupt from the medium: on 2026-11-23 combo/battery/stage.sh arrived as
# binary garbage after a sync that verified clean, and the run died inside the
# install with "cannot execute binary file" (rc=126).  With the digests in this
# file a corrupt installer is refused before it runs.
STAGE_DIGESTS=$(cd "$STAGE" && for _f in combo/*/stage.sh combo/*/restore.sh; do
    [ -f "$_f" ] || continue
    printf '%s %s\n' "$(md5sum "$_f" | cut -d' ' -f1)" "$_f"
done)

# Render the runtime master from a plain shell template. Runtime shell variables are
# literal in the template; only explicit @@TOKENS@@ are replaced here.
COMBO_MASTER_ORDER="$ORDER" \
COMBO_MASTER_ORDER_SPACES="$ORDER_SPACES" \
COMBO_MASTER_PAYLOAD_ID="$PAYLOAD_ID" \
COMBO_MASTER_BUNDLE_LAYOUT="$BUNDLE_LAYOUT" \
COMBO_MASTER_STOPS_WIFI="$STOPS_WIFI" \
COMBO_MASTER_RUNTIME_CLEANUP_MD5="$RUNTIME_CLEANUP_MD5" \
COMBO_MASTER_INSTALL_IO_MD5="$INSTALL_IO_MD5" \
COMBO_MASTER_BOOT_PROFILE_MD5="$BOOT_PROFILE_MD5" \
COMBO_MASTER_STANDALONE_MD5="$STANDALONE_MD5" \
COMBO_MASTER_STAGE_DIGESTS="$STAGE_DIGESTS" \
python3 - "$HERE/common/combo_master.sh.in" "$STAGE/run_stuff.sh" <<'PY'
import os
import re
import sys
from pathlib import Path

source = Path(sys.argv[1]).read_text(encoding="utf-8")
target = Path(sys.argv[2])
values = {
    "@@ORDER_COMMA@@": os.environ["COMBO_MASTER_ORDER"],
    "@@ORDER_SPACES@@": os.environ["COMBO_MASTER_ORDER_SPACES"],
    "@@PAYLOAD_ID@@": os.environ["COMBO_MASTER_PAYLOAD_ID"],
    "@@BUNDLE_LAYOUT@@": os.environ["COMBO_MASTER_BUNDLE_LAYOUT"],
    "@@STOPS_WIFI@@": os.environ["COMBO_MASTER_STOPS_WIFI"],
    "@@RUNTIME_CLEANUP_MD5@@": os.environ["COMBO_MASTER_RUNTIME_CLEANUP_MD5"],
    "@@INSTALL_IO_MD5@@": os.environ["COMBO_MASTER_INSTALL_IO_MD5"],
    "@@BOOT_PROFILE_MD5@@": os.environ["COMBO_MASTER_BOOT_PROFILE_MD5"],
    "@@STANDALONE_MD5@@": os.environ["COMBO_MASTER_STANDALONE_MD5"],
    "@@STAGE_DIGESTS@@": os.environ["COMBO_MASTER_STAGE_DIGESTS"],
}
for token, value in values.items():
    if token not in source:
        raise SystemExit(f"missing runtime template token: {token}")
    source = source.replace(token, value)
leftovers = re.findall(r"@@[A-Z0-9_]+@@", source)
if leftovers:
    raise SystemExit(f"unresolved runtime template tokens: {leftovers}")
target.write_text(source, encoding="utf-8")
target.chmod(0o755)
PY

cp -f "$HERE/../payload/run_stuff.sample.sh" "$STAGE/run_stuff.sample.sh" 2>/dev/null || true
{
cat <<EOF
SCOURGE combo stick
===================
Packages: $ORDER
Bundle layout: $BUNDLE_LAYOUT

SCOURGE — The SCOURGE Project contributors (AGPL-3.0-or-later, with the
attribution terms in the project LICENSE). Firmware: Ioniq 5 Gen5W_L 260128.

1. Copy the CONTENTS of this directory to the root of a FAT/exFAT stick.
2. Plug it into the head unit; the failsafe runs run_stuff.sh as root
   within ~8 s. The preflight stops this bundle's own radio daemons itself;
   do not turn WiFi off manually.
3. One beep marks the start; five short beeps mark the end of the run, even if
   a stage failed. Check run_stuff_result.txt for success/failure; diagnostics
   are finalized before the five-beep completion signal.
4. To restore: write "restore" into a file named MODE at the stick root, replug,
   wait ~20 s.
5. To re-run a single package: write its name into MODE, replug.
6. To install or update only some packages, put their names in the MODE file at
   the stick root, comma or space separated: "wifi,tweaks".  The packages left
   out are not run at all - no reinstall, no deletion.  Every menu install keeps
   the home-screen files already on the unit when they own a block this bundle
   cannot re-inject (the SCOURGE launcher card, the ambient and the engine-sound
   tiles), so nothing disappears from the grid; run_stuff_result.txt reports it
   as menus=0|1 menus_reason=... menus_dropped=....  Drop a file named force_menu
   next to MODE to install the bundle's own menus anyway.

Stick flags (drop the file at the root to change one run):
  no_ui_restart  skip the AppHomeScreen restart - honoured only when the QML
                 payload is unchanged, so a new page still goes live
  aa_probe / aa_probe_full  one-shot AA probe; aa_probe_full adds the maps sweep
  boot_profile_full          opt in to the slower full boot/journal/systemd report
  force_boot_profile         rerun the full report even if this boot already has one
  perf_snapshot or perf_sample_s  opt in to the CPU/memory snapshot
  (regular installs keep the light boot snapshot and focused UI diagnostic)
  (the daemon API walk was removed on 2026-11-25: ~100 s of sleeps, drive the API from the UI instead)
  AA route probe: after install, remove the USB and start AA; over SSH run
    ssh car@<head-unit-ip> -p 2222 'sh /rw_data/wifi/bin/aa_route_probe.sh'
    It captures filtered D-Bus route headers for 12 s and saves aa_route_probe.txt.
  bt_tap_run     attach the LD_PRELOAD HCI tap to vbtd: the HCI stream goes to
                 /rw_data/bt/tap.bin, BUT Bluetooth is stopped for the run
                 (no hands-free, no phone audio, no BT CarPlay), and the tap
                 only records what happens while it runs - the phone has to
                 pair/connect during the run or the dump says nothing

EOF
if [ "$STANDALONE" = 1 ]; then
cat <<'EOF'
Standalone layout: this bundle installs Battery, Tweaks/Reboot and Wifi1b.
It does NOT install or reinstall the WiFi app and has NO migration stage.
Wifi1b installs beside an existing WiFi app, or on the no-WiFi
Battery/Tweaks base (the canonical standalone layout).
EOF
cat <<'EOF'
Optional inputs: iphone_wifi.txt (or wifi.txt) and authorized_keys at the
stick ROOT. They are imported without activating WLAN, a mode or SSH.
Wifi1b SSH: user wifi1b, UID 0, key-only, configured port (default 2224),
bind-all. This is a deliberate product default account and is NOT
car-validated. Owner keys already present in /rw_data/wifi1b are preserved
unless replaced here.

BlueLink/Pi networking:
- While rmnet_usb0/rmnet_usb1 has an IPv4 address, Wifi1b installs no WiFi
  default route. WiFi remains an SSH-only link; the modem default and the
  vendor per-server host routes stay authoritative.
- A stale V21 `route replace default via wlan0` is removed on client start.
  A 30 s audit restores/removes the bounded proto-66 fallback as modem data
  appears/disappears. Routes on other interfaces are never touched.
- The Orange Pi ECM link is usb0 at 10.55.0.2/24 with no default route. SSH
  follows the configured port and stays available over usb0 when WiFi is
  switched Off. ConnMan is kept off usb0/rmnet_usb0..7.
EOF
else
cat <<'EOF'
WiFi note: put your wifi.txt and authorized_keys at the stick ROOT before
the first install; the WiFi installer imports them. Remove them afterwards.
Default SSH: car@<head-unit-ip> -p 2222, password 'electric' — CHANGE IT.
EOF
fi
cat <<'EOF'

WIP gate stages (if selected — button-gate / applauncher / dmclient-gate):
these are the signatureless-update research deployers (docs/08 of the
repo). They patch the updater's signature gates in place, need
AppUpgrade.patched.te2 next to them, require a REBOOT afterwards, and are
VM-validated but not yet car-validated. REVERT markers restore stock bytes.

This whole branch is work in progress: offline-tested, not car-validated.
Keep the stick private: it can contain owner credentials and private
WiFi/QML snapshots.
EOF
} > "$STAGE/README.txt"

echo "== deploying to $TARGET"
# The target may already hold a previous bundle; leaving its combo/ around
# let stale files (e.g. renamed .wav -> .dat payloads) survive to the stick and
# the HU media player kept playing them (2026-11-24).  Clean only combo/ -
# root files like ota_package.tar and the ssh markers belong to the owner.
rm -rf "$TARGET/combo"
cp -R "$STAGE"/. "$TARGET"/
[ -z "${BATTERY_BUILD:-}" ] || rm -rf "$BATTERY_BUILD"
sync
echo "DONE. Stick contents:"
ls -la "$TARGET"
