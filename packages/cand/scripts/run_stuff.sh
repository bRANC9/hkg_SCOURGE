#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# CAND_REV=1 — CAN bus owner for Ioniq 5 Gen5W (260128).
#
# Installs /rw_data/cand/cand and cand.service (127.0.0.1:8092, RX only) plus
# the shared SCanModel.qml client the pages import.  It decodes the whole
# known I-CAN map and names every other id it sees, so a page asks for
# "batt.min_temp_c" instead of re-deriving a byte offset.
set -u
PATH=${CAND_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}
USB_DIR=${USB_DIR:-/media/usb}
PAYLOAD="$USB_DIR/payload"
RW_DIR=${CAND_RW_DIR:-/rw_data/cand}
SERVICE=${CAND_SERVICE:-/etc/systemd/system/cand.service}
LOG="$RW_DIR/install.log"
OUT="$USB_DIR/run_stuff_result.txt"
mkdir -p "$RW_DIR" 2>/dev/null || true
: > "$LOG" 2>/dev/null
log(){ echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
fail(){ echo "status=FAIL reason=$1" >> "$OUT"; echo "FAIL: $1" >> "$LOG"; exit 1; }

[ -f "$PAYLOAD/bin/cand" ] || fail missing_daemon
[ -f "$PAYLOAD/systemd/cand.service" ] || fail missing_service
( cd "$USB_DIR" && md5sum -c manifest.md5 >/dev/null 2>&1 ) || fail manifest

cp -f "$PAYLOAD/bin/cand" "$RW_DIR/cand" || fail daemon_copy
chmod 755 "$RW_DIR/cand" 2>/dev/null || true

# Everything below writes to the read-only rootfs; install_io.sh owns the
# remount/verify/restore contract the other packages use.
[ -f "$PAYLOAD/lib/install_io.sh" ] || fail io_helper_missing
. "$PAYLOAD/lib/install_io.sh"
io_init || fail io_init
trap 'io_restore_root || true' EXIT
io_settle_root || fail root_read_only
io_copy "$PAYLOAD/systemd/cand.service" "$SERVICE" || fail service_copy

# --- QML: the monitor page + tile + the shared CAN client ---------------------
# Model A (docs/ui/deployment-modes.md): tile in the grid, full-screen overlay
# appended to the Advanced file.  The page is read-only, so a bad injection can
# only show wrong numbers, never send anything.
QML_ROOT=${CAND_QML_ROOT:-/app/share/AppHomeScreen}
QML_DIR="$QML_ROOT/qml_eco3.0"
ASSET_DIR="$QML_ROOT/cand"
mkdir -p "$ASSET_DIR" || fail asset_mkdir
for _a in "$PAYLOAD/assets/cand/"*; do
    [ -f "$_a" ] || continue
    io_asset "$_a" "$ASSET_DIR/$(basename "$_a")" || fail "asset_copy:$(basename "$_a")"
done
chmod 644 "$ASSET_DIR/"* 2>/dev/null || true
ADV="HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
NEW_FILES="HomeScreen/CanPage.qml HomeScreen/ScourgeAppsPage.qml HomeScreen/ScourgeAppsRegistry.qml component/CanTile.qml component/SCanModel.qml"
# The injector writes the LIVE Advanced file, so it is the one step in this
# stage that must survive a root that flips back to read-only underneath us:
# the vendor firmware remounts / ro on its own schedule (the same boot-time
# race io_copy retries for).  CAND_INJECT is a test hook; the payload copy is
# the real path.
INJECT=${CAND_INJECT:-$PAYLOAD/lib/qml_inject.sh}
CARD_PATCHER=${CAND_CARD_PATCHER:-$PAYLOAD/lib/card_page.sh}
qml_state=absent

# Count how many times a marker appears: one tile block per grid page shares a
# marker, so "did this attempt change anything" is a count, not a presence test.
cand_marker_count() {
    _n=$(grep -c "$1" "$2" 2>/dev/null || true)
      case "$_n" in ''|*[!0-9]*) _n=0 ;; esac
    echo "$_n"
}

# One injection attempt with the rw guarantee the injector itself lacks.
# The injector replaces the file atomically (temp + write_atomic + read-back)
# and restores its own backup on failure, so a retry can never duplicate a
# block - and the count check below proves it did not.
cand_inject() {
    _marker=$1
    shift
    _before=$(cand_marker_count "$_marker" "$_cur")
    _try=0
    while [ "$_try" -lt 3 ]; do
        _try=$((_try + 1))
        io_ensure_rw >> "$LOG" 2>&1 || true
        # QML_INJECT_IO_LIB lets the injector's own ensure_writable() find the
          # helper: without it the injector has no rw guarantee of its own (its
          # search paths are /rw_data/combo|*/lib, not this stick's payload).
          LOG="$LOG" QML_INJECT_IO_LIB="$PAYLOAD/lib/install_io.sh" \
          sh "$INJECT" "$@" >> "$LOG" 2>&1 || \
            log "qml: injector exited non-zero for $_marker (attempt $_try)"
          # The injector replaces the file atomically and restores its backup on
          # failure, so the live file is never half-written; what decides success
          # here is whether the marker actually landed.
          _after=$(cand_marker_count "$_marker" "$_cur")
        if [ "$_after" -gt "$_before" ]; then
            return 0
          fi
          log "qml: $_marker still absent after attempt $_try (root went read-only?)"
        sleep 1
      done
    return 1
  }

launcher_owned=0
if [ "${SCOURGE_LAUNCHER_IN_BUNDLE:-0}" = 1 ]; then
    # The launcher package is part of this bundle: it installs the hub files and its
    # own card after the stages.  Adding the cand-era card here would send the
    # launcher's card step into its migration path (and fail), so stand down.
    launcher_owned=1
    log "launcher: launcher stage present in this bundle; installing only the CAN page and tile"
elif [ -f "$QML_DIR/$ADV" ] && grep -q "SCOURGE_LAUNCHER_CARD_260128" "$QML_DIR/$ADV" 2>/dev/null; then
    launcher_owned=1
    log "launcher: the SCOURGE launcher owns the app hub; installing only the CAN page and tile"
fi

if [ -d "$QML_DIR" ]; then
    qml_state=files
    # Fail closed on a payload that is missing any of the three: a half-copied
    # page is an AppHomeScreen that cannot resolve CanTile and dies.
    io_mkdir "$QML_DIR/HomeScreen" || fail qml_mkdir_homescreen
      for _f in $NEW_FILES; do
          case "$_f" in
                HomeScreen/ScourgeApps*)
                    # The launcher package owns these; a second copy would replace
                    # the manifest-driven registry with a stale hardcoded one.
                  [ "$launcher_owned" = 1 ] && continue ;;
          esac
          _src="$PAYLOAD/qml/AppHomeScreen/qml_eco3.0/$_f"
          [ -f "$_src" ] || fail "missing_qml:$_f"
          io_copy "$_src" "$QML_DIR/$_f" || fail "qml_copy:$_f"
      done
    # One copy of the shared component set (STheme/SButton/SCard/SLabel/
    # SStatusLine) lands in the same component/ directory: the payload carries
    # it via packages/common/qml_shared.sh, so no divergent copy can ship.
    # Fail closed: CanTile resolves STheme/SLabel, SCanModel is the client - a
    # half-copied set is a tile that never appears, with nothing on screen and
    # nothing in the UI to explain it.
    for _c in "$PAYLOAD"/qml/AppHomeScreen/qml_eco3.0/component/*.qml; do
        [ -f "$_c" ] || continue
        io_copy "$_c" "$QML_DIR/component/$(basename "$_c")" \
            || fail "qml_component_copy:$(basename "$_c")"
    done

    # The injected blocks name CanPage/CanTile, and those resolve against the
    # shared STheme/SLabel/SButton set: a missing file is not cosmetic.
    # AppHomeScreen loads the block, cannot resolve the type, and the tile
    # silently never appears - nothing on screen, nothing to explain it.  Checked
    # BEFORE the live file is touched, so a bad install can never leave a
    # reference to a type that does not exist.
    ca_missing=""
    for _need in HomeScreen/CanPage.qml HomeScreen/ScourgeAppsPage.qml \
                 HomeScreen/ScourgeAppsRegistry.qml component/CanTile.qml \
                 component/SCanModel.qml component/STheme.qml \
                 component/SLabel.qml component/SButton.qml component/SCard.qml \
                 component/SStatusLine.qml; do
        [ -f "$QML_DIR/$_need" ] || ca_missing="$ca_missing $_need"
    done
    if [ -n "$ca_missing" ]; then
        log "qml: MISSING before injection:$ca_missing"
        fail "qml_files_missing:$ca_missing"
    fi

    _cur="$QML_DIR/$ADV"
    if [ -f "$_cur" ] && [ ! -f "$INJECT" ]; then
        log "qml: injector missing ($INJECT); the page cannot be installed"
        qml_state=no_injector
    fi
    if [ "${SCOURGE_FACTORY_TILES:-0}" != 1 ]; then
        log "qml: factory tile skipped (launcher-only entry point)"
        qml_state="launcher-only"
        if [ -f "$PAYLOAD/lib/apps.sh" ]; then
            . "$PAYLOAD/lib/apps.sh"
            if apps_install_bundle "$PAYLOAD/qml/AppHomeScreen/qml_eco3.0" "$QML_DIR"; then
                log "apps: launcher catalog regenerated ($app_bundle_registered registered, $app_registry_count listed)"
            else
                log "WARNING: launcher catalog regeneration failed"
            fi
        fi
    elif [ -f "$_cur" ] && [ -f "$INJECT" ]; then
        # Restore point before the first injection, with the shared retention
        # rule (packages/common/install_io.sh).
        io_backup_begin "$RW_DIR/backup" || fail backup_alloc
        BACKUP_HU="$IO_BACKUP_DIR"
        mkdir -p "$BACKUP_HU/HomeScreen" 2>/dev/null || fail backup_mkdir
        io_copy "$_cur" "$BACKUP_HU/$ADV" || fail backup_copy
        io_backup_ensure_latest "$RW_DIR/backup" "$BACKUP_HU" || true
        log "HU backup: $BACKUP_HU"

        if grep -q "CAND_PAGE_260128" "$_cur" 2>/dev/null; then
            qml_state=already
            log "qml: already injected"
        else
            ca_slot=0
            _max=$(grep -o 'firstEmptySlot([0-9][0-9]*)' "$_cur" 2>/dev/null \
                   | tr -dc '0-9\n' | sort -n | tail -n 1)
            case "$_max" in ''|*[!0-9]*) ca_slot=0 ;; *) ca_slot=$((_max + 1)) ;; esac
            # The allocator is firstEmptySlot(N) = "the N-th FREE cell across the
            # grid pages", and the Advanced home has exactly three grid pages
            # (AllMenuPage1..3Display; totalPagesNormalMode is C++-owned).  There
            # is no fourth page and none appears by itself: when the free cells run
            # out the allocator returns null and every custom tile hides itself
            # (docs/ui/ux-patterns.md: "a full grid degrades to hidden, not
            # overlapping").  So this number is a capacity assumption, not a
            # formality - log it next to the number of custom tiles already placed.
            ca_placed=$(grep -o 'firstEmptySlot([0-9][0-9]*)' "$_cur" 2>/dev/null | sort -u | wc -l | tr -d ' ')
            log "qml: ord=$ca_slot placed=$ca_placed (needs $((ca_slot + 1)) free cell(s) on the 3 grid pages)"
            ca_pages=0
            ca_failed=0
            if grep -q 'function firstEmptySlot' "$_cur" 2>/dev/null; then
                for _p in 1 2 3; do
                    _menu=menuPage
                    [ "$_p" = 2 ] && _menu=menuPage2
                    [ "$_p" = 3 ] && _menu=menuPage3
                    grep -q "id: $_menu" "$_cur" 2>/dev/null || continue
                    sed -e "s/@PAGE0@/$((_p - 1))/g" -e "s/@PAGE@/$_p/g" \
                        -e "s/@MENU@/$_menu/g" -e "s/@ORD@/$ca_slot/g" \
                        "$PAYLOAD/qml/CanTile.instance.qml" > "$RW_DIR/tile.block.$_p.qml" 2>/dev/null \
                        || { log "qml: cannot stage tile block $_menu"; continue; }
                    if cand_inject CAND_TILE_260128 --file "$_cur" --anchor "$_menu" \
                        --backup-dir "$RW_DIR/qml-backup" \
                        --block "$RW_DIR/tile.block.$_p.qml"; then
                        ca_pages=$((ca_pages + 1))
                    else
                        ca_failed=$((ca_failed + 1))
                        log "qml: tile block for $_menu failed"
                    fi
                done
            fi
            # A failed append means the tile points at nothing: the stage fails
            # instead of reporting OK with a dead tile (AGENTS.md: a failed gate
            # is a stop).
            if cand_inject CAND_PAGE_260128 --file "$_cur" --append \
                --backup-dir "$RW_DIR/qml-backup" \
                --block "$PAYLOAD/qml/CanPage.instance.qml"; then
                qml_state="pages=$ca_pages slot=$ca_slot"
                [ "$ca_failed" = 0 ] || qml_state="$qml_state tiles_failed=$ca_failed"
                log "qml: page injected on $ca_pages tile(s), failures=$ca_failed"
            else
                qml_state=page_failed
                fail qml_page_injection_failed
            fi

# The launcher lists this app from a manifest (docs/33): no menu-file tile needed.
          if [ -f "$PAYLOAD/lib/apps.sh" ]; then
              . "$PAYLOAD/lib/apps.sh"
              if apps_install_bundle "$PAYLOAD/qml/AppHomeScreen/qml_eco3.0" "$QML_DIR"; then
                  log "apps: launcher catalog regenerated ($app_bundle_registered registered, $app_registry_count listed)"
              else
                  log "WARNING: launcher catalog regeneration failed"
              fi
          fi

          qml_state="$qml_state files=ok"

            # --- give the monitor a page of its own (capacity the installer adds) --
            # A tile needs a free grid cell and the home has only three grid pages;
            # if they are full the tile hides itself.  This patch therefore adds a
            # carousel page (mode B, docs/ui/deployment-modes.md), which needs no
            # cell.  Opt out with a "no_card" file at the stick root.
            card_state=off
            [ "$launcher_owned" = 1 ] && card_state=external
            if [ "$launcher_owned" = 1 ]; then
                card_state=external
                log "card: the SCOURGE launcher provides the carousel page"
            elif [ -f "$USB_DIR/no_card" ]; then
                card_state=skipped
                log "card: no_card marker on the stick, not adding a page"
            elif [ ! -f "$CARD_PATCHER" ]; then
                card_state=no_patcher
                log "card: patcher missing ($CARD_PATCHER)"
            else
                card_state=failed
                _ctry=0
                while [ "$_ctry" -lt 3 ]; do
                    _ctry=$((_ctry + 1))
                    io_ensure_rw >> "$LOG" 2>&1 || true
                    LOG="$LOG" QML_INJECT_IO_LIB="$PAYLOAD/lib/install_io.sh" \
                        sh "$CARD_PATCHER" --file "$_cur" \
                            --backup-dir "$RW_DIR/qml-backup" \
                            --block "$PAYLOAD/qml/CanCard.instance.qml" >> "$LOG" 2>&1
                    _crc=$?
                    if [ "$_crc" = 0 ]; then
                        grep -q "SCOURGE_APPS_CAROUSEL_260128" "$_cur" 2>/dev/null \
                            && { card_state=added; break; }
                        card_state=already
                        break
                    fi
                    if [ "$_crc" = 4 ]; then
                        # anchors do not match this firmware's home file: refuse
                        # (nothing was written) and keep the tile as the entry point
                        card_state=unavailable
                        log "card: anchors missing in $_cur (rc=$_crc); page not added"
                        break
                    fi
                    log "card: patch attempt $_ctry failed (rc=$_crc)"
                    sleep 1
                done
                log "card: $card_state"
            fi
        fi
        # A stale QML cache keeps rendering the old home screen.
        rm -rf /root/.cache/AppHomeScreen /root/.cache/qtshadercache \
               /tmp/qmlcache /tmp/qt-qml-cache 2>/dev/null || true
    fi
fi

systemctl daemon-reload >/dev/null 2>&1 || true
systemctl enable cand.service >/dev/null 2>&1 || true
systemctl restart cand.service >/dev/null 2>&1 || true
sleep 1
iface=running
curl -s -m 2 http://127.0.0.1:8092/status >> "$LOG" 2>/dev/null || \
    { iface=no_http; log "status: cand did not answer /status"; }

# --- UI restart -------------------------------------------------------------
# The tile and the overlay are injected into the LIVE Advanced file, so they only
# appear when AppHomeScreen reloads.  In a combo run the master restarts the UI
# once at the end (SCOURGE_DEFER_UI_RESTART=1); running this stage alone used to
# write "ui=restart-required" and leave the page invisible until a reboot.
# Declared before the branch on purpose: the stage runs under set -u, and a
# variable that only exists in the non-deferred path kills it (the combo's
# deferred run then reports status=missing).
ui_restart="not-attempted"
case "$qml_state" in
    pages=*|files) _qml_touched=1 ;;
    *) _qml_touched=0 ;;
esac
if [ "$_qml_touched" = 0 ]; then
    ui_restart="skipped (no qml change)"
elif [ "${SCOURGE_DEFER_UI_RESTART:-0}" = "1" ]; then
    ui_restart="deferred"
else
    launcher_pid=""
    for p in /proc/[0-9]*; do
        [ -r "$p/comm" ] || continue
        if [ "$(cat "$p/comm" 2>/dev/null)" = "AppLauncher" ]; then
            launcher_pid="${p#/proc/}"
            break
        fi
    done
    if [ -n "$launcher_pid" ] && [ -r "/proc/$launcher_pid/environ" ]; then
        for var in DBUS_SESSION_BUS_ADDRESS XDG_RUNTIME_DIR WAYLAND_DISPLAY QT_QPA_PLATFORM; do
            val=$(tr '\0' '\n' < "/proc/$launcher_pid/environ" 2>/dev/null | grep "^$var=" | head -n 1 | cut -d= -f2-)
            [ -n "$val" ] && export "$var=$val"
        done
    fi
    ui_restart="launch-failed"
    if command -v dbus-send >/dev/null 2>&1; then
        dbus-send --session --type=method_call --dest=com.lge.avn.applauncher /Request \
            com.lge.avn.applauncher.request.terminate int32:11 >> "$LOG" 2>&1 || true
        sleep 2
        for i in 1 2 3; do
            if dbus-send --session --type=method_call --dest=com.lge.avn.applauncher /Request \
                com.lge.avn.applauncher.request.launch int32:11 \
                string:AppHomeScreen string:/app/bin/AppHomeScreen >> "$LOG" 2>&1; then
                ui_restart="ok"
                break
            fi
            sleep 2
        done
    else
        ui_restart="no-dbus-send"
    fi
    if [ "$ui_restart" != "ok" ]; then
        for p in /proc/[0-9]*; do
            [ -r "$p/comm" ] || continue
            if [ "$(cat "$p/comm" 2>/dev/null)" = "AppHomeScreen" ]; then
                kill -TERM "${p#/proc/}" 2>/dev/null || true
            fi
        done
        ui_restart="$ui_restart (kill fallback; reboot if the UI does not return)"
    fi
fi
log "ui_restart=$ui_restart"

{
  echo "CAND_PAYLOAD"
  echo "time=$(date -u 2>/dev/null)"
  echo "usb=$USB_DIR"
  echo "status=OK daemon=$RW_DIR/cand service=cand.service port=8092 qml=$qml_state ord=${ca_slot:-?} card=${card_state:-?} apps=scrollable http=$iface root=${IO_ORIGINAL_OPTIONS:-?}"
  # A tile only shows on a grid that still has a free cell; with all three pages
  # full it hides itself instead of overlapping a stock app.  Say it out loud so
  # nobody hunts a "missing icon" that is a capacity fact.
  echo "tile=needs $((${ca_slot:-0} + 1)) free grid cell(s); 3 pages max, no page is created automatically"
  echo "ui_restart=$ui_restart"
  echo "hint=curl -s http://127.0.0.1:8092/can; curl -s http://127.0.0.1:8092/can/ids?unknown=1"
} > "$OUT"
echo "status=OK" >> "$LOG"
exit 0
