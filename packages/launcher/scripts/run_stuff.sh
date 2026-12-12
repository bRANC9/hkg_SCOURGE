#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# LAUNCHER_REV=1 - the SCOURGE launcher: one carousel card, one tile per app.
#
# Installs the hub page (ScourgeAppsPage + ScourgeAppsRegistry + STile), registers
# the app manifests this bundle carries, regenerates the installed-app catalog from
# every apps/*.app found on the unit, and gives the hub one carousel page.
#
# Tile management belongs to the launcher: an app package ships a page and a
# manifest, and never touches the OEM menu file for a tile.  That is what retires
# the 2026-12-02 failure - a wifi/tweaks variant swap could not delete a page
# entry that is not in the menu file at all.
set -u
PATH=${LAUNCHER_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}
USB_DIR=${USB_DIR:-/media/usb}
PAYLOAD="$USB_DIR/payload"
RW_DIR=${LAUNCHER_RW_DIR:-/rw_data/launcher}
LOG="$RW_DIR/install.log"
OUT="$USB_DIR/run_stuff_result.txt"
mkdir -p "$RW_DIR" 2>/dev/null || true
: > "$LOG" 2>/dev/null
log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
result() { : > "$OUT"; printf '%s ' "$@" >> "$OUT"; printf '\n' >> "$OUT"; }
fail() { echo "status=FAIL reason=$1" >> "$OUT"; echo "FAIL: $1" >> "$LOG"; exit 1; }

[ -f "$PAYLOAD/lib/install_io.sh" ] || fail io_helper_missing
. "$PAYLOAD/lib/install_io.sh"
[ -f "$PAYLOAD/lib/apps.sh" ] || fail apps_helper_missing
. "$PAYLOAD/lib/apps.sh"
[ -f "$PAYLOAD/lib/components.sh" ] || fail component_registry_missing
. "$PAYLOAD/lib/components.sh"
[ -f "$PAYLOAD/../manifest.md5" ] || [ -f "$USB_DIR/manifest.md5" ] || fail manifest_missing
( cd "$USB_DIR" && md5sum -c manifest.md5 >/dev/null 2>&1 ) || fail manifest

QML_ROOT=${LAUNCHER_QML_ROOT:-/app/share/AppHomeScreen}
QML_DIR="$QML_ROOT/qml_eco3.0"
ADV="HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
CARD_PATCHER=${LAUNCHER_CARD_PATCHER:-$PAYLOAD/lib/card_page.sh}
CARD_BLOCK="$PAYLOAD/qml/ScourgeLauncherCard.instance.qml"
MARKER="SCOURGE_LAUNCHER_260128"
CARD_MARKER="SCOURGE_LAUNCHER_CARD_260128"
NEW_FILES="HomeScreen/ScourgeAppsPage.qml HomeScreen/ScourgeAppsRegistry.qml HomeScreen/AppStorePage.qml component/STile.qml"

io_init || fail io_init
trap 'io_restore_root || true' EXIT
io_settle_root || fail root_read_only

# LAUNCHER_MODE=card -> only re-ensure the carousel card.  The combo master runs
# this after the last stage, because battery/wifi/tweaks replace the shared menu
# file with their own variant and a first install has no marker for the guard to
# protect yet.  Card-only mode touches nothing else.
LAUNCHER_MODE=${LAUNCHER_MODE:-install}

# --- files -------------------------------------------------------------------
if [ "$LAUNCHER_MODE" = card ]; then
    qml_state=skipped
    log "card-only run: host files and the app catalog left untouched"
elif [ -d "$QML_DIR" ]; then
    io_mkdir "$QML_DIR/HomeScreen" || fail qml_mkdir
    for _f in $NEW_FILES; do
        _src="$PAYLOAD/qml/AppHomeScreen/qml_eco3.0/$_f"
        [ -f "$_src" ] || fail "missing_qml:$_f"
        io_copy "$_src" "$QML_DIR/$_f" || fail "qml_copy:$_f"
    done
    for _c in "$PAYLOAD"/qml/AppHomeScreen/qml_eco3.0/component/*.qml; do
        [ -f "$_c" ] || continue
        io_copy "$_c" "$QML_DIR/component/$(basename "$_c")" \
            || fail "qml_component_copy:$(basename "$_c")"
    done
    qml_state=files
else
    qml_state=absent
    log "qml: $QML_DIR does not exist; nothing to install into"
fi

# --- app manifests -----------------------------------------------------------
# Two sources: this bundle's own manifests and the manifests the other stages
# already registered on the unit.  apps_generate reads both, so the catalog is
# correct no matter which package ran last.
apps=0
apps_skipped=""
if [ "$qml_state" = files ]; then
    # install_io restores the root read-only after the file copies; the
    # manifest copy and the generated catalog are writes too.
    io_ensure_rw >> "$LOG" 2>&1 || true
    for _m in "$PAYLOAD"/qml/AppHomeScreen/qml_eco3.0/apps/*.app; do
        [ -f "$_m" ] || continue
        apps_register "$QML_DIR" "$_m" || log "apps: cannot register $(basename "$_m")"
    done
    apps_generate "$QML_DIR" || fail apps_registry_write
    apps=$app_registry_count
    apps_skipped=$app_registry_skipped
    log "apps: $apps registered, skipped (no page): ${apps_skipped:-none}"
    grep -q -F "$MARKER" "$QML_DIR/$APPS_REGISTRY_NAME" 2>/dev/null \
        || log "apps: WARNING catalog has no launcher marker"
fi

# --- the carousel card -------------------------------------------------------
card_state=off
if [ -f "$USB_DIR/no_card" ]; then
    card_state=skipped
    log "card: no_card marker on the stick, not adding a page"
elif [ ! -f "$CARD_PATCHER" ]; then
    card_state=no_patcher
    log "card: patcher missing ($CARD_PATCHER)"
elif [ ! -f "$CARD_BLOCK" ]; then
    card_state=no_block
    log "card: block missing ($CARD_BLOCK)"
elif [ ! -f "$QML_DIR/$ADV" ]; then
    card_state=no_home
    log "card: $QML_DIR/$ADV missing"
else
    _cur="$QML_DIR/$ADV"
    if grep -q "$CARD_MARKER" "$_cur" 2>/dev/null; then
        card_state=already
        log "card: already present"
    else
        # The stage before us may have restored the root read-only again.
        io_ensure_rw >> "$LOG" 2>&1 || true
        io_backup_begin "$RW_DIR/backup" || log "card: backup alloc failed (the patcher keeps its own)"
        io_copy "$_cur" "$IO_BACKUP_DIR/HomeScreen/QHMI_HomeScreenMain_Advanced.qml" \
            || log "card: pre-injection backup failed (continuing, the patcher keeps its own)"
        io_backup_ensure_latest "$RW_DIR/backup" "$IO_BACKUP_DIR" || true
        card_state=failed
        _try=0
        while [ "$_try" -lt 3 ]; do
            _try=$((_try + 1))
            io_ensure_rw >> "$LOG" 2>&1 || true
            LOG="$LOG" QML_INJECT_IO_LIB="$PAYLOAD/lib/install_io.sh" \
                sh "$CARD_PATCHER" --file "$_cur" --backup-dir "$RW_DIR/qml-backup" \
                    --block "$CARD_BLOCK" >> "$LOG" 2>&1
            _rc=$?
            if [ "$_rc" = 0 ]; then
                grep -q "$CARD_MARKER" "$_cur" 2>/dev/null && { card_state=added; break; }
                card_state=already
                break
            fi
            if [ "$_rc" = 4 ]; then
                card_state=unavailable
                log "card: anchors missing in $_cur (rc=4); no page added"
                break
            fi
            log "card: patch attempt $_try failed (rc=$_rc)"
            sleep 1
        done
        log "card: $card_state"
    fi
fi

# --- app-store daemon ------------------------------------------------------
store_state=off
if [ -f "$PAYLOAD/bin/scourge-store-daemon" ]; then
    mkdir -p "$RW_DIR/bin" "$RW_DIR/store" 2>/dev/null || true
    # Via a temp file + rename: a store self-update replaces the binary of
    # the running daemon, which a plain cp -f would refuse (text file busy).
    cp -f "$PAYLOAD/bin/scourge-store-daemon" "$RW_DIR/bin/.scourge-store-daemon.tmp" \
        && chmod 755 "$RW_DIR/bin/.scourge-store-daemon.tmp" 2>/dev/null \
        && mv -f "$RW_DIR/bin/.scourge-store-daemon.tmp" "$RW_DIR/bin/scourge-store-daemon" || true
    io_ensure_rw >> "$LOG" 2>&1 || true
    io_copy "$PAYLOAD/systemd/scourge-store.service" /etc/systemd/system/scourge-store.service \
        && store_state=on || log "store: unit copy failed"
    if [ ! -f "$RW_DIR/store.conf" ]; then
        printf '%s\n' "PORT=8097" "WORK_DIR=$RW_DIR/store" \
            "INDEX_URL=https://branc9.github.io/g5w-l-auncher-/store-index.json" \
            > "$RW_DIR/store.conf" 2>/dev/null || true
    fi
    systemctl daemon-reload >/dev/null 2>&1 || true
    systemctl enable scourge-store.service >/dev/null 2>&1 || true
    systemctl restart scourge-store.service >/dev/null 2>&1 || true
    log "store: daemon=$store_state"
fi

# A stale QML cache keeps rendering the old home screen.
rm -rf /root/.cache/AppHomeScreen /root/.cache/qtshadercache \
       /tmp/qmlcache /tmp/qt-qml-cache 2>/dev/null || true

restart=deferred
[ "${SCOURGE_DEFER_UI_RESTART:-1}" = 1 ] || restart=none
result "status=OK" "qml=$qml_state" "apps=$apps" \
    "apps_skipped=${apps_skipped:-none}" "card=$card_state" \
    "restart=$restart" "store=$store_state" "log=$LOG"
log "=== launcher done: apps=$apps card=$card_state qml=$qml_state ==="
exit 0
