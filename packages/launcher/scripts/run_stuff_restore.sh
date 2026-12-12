#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# LAUNCHER_REV=1 restore: take the carousel card back out and drop the hub files.
#
# The app manifests stay in place on purpose: they belong to the app packages, and
# their pages are still installed.  Only the launcher's own files are removed.
set -u
PATH=${LAUNCHER_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}
USB_DIR=${USB_DIR:-/media/usb}
PAYLOAD="$USB_DIR/payload"
RW_DIR=${LAUNCHER_RW_DIR:-/rw_data/launcher}
LOG="$RW_DIR/restore.log"
OUT="$USB_DIR/run_stuff_result.txt"
mkdir -p "$RW_DIR" 2>/dev/null || true
: > "$LOG" 2>/dev/null
log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
result() { : > "$OUT"; printf '%s ' "$@" >> "$OUT"; printf '\n' >> "$OUT"; }
fail() { echo "status=FAIL reason=$1" >> "$OUT"; echo "FAIL: $1" >> "$LOG"; exit 1; }

[ -f "$PAYLOAD/lib/install_io.sh" ] || fail io_helper_missing
. "$PAYLOAD/lib/install_io.sh"
QML_ROOT=${LAUNCHER_QML_ROOT:-/app/share/AppHomeScreen}
QML_DIR="$QML_ROOT/qml_eco3.0"
CARD_PATCHER=${LAUNCHER_CARD_PATCHER:-$PAYLOAD/lib/card_page.sh}
ADV="HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
card_state=absent

io_init || fail io_init
trap 'io_restore_root || true' EXIT
io_ensure_rw || fail root_read_only

if [ -f "$QML_DIR/$ADV" ] && [ -f "$CARD_PATCHER" ] && \
   grep -q "SCOURGE_LAUNCHER_CARD_260128" "$QML_DIR/$ADV" 2>/dev/null; then
    LOG="$LOG" QML_INJECT_IO_LIB="$PAYLOAD/lib/install_io.sh" \
        sh "$CARD_PATCHER" --file "$QML_DIR/$ADV" --backup-dir "$RW_DIR/qml-backup" \
            --revert >> "$LOG" 2>&1 \
        && card_state=reverted || card_state=revert_failed
fi
# Never delete the hub files while the patched home screen still references
# them: a failed revert plus missing ScourgeAppsPage/Registry breaks
# AppHomeScreen on the next load.  Fail loudly and keep the files instead.
if [ -f "$QML_DIR/$ADV" ] && grep -q "SCOURGE_LAUNCHER_CARD_260128" "$QML_DIR/$ADV" 2>/dev/null; then
    fail "card_revert_failed: home screen still references the hub; files kept"
fi
for _f in HomeScreen/ScourgeAppsPage.qml HomeScreen/ScourgeAppsRegistry.qml \
          HomeScreen/AppStorePage.qml component/STile.qml; do
    io_remove "$QML_DIR/$_f" 2>/dev/null || true
done
systemctl stop scourge-store.service >/dev/null 2>&1 || true
systemctl disable scourge-store.service >/dev/null 2>&1 || true
io_remove /etc/systemd/system/scourge-store.service 2>/dev/null || true
rm -f "$RW_DIR/bin/scourge-store-daemon" 2>/dev/null || true
rm -rf /root/.cache/AppHomeScreen /root/.cache/qtshadercache /tmp/qmlcache \
       /tmp/qt-qml-cache 2>/dev/null || true
result "status=OK" "card=$card_state" "restart=deferred" "log=$LOG"
log "=== launcher restore done: card=$card_state ==="
exit 0
