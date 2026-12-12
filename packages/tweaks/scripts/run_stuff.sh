#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# TWEAKS_PAYLOAD_REV=1
# TWEAKS_PAYLOAD_ID=dev
# Tweaks / night-mode fixes for Ioniq 5 Gen5W (260128).
#
# Copy the contents of the USB tree to the root of a FAT/exFAT stick.  The
# initial_root failsafe runs run_stuff.sh as root.
#
# Installs:
#   /app/share/AppHomeScreen/qml_eco3.0/HomeScreen/TweaksPage.qml
#   /app/share/AppHomeScreen/qml_eco3.0/HomeScreen/RebootPage.qml
#   /app/share/AppHomeScreen/qml_eco3.0/component/Tweaks{Tile,Switch,Button}.qml
#   /app/share/AppHomeScreen/qml_eco3.0/component/RebootTile.qml
#   patched Advanced / Wide / AllMenus / Setup / shared menu QML
#   /app/share/AppHomeScreen/tweaks/{tweaks_icon_n,tweaks_icon_d}.png
#   /rw_data/tweaks/tweaks_daemon
#   /rw_data/tweaks/tweaks_persist
#   /usr/bin/wrandr (wrapper) + /usr/bin/wrandr.real (original)
#   /etc/systemd/system/tweaks-daemon.service
#
# It does not flash firmware, touch the updater, bootloader or partitions.
set -u

# The unit runs a Korean locale: `date` prints "2026. 11. 23. (월)" and tools
# emit localised text, which lands in combo.log, the probes and the UI popup.
# Pin the C locale so every log line is ASCII.
export LC_ALL=C LANG=C LC_TIME=C 2>/dev/null || true
PATH="${TWEAKS_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}"
USB_DIR="${USB_DIR:-/media/usb}"
PAYLOAD="$USB_DIR/payload"
BACKUP="$USB_DIR/backup"
QML_ROOT="${TWEAKS_QML_ROOT:-/app/share/AppHomeScreen}"
QML_DIR="$QML_ROOT/qml_eco3.0"
ASSET_DIR="$QML_ROOT/tweaks"
STANDBY_ROOT="${TWEAKS_STANDBY_ROOT:-/app/share/AppStandbyClock}"
OFFLINE_STATUS="${TWEAKS_OFFLINE_STATUS:-/update/offline_status}"
RW_DIR="${TWEAKS_RW_DIR:-/rw_data/tweaks}"
LOG="$RW_DIR/install.log"
OUT="$USB_DIR/run_stuff_result.txt"
SERVICE="${TWEAKS_SERVICE:-/etc/systemd/system/tweaks-daemon.service}"
# The daemon and its persistence helper are stamped with this exact label.
# On the car this is read from the installer's own /proc/self/attr/current
# ("_" in the normal initial-root/USB flow); TWEAKS_SMACK_SELF is test-only.
SMACK_SELF="${TWEAKS_SMACK_SELF:-}"

ADV="HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
WIDE="HomeScreen/QHMI_HomeScreenMain_Wide.qml"
ALL="HomeScreen/Screen_HomeScreen_AllMenus.qml"
SETUP="HomeScreen/Screen_HomeScreen_Submenu_Setup.qml"
CUSTOM="component/QCustomizedMenuListAllowEmpty.qml"
THEME="component/common/Q_ThemeImage.qml"

mkdir -p "$RW_DIR" 2>/dev/null
mkdir -p "$RW_DIR/backup" 2>/dev/null
: > "$LOG" 2>/dev/null

probe_tweaks() {   # probe_tweaks <label> - why the page is dead, in one file on the stick
    _pf="$USB_DIR/tweaks_probe.txt"
    {
        echo "=== SCOURGE tweaks probe: ${1:-?} ($(date -u 2>/dev/null))"
        echo "--- boot timing"
        # Why the unit feels slower to start since the packages went on: boot
        # completion, our units' start times and the daemons' first log line.
        echo "  uptime: $(cut -d. -f1 /proc/uptime 2>/dev/null)s"
        (systemd-analyze 2>/dev/null | head -n 3) || echo "  no systemd-analyze"
        echo "  blame (top 8):"
        (systemd-analyze blame 2>/dev/null | head -n 8) || true
        for _u in wifi-daemon battery-daemon tweaks-daemon ambient-daemon fake-engine; do
            _ts=$(systemctl show -p ActiveEnterTimestamp --value "${_u}.service" 2>/dev/null)
            _st=$(systemctl is-active "${_u}.service" 2>/dev/null)
            printf "  %-16s active=%s since=%s\n" "${_u}" "${_st}" "${_ts:-none}"
        done
        echo "  our daemons first log lines:"
        for _l in /rw_data/wifi/daemon.log /rw_data/battery/daemon.log /rw_data/tweaks/daemon.log /rw_data/ambient/ambient.log /rw_data/fake-engine/engine.log; do
            [ -f "${_l}" ] && printf "    %s: %s\n" "${_l}" "$(head -n 1 "${_l}" 2>/dev/null | cut -c1-90)"
        done

        echo "--- pid"; pidof tweaks_daemon 2>&1
        echo "--- service"; systemctl is-active tweaks-daemon.service 2>&1; systemctl is-enabled tweaks-daemon.service 2>&1
        systemctl show -p MainPID -p ExecMainStatus -p ExecMainCode tweaks-daemon.service 2>&1
        echo "--- unit"; sed -n '1,24p' /etc/systemd/system/tweaks-daemon.service 2>&1
        echo "--- files"; ls -l /rw_data/tweaks/tweaks_daemon /rw_data/tweaks/tweaks_persist 2>&1
        echo "--- smack"; getfattr -n security.SMACK64 --only-values /rw_data/tweaks/tweaks_daemon 2>&1
        echo "--- daemon.log"; tail -n 15 /rw_data/tweaks/daemon.log 2>&1
        echo "--- journal"; journalctl -u tweaks-daemon.service -n 20 --no-pager 2>&1 | tail -n 20
        echo "--- port 8091"; (ss -ltn 2>/dev/null || netstat -ltn 2>/dev/null) | grep 8091 2>&1
        echo "--- ui"; pidof AppHomeScreen 2>&1
        echo "--- installed pages"
        for _f in HomeScreen/BatteryPage.qml HomeScreen/WifiPage.qml HomeScreen/TweaksPage.qml \
                  HomeScreen/RebootPage.qml component/BatteryTile.qml component/WifiTile.qml \
                  component/TweaksTile.qml component/RebootTile.qml component/Q_ThemeImage.qml \
                  component/common/Q_ThemeImage.qml; do
            _t="/app/share/AppHomeScreen/qml_eco3.0/$_f"
            if [ -f "$_t" ]; then echo "  present $_f $("md5sum" "$_t" 2>/dev/null | cut -d' ' -f1)"; else echo "  MISSING $_f"; fi
        done
        echo "--- qml tooling"; for _q in qml qmlscene qmlplugindump; do command -v "$_q" 2>/dev/null || echo "no $_q"; done
        echo "--- ui units"
        (systemctl list-unit-files --type=service 2>/dev/null | grep -iE 'home|apphome|launcher|qml|iviprj' | head -n 12)
        _hp=$(pidof AppHomeScreen 2>/dev/null | awk '{print $1}')
        if [ -n "$_hp" ]; then
            echo "  AppHomeScreen pid=$_hp ppid=$(sed -n 's/^PPid:[[:space:]]*//p' /proc/$_hp/status 2>/dev/null)"
            _pp=$(sed -n 's/^PPid:[[:space:]]*//p' /proc/$_hp/status 2>/dev/null)
            [ -n "$_pp" ] && echo "  parent cmdline: $(tr '\0' ' ' < /proc/$_pp/cmdline 2>/dev/null)"
            echo "  unit: $(sed -n 's/.*\([a-zA-Z0-9_.@-]*\.service\).*/\1/p' /proc/$_hp/cgroup 2>/dev/null | head -n1)"
            echo "  fd1: $(readlink /proc/$_hp/fd/1 2>/dev/null) fd2: $(readlink /proc/$_hp/fd/2 2>/dev/null)"
        fi
        echo "--- qml error logs"; ls -lt /var/log/*qml* /var/log/*apphome* /run/log/*qml* /var/volatile/log/*qml* 2>/dev/null | head -n 6
        for _l in /var/log/AppHomeScreen.log /var/log/qml.log /var/volatile/log/AppHomeScreen.log; do
            [ -f "$_l" ] || continue
            echo "  --- $_l (tail)"; tail -n 20 "$_l" 2>&1
        done
        echo
    } >> "$_pf" 2>&1
    sync 2>/dev/null || true
}

log() {
    # Also appended to the stick: this stage can take the UI down with it, and a
    # log that only lives on the unit is exactly what we could not read during
    # the 2026-11-22 reboot loop.
    echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null
    echo "$(date -u 2>/dev/null) $*" >> "$USB_DIR/tweaks_trace.log" 2>/dev/null
}

result() {
    {
        echo "TWEAKS_PAYLOAD"
        echo "time=$(date -u 2>/dev/null)"
        echo "usb=$USB_DIR"
        echo "qml_dir=$QML_DIR"
        echo "uid=$(id -u 2>/dev/null)"
        echo "$@"
    } > "$OUT" 2>&1
    cp -f "$OUT" "$RW_DIR/result.txt" 2>/dev/null
}

fail() {
    log "FAIL: $*"
    result "status=FAIL" "error=$*"
    exit 1
}

smack_init() {
    if [ -n "${TWEAKS_SMACK_SELF:-}" ]; then
        SMACK_SELF=$TWEAKS_SMACK_SELF
        [ "$SMACK_SELF" = "_" ] || \
            fail "expected SMACK floor label '_', got '$SMACK_SELF'"
        log "SMACK: using override label '$SMACK_SELF'"
        return 0
    fi
    grep -q ' smackfs ' /proc/mounts 2>/dev/null || \
        fail "smackfs is not mounted (SMACK is required)"
    command -v chsmack >/dev/null 2>&1 || fail "chsmack missing (SMACK is required)"
    SMACK_SELF=$(cat /proc/self/attr/current 2>/dev/null | tr -d '\r\n')
    [ -n "$SMACK_SELF" ] || fail "cannot read /proc/self/attr/current"
    [ "$SMACK_SELF" = "_" ] || \
        fail "expected SMACK floor label '_', got '$SMACK_SELF'"
    log "SMACK: installer label '$SMACK_SELF'"
}

set_exec_label() {
    _bin=$1
    command -v chsmack >/dev/null 2>&1 || fail "chsmack missing (SMACK is required)"
    chsmack -e "$SMACK_SELF" "$_bin" >> "$LOG" 2>&1 || \
        fail "exec label failed: $_bin"
    _actual=$(getfattr -n security.SMACK64EXEC --only-values "$_bin" 2>/dev/null || true)
    # Readback-unreadable is a WARNING, not a gate failure — this is the
    # on-car-proven onlycap=Privileged behavior (2026-11-10 install log:
    # getfattr returns "Operation not permitted" from the '_' installer
    # context; state.txt shows SMACK64EXEC "No such attribute" while the
    # daemons run as '_' via systemd inheritance).  Compensating controls:
    #   - a READABLE wrong label is still fatal (the case that matters);
    #   - the daemon's running label is verified below (smack_check);
    #   - the persist helper is exec'd by that daemon, so it inherits the
    #     verified '_' context when the exec attribute is absent.
    if [ -z "$_actual" ]; then
        log "WARNING: cannot read back SMACK64EXEC for $_bin; trusting chsmack"
    elif [ "$_actual" != "$SMACK_SELF" ]; then
        fail "exec label readback failed: $_bin (expected '$SMACK_SELF', got '$_actual')"
    fi
    log "exec label ok: $_bin = ${_actual:-unverified}"
}

mount -o remount,rw "$USB_DIR" 2>/dev/null || true
log "=== tweaks payload start usb=$USB_DIR ==="

[ -d "$PAYLOAD" ] || fail "payload directory missing: $PAYLOAD"
[ -d "$BACKUP" ] || fail "backup directory missing: $BACKUP"
[ -f "$USB_DIR/manifest.md5" ] || fail "manifest.md5 missing"
[ -d "$QML_DIR" ] || fail "expected QML directory missing: $QML_DIR"

if ! ( cd "$USB_DIR" && md5sum -c manifest.md5 ) > "$RW_DIR/manifest-check.log" 2>&1; then
    log "manifest check failed"
    fail "manifest check failed (see /rw_data/tweaks/manifest-check.log)"
fi
log "manifest OK"
smack_init

# ---- pick QML variants -------------------------------------------------
cur_adv="$QML_DIR/$ADV"
cur_wide="$QML_DIR/$WIDE"
cur_all="$QML_DIR/$ALL"
cur_setup="$QML_DIR/$SETUP"
cur_custom="$QML_DIR/$CUSTOM"
cur_theme="$QML_DIR/$THEME"
[ -f "$cur_adv" ] || fail "target missing: $cur_adv"
[ -f "$cur_wide" ] || fail "target missing: $cur_wide"
[ -f "$cur_all" ] || fail "target missing: $cur_all"
[ -f "$cur_setup" ] || fail "target missing: $cur_setup"
[ -f "$cur_custom" ] || fail "target missing: $cur_custom"

md5() { md5sum "$1" 2>/dev/null | cut -d' ' -f1; }
ref_md5() { cat "$PAYLOAD/ref/$1.md5" 2>/dev/null | cut -d' ' -f1; }

has_mark() { grep -q "$2" "$1" 2>/dev/null; }

adv_variant=""
has_battery_tile=0
grep -q 'id: batteryTile1' "$cur_adv" 2>/dev/null && has_battery_tile=1

if [ "$has_battery_tile" = 1 ]; then
    has_hello=0
    has_battery=0
    has_wifi=0
    has_mark "$cur_adv" "HELLO_PAYLOAD_260128" && has_hello=1
    has_mark "$cur_adv" "BATTERY_PAYLOAD_260128" && has_battery=1
    has_mark "$cur_adv" "WIFI_PAYLOAD_260128" && has_wifi=1
    if [ "$has_battery" = 1 ]; then
        if [ "$has_wifi" = 1 ]; then
            if [ "$has_hello" = 1 ]; then
                adv_variant=hello_battery_tile_wifi
            else
                adv_variant=battery_tile_wifi
            fi
        else
            if [ "$has_hello" = 1 ]; then
                adv_variant=battery_tile_hello
            else
                adv_variant=battery_tile
            fi
        fi
    fi
fi

if [ -z "$adv_variant" ]; then
    for v in hello_battery_wifi battery_wifi hello_wifi wifi; do
        if ! has_mark "$cur_adv" "WIFI_PAYLOAD_260128"; then
            break
        fi
        case "$v" in
            hello_battery_wifi)
                has_mark "$cur_adv" "HELLO_PAYLOAD_260128" && has_mark "$cur_adv" "BATTERY_PAYLOAD_260128" && adv_variant="$v"
                ;;
            battery_wifi)
                has_mark "$cur_adv" "BATTERY_PAYLOAD_260128" && ! has_mark "$cur_adv" "HELLO_PAYLOAD_260128" && adv_variant="$v"
                ;;
            hello_wifi)
                has_mark "$cur_adv" "HELLO_PAYLOAD_260128" && ! has_mark "$cur_adv" "BATTERY_PAYLOAD_260128" && adv_variant="$v"
                ;;
            wifi)
                ! has_mark "$cur_adv" "HELLO_PAYLOAD_260128" && ! has_mark "$cur_adv" "BATTERY_PAYLOAD_260128" && adv_variant="$v"
                ;;
        esac
        [ -n "$adv_variant" ] && break
    done
fi

if [ -z "$adv_variant" ]; then
    if has_mark "$cur_adv" "BATTERY_PAYLOAD_260128"; then
        if has_mark "$cur_adv" "HELLO_PAYLOAD_260128"; then adv_variant="battery_hello"; else adv_variant="battery"; fi
    elif has_mark "$cur_adv" "HELLO_PAYLOAD_260128"; then
        adv_variant="hello"
    elif has_mark "$cur_adv" "TWEAKS_PAYLOAD_260128"; then
        adv_variant="stock"
    elif has_mark "$cur_adv" "SCOURGE_LAUNCHER_CARD_260128" || has_mark "$cur_adv" "AMBIENT_TILE_V2" || has_mark "$cur_adv" "CAND_CARD_260128"; then
        # Injected-block home screen (launcher-first / store install):
        # recognized foreign blocks - the menu verdict below keeps the
        # live file; tweaks ships no menu tile of its own.
        adv_variant="stock"
    elif [ "$(md5 "$cur_adv")" = "$(ref_md5 stock_advanced)" ]; then
        adv_variant="stock"
    else
        fail "unknown Advanced QML (md5=$(md5 "$cur_adv"))"
    fi
fi

pick_named() {
    file="$1"
    ref="$2"
    if has_mark "$file" "TWEAKS_PAYLOAD_260128" && ! has_mark "$file" "WIFI_PAYLOAD_260128"; then
        if has_mark "$file" "HELLO_PAYLOAD_260128"; then echo hello; else echo stock; fi
    elif has_mark "$file" "TWEAKS_PAYLOAD_260128" || has_mark "$file" "WIFI_PAYLOAD_260128"; then
        if has_mark "$file" "HELLO_PAYLOAD_260128"; then echo hello_wifi; else echo wifi; fi
    elif has_mark "$file" "HELLO_PAYLOAD_260128"; then
        echo hello
    elif [ "$(md5 "$file")" = "$(ref_md5 "$ref")" ]; then
        echo stock
    else
        echo unknown
    fi
}
wide_variant=$(pick_named "$cur_wide" stock_wide)
[ "$wide_variant" != unknown ] || fail "unknown Wide QML"
all_variant=$(pick_named "$cur_all" stock_allmenus)
[ "$all_variant" != unknown ] || fail "unknown AllMenus QML"
setup_variant=$(pick_named "$cur_setup" stock_setup)
[ "$setup_variant" != unknown ] || fail "unknown Setup QML"
custom_variant=$(pick_named "$cur_custom" stock_custom)
[ "$custom_variant" != unknown ] || fail "unknown shared menu QML"

log "variants: adv=$adv_variant wide=$wide_variant all=$all_variant setup=$setup_variant custom=$custom_variant"

if [ "${TWEAKS_DRY_RUN:-0}" = "1" ]; then
    result "status=DRY_RUN" "variant=$adv_variant/$wide_variant/$all_variant/$setup_variant/$custom_variant"
    exit 0
fi

# ---- backup ------------------------------------------------------------
# install_io.sh owns the retention rule: prune (restore point + newest
# snapshots) before allocating, so the loader's per-power-on re-runs cannot
# fill /rw_data (docs/11).
[ -f "$PAYLOAD/lib/install_io.sh" ] || fail "io helper missing from the payload"
. "$PAYLOAD/lib/install_io.sh"
# components.sh owns the shared-menu block registry and the swap verdict.
[ -f "$PAYLOAD/lib/components.sh" ] || fail "component registry missing from the payload"
. "$PAYLOAD/lib/components.sh"
# TWEAKS_SKIP_STANDBY (or a "no-standby" file in the stage dir) installs the tile,
# the pages and the daemon but leaves the boot safety-disclaimer QML alone. That
# QML is what crashed AppHomeScreen into a reboot loop on 2026-11-22; the tile is
# the part the owner actually sees, so ship it separately and prove it.
SKIP_STANDBY=0
[ "${TWEAKS_SKIP_STANDBY:-0}" = 1 ] && SKIP_STANDBY=1
[ -f "$USB_DIR/no-standby" ] && SKIP_STANDBY=1
io_backup_begin "$RW_DIR/backup" || fail "cannot allocate a backup snapshot"
BACKUP_HU="$IO_BACKUP_DIR"
mkdir -p "$BACKUP_HU/HomeScreen" "$BACKUP_HU/component/common" 2>/dev/null || fail "cannot create $BACKUP_HU"

for f in "$ADV" "$WIDE" "$ALL" "$SETUP" "$CUSTOM" "$THEME"; do
    if [ -f "$QML_DIR/$f" ]; then
        mkdir -p "$BACKUP_HU/$(dirname "$f")" 2>/dev/null
        cp -f "$QML_DIR/$f" "$BACKUP_HU/$f" || fail "backup failed: $f"
        mkdir -p "$USB_DIR/backup_current/AppHomeScreen/qml_eco3.0/$(dirname "$f")" 2>/dev/null
        cp -f "$QML_DIR/$f" "$USB_DIR/backup_current/AppHomeScreen/qml_eco3.0/$f" 2>/dev/null || true
    fi
done
if [ "$SKIP_STANDBY" = 1 ]; then
    log "standby clock QML: skipped on request (TWEAKS_SKIP_STANDBY/no-standby)"
fi
for base in qml_eco3.0 new_qml qml_genesis; do
    [ "$SKIP_STANDBY" = 1 ] && break
    for f in main.qml Screen_AppStandbyClock_Confirm.qml Screen_AppStandbyClock_Confirm_Profile.qml; do
        src="$STANDBY_ROOT/$base/$f"
        [ -f "$src" ] || continue
        mkdir -p "$BACKUP_HU/AppStandbyClock/$base" 2>/dev/null
        cp -f "$src" "$BACKUP_HU/AppStandbyClock/$base/$f" || fail "backup failed: $base/$f"
        mkdir -p "$USB_DIR/backup_current/AppStandbyClock/$base" 2>/dev/null
        cp -f "$src" "$USB_DIR/backup_current/AppStandbyClock/$base/$f" 2>/dev/null || true
    done
done
if ! has_mark "$cur_adv" "TWEAKS_PAYLOAD_260128"; then
    io_backup_set_latest "$RW_DIR/backup" "$BACKUP_HU" || true
fi
# Upgrading from an older Tweaks install: make sure the restore point also
# contains the stock AppStandbyClock files captured above.
if [ -d "$RW_DIR/backup/latest" ]; then
    for base in qml_eco3.0 new_qml qml_genesis; do
        for f in main.qml Screen_AppStandbyClock_Confirm.qml Screen_AppStandbyClock_Confirm_Profile.qml; do
            src="$BACKUP_HU/AppStandbyClock/$base/$f"
            dst="$RW_DIR/backup/latest/AppStandbyClock/$base/$f"
            [ -f "$src" ] || continue
            [ -f "$dst" ] && continue
            mkdir -p "$(dirname "$dst")" 2>/dev/null
            cp -f "$src" "$dst" 2>/dev/null || true
        done
    done
fi
log "HU backup: $BACKUP_HU"

# ---- rootfs rw ---------------------------------------------------------
io_capture_qml "$QML_DIR" "$USB_DIR/qml_before" || log "WARNING: QML before-snapshot unavailable"
io_init || fail "cannot identify root mount"
trap 'io_restore_root || true' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM HUP
io_settle_root || fail "root filesystem is not stably writable"

# ---- assets / icons ----------------------------------------------------
for f in "$PAYLOAD/assets/tweaks/"*; do
    [ -f "$f" ] || continue
    io_asset "$f" "$ASSET_DIR/$(basename "$f")"
done
chmod 644 "$ASSET_DIR/"* 2>/dev/null || true

# ---- daemon / persist helper / wrapper / service ----------------------
# Remove first: cp -f onto an existing inode keeps its extended attributes,
# including a stale SMACK64EXEC from an older install.
rm -f "$RW_DIR/tweaks_daemon" 2>/dev/null || true
cp -f "$PAYLOAD/bin/tweaks_daemon" "$RW_DIR/tweaks_daemon" || fail "daemon copy failed"
chmod 755 "$RW_DIR/tweaks_daemon" 2>/dev/null || true
chown 0:0 "$RW_DIR/tweaks_daemon" 2>/dev/null || true
# The daemon (and every helper it forks) must run on the installer's own
# SMACK floor label.  `_` has rwx access to App::micommanager, which both the
# cluster CAN writes and the Reboot hard-reset fallback need.  Never use
# `Privileged`: it has no micommanager or system-bus rule.
set_exec_label "$RW_DIR/tweaks_daemon"
DAEMON_SMACK=$(getfattr -n security.SMACK64EXEC --only-values "$RW_DIR/tweaks_daemon" 2>/dev/null || true)
[ -n "$DAEMON_SMACK" ] || DAEMON_SMACK=unverified
PERSIST_SMACK=absent

if [ -f "$PAYLOAD/bin/tweaks_persist" ]; then
    rm -f "$RW_DIR/tweaks_persist" 2>/dev/null || true
    cp -f "$PAYLOAD/bin/tweaks_persist" "$RW_DIR/tweaks_persist" || fail "persist helper copy failed"
    chmod 755 "$RW_DIR/tweaks_persist" 2>/dev/null || true
    chown 0:0 "$RW_DIR/tweaks_persist" 2>/dev/null || true
    set_exec_label "$RW_DIR/tweaks_persist"
    PERSIST_SMACK=$(getfattr -n security.SMACK64EXEC --only-values "$RW_DIR/tweaks_persist" 2>/dev/null || true)
    [ -n "$PERSIST_SMACK" ] || PERSIST_SMACK=unverified
    # The vendor library normally has this SONAME symlink already; make it
    # best-effort if a stripped rootfs is missing it.
    if [ ! -e /usr/lib/libpersistence_client_library.so.7 ]; then
        PCL=$(ls /usr/lib/libpersistence_client_library.so.7.* 2>/dev/null | head -n 1)
        [ -n "$PCL" ] && ln -sf "$(basename "$PCL")" /usr/lib/libpersistence_client_library.so.7 2>/dev/null || true
    fi
fi

# Expected label for the daemon's self-check; the Reboot fallback depends on
# the daemon actually running in this context.
printf '%s\n' "$SMACK_SELF" > "$RW_DIR/smack_expected" || \
    fail "cannot write smack_expected"
chmod 644 "$RW_DIR/smack_expected" 2>/dev/null || true
chown 0:0 "$RW_DIR/smack_expected" 2>/dev/null || true

# Back up the vendor wrandr once.  Keep the real binary next to the wrapper.
WRANDR="${TWEAKS_WRANDR:-/usr/bin/wrandr}"
WRANDR_REAL="${TWEAKS_WRANDR_REAL:-/usr/bin/wrandr.real}"
if [ -f "$WRANDR" ] && ! grep -q 'TWEAKS_WRANDR_WRAPPER' "$WRANDR" 2>/dev/null; then
    # Always refresh the real binary; a firmware update may have replaced it.
    cp -p "$WRANDR" "$WRANDR_REAL" 2>/dev/null || cp -f "$WRANDR" "$WRANDR_REAL" || fail "cannot install wrandr.real"
    chmod 755 "$WRANDR_REAL" 2>/dev/null || true
    chown 0:0 "$WRANDR_REAL" 2>/dev/null || true
    if [ ! -f "$RW_DIR/backup/wrandr.orig" ]; then
        cp -f "$WRANDR" "$RW_DIR/backup/wrandr.orig" 2>/dev/null || true
        cp -f "$WRANDR" "$USB_DIR/backup_current/wrandr.orig" 2>/dev/null || true
    fi
fi
WRANDR_LABEL=""
if [ -e "$WRANDR" ]; then
    WRANDR_LABEL=$(getfattr -n security.SMACK64 --only-values "$WRANDR" 2>/dev/null || true)
fi
io_copy "$PAYLOAD/bin/wrandr" "$WRANDR" || fail "wrapper copy failed"
chmod 755 "$WRANDR" 2>/dev/null || true
chown 0:0 "$WRANDR" 2>/dev/null || true
[ -n "$WRANDR_LABEL" ] && setfattr -n security.SMACK64 -v "$WRANDR_LABEL" "$WRANDR" 2>/dev/null || true

io_copy "$PAYLOAD/systemd/tweaks-daemon.service" "$SERVICE" || fail "service copy failed"
chmod 644 "$SERVICE" 2>/dev/null || true
chown 0:0 "$SERVICE" 2>/dev/null || true

# ---- micom CAN helper --------------------------------------------------
# The vendor micom service silently drops CAN sends unless the sender's
# executable basename is whitelisted (AppHomeScreen, TmsRemoteApp,
# micommanager_userspace, CANService); see
# battery/docs/MICOM_WHITELIST.md. Battery ships the car-proven helper, so
# prefer it. Otherwise install a local copy of the vendor dbus-send under the
# whitelisted name plus a wrapper with the same interface.
micom_helper_supports_fixed() {
    [ -f "$1" ] && grep -q 'SetCANFixedMicomRecv' "$1" 2>/dev/null && \
        grep -q '^fixed)' "$1" 2>/dev/null
}
BATTERY_DIR="${TWEAKS_BATTERY_DIR:-/rw_data/battery}"
CAN_SERVICE="$BATTERY_DIR/bin/micom-send"
CAN_SOURCE=battery
if [ -x "$CAN_SERVICE" ] && micom_helper_supports_fixed "$CAN_SERVICE"; then
    log "micom CAN helper: using Battery helper $CAN_SERVICE"
else
    if [ -x "$CAN_SERVICE" ]; then
        log "WARNING: Battery micom helper is raw-only (no fixed mode); installing the Tweaks copy"
    fi
    CAN_SOURCE=none
    CAN_BIN_DIR="$RW_DIR/bin"
    _dbus_send="${TWEAKS_DBUS_SEND:-$(command -v dbus-send 2>/dev/null || true)}"
    if [ -n "$_dbus_send" ] && [ -x "$_dbus_send" ]; then
        mkdir -p "$CAN_BIN_DIR" 2>/dev/null || fail "cannot create $CAN_BIN_DIR"
        # Remove first: cp -f keeps the destination inode and its xattrs.
        rm -f "$CAN_BIN_DIR/CANService" 2>/dev/null || true
        cp -f "$_dbus_send" "$CAN_BIN_DIR/CANService" || fail "helper copy failed: CANService"
        chmod 755 "$CAN_BIN_DIR/CANService" 2>/dev/null || fail "cannot make CANService executable"
        chown 0:0 "$CAN_BIN_DIR/CANService" 2>/dev/null || true
        set_exec_label "$CAN_BIN_DIR/CANService"
        rm -f "$CAN_BIN_DIR/micom-send" 2>/dev/null || true
        cat > "$CAN_BIN_DIR/micom-send" <<EOF || fail "cannot write micom-send wrapper"
#!/bin/sh
# Micom CAN-send helper (Tweaks fallback copy). The vendor service whitelists
# the sender's executable basename (CANService); see
# packages/battery/docs/MICOM_WHITELIST.md.
#   micom-send <array>                        raw SetCANMicomRecv (legacy)
#   micom-send raw <array>                    explicit raw form
#   micom-send fixed <idhi> <idlo> <start> <size> <data>
#                                             SetCANFixedMicomRecv
# --print-reply keeps this process alive while the micom resolves
# /proc/<pid>/exe. Exit 0 even when the micom does not reply (factory
# senders use no-reply), so callers treat the frame as queued.
case "\$1" in
fixed)
    "$CAN_BIN_DIR/CANService" --system --type=method_call --print-reply \\
        --reply-timeout=500 --dest=com.lge.car.micom /Can \\
        com.lge.car.micom.can.SetCANFixedMicomRecv \\
        "array:byte:\$2,\$3" "int32:\$4" "int32:\$5" "int32:\$6" >/dev/null 2>&1
    exit 0
    ;;
raw)
    shift
    ;;
esac
"$CAN_BIN_DIR/CANService" --system --type=method_call --print-reply \\
    --reply-timeout=500 --dest=com.lge.car.micom /Can \\
    com.lge.car.micom.can.SetCANMicomRecv "\$1" >/dev/null 2>&1
exit 0
EOF
        chmod 755 "$CAN_BIN_DIR/micom-send" 2>/dev/null || fail "cannot make micom-send executable"
        chown 0:0 "$CAN_BIN_DIR/micom-send" 2>/dev/null || true
        [ -x "$CAN_BIN_DIR/micom-send" ] || fail "micom-send wrapper is not executable"
        set_exec_label "$CAN_BIN_DIR/micom-send"
        CAN_SERVICE="$CAN_BIN_DIR/micom-send"
        CAN_SOURCE=local
    else
        log "WARNING: dbus-send not found; cluster CAN writes will fail the micom whitelist"
    fi
fi
log "micom CAN helper available: path=${CAN_SERVICE:-unset}"

# ---- default config ----------------------------------------------------
if [ ! -f "$RW_DIR/config.conf" ]; then
    cat > "$RW_DIR/config.conf" <<EOF
# Tweaks daemon configuration
config_version=2
cluster_fix=1
infotainment_fix=1
cluster_crtc=2
main_crtc=1
warmth_override=0
force_filter_on=0
deep_red=0
projection_always=0
projection_app_id=0
poll_ms=1000
disclaimer_auto=1
disclaimer_timeout_ms=2000
auto_dst=1
dst_zone=Europe/Amsterdam
dst_check_ms=60000
ota_block=0
wrandr_path=/usr/bin/wrandr.real
persist_helper=$RW_DIR/tweaks_persist
tzdata_dir=$RW_DIR/zoneinfo
zones_file=$RW_DIR/zones.txt
tzdata_version_file=$RW_DIR/tzdata_version
offline_status_path=/update/offline_status
session_bus_file=/tmp/session_appmgr
dbus_send_path=/usr/bin/dbus-send
can_service=$CAN_SERVICE
xdg_runtime_dir=/var/run/user/root
EOF
    chmod 600 "$RW_DIR/config.conf" 2>/dev/null || true
fi

# ---- tzdata -----------------------------------------------------------
if [ -d "$PAYLOAD/tzdata/zoneinfo" ]; then
    rm -rf "$RW_DIR/zoneinfo.new" 2>/dev/null || true
    cp -a "$PAYLOAD/tzdata/zoneinfo" "$RW_DIR/zoneinfo.new" || fail "tzdata install failed"
    rm -rf "$RW_DIR/zoneinfo" 2>/dev/null || true
    mv "$RW_DIR/zoneinfo.new" "$RW_DIR/zoneinfo" || fail "tzdata activation failed"
    [ -f "$PAYLOAD/tzdata/zones.txt" ] && cp -f "$PAYLOAD/tzdata/zones.txt" "$RW_DIR/zones.txt" || true
    [ -f "$PAYLOAD/tzdata/version.txt" ] && cp -f "$PAYLOAD/tzdata/version.txt" "$RW_DIR/tzdata_version" || true
    chmod -R a+rX "$RW_DIR/zoneinfo" 2>/dev/null || true
fi

set_conf_key() {
(
    ck="$1"
    cv="$2"
    cf="$3"
    tmp=$(mktemp "$cf.tmp.XXXXXX") || fail "cannot prepare config migration"
    trap 'rm -f "$tmp"' EXIT
    done_key=0
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in
            "$ck="*) printf '%s=%s\n' "$ck" "$cv"; done_key=1 ;;
            *) printf '%s\n' "$line" ;;
        esac
    done < "$cf" > "$tmp" || fail "cannot write config migration"
    if [ "$done_key" = 0 ]; then
        printf '%s=%s\n' "$ck" "$cv" >> "$tmp" || fail "cannot append config migration"
    fi
    chmod 600 "$tmp" || fail "cannot protect config migration"
    mv -f "$tmp" "$cf" || fail "cannot activate config migration"
) || fail "configuration migration failed"
}

# Migrate the v1 configuration in place. Only the exact legacy pair is
# rewritten; deliberate custom CRTC numbers are preserved.
cfg_value() {
    key="$1"
    fallback="$2"
    value=$(sed -n "s/^${key}=//p" "$RW_DIR/config.conf" 2>/dev/null | tail -n 1)
    [ -n "$value" ] && printf '%s' "$value" || printf '%s' "$fallback"
}
if ! grep -q '^config_version=2$' "$RW_DIR/config.conf" 2>/dev/null; then
    if [ "$(cfg_value main_crtc 1)" = "0" ] && \
       [ "$(cfg_value cluster_crtc 2)" = "1" ]; then
        set_conf_key main_crtc 1 "$RW_DIR/config.conf"
        set_conf_key cluster_crtc 2 "$RW_DIR/config.conf"
        log "config migrated: legacy CRTC pair 0/1 -> 1/2"
    fi
    set_conf_key config_version 2 "$RW_DIR/config.conf"
fi
if ! grep -q '^xdg_runtime_dir=' "$RW_DIR/config.conf" 2>/dev/null; then
    set_conf_key xdg_runtime_dir /var/run/user/root "$RW_DIR/config.conf"
fi
# Existing installs: record the detected helper, or migrate away from a helper
# that no longer exists (Battery uninstalled, local copy removed) or is an old
# raw-only wrapper without the fixed-field call.
can_conf=$(cfg_value can_service "")
if [ -n "$CAN_SERVICE" ] && { [ -z "$can_conf" ] || [ ! -x "$can_conf" ] || \
   ! micom_helper_supports_fixed "$can_conf"; }; then
    set_conf_key can_service "$CAN_SERVICE" "$RW_DIR/config.conf"
    [ "$(cfg_value can_service "")" = "$CAN_SERVICE" ] || \
        fail "cannot record can_service in config"
    log "config can_service -> $CAN_SERVICE ($CAN_SOURCE)"
fi
# Report the path the daemon will actually use, not just the one detected:
# an existing valid config is deliberately preserved.
CAN_SERVICE=$(cfg_value can_service "$CAN_SERVICE")
if [ -n "$CAN_SERVICE" ] && [ -x "$CAN_SERVICE" ] && \
   micom_helper_supports_fixed "$CAN_SERVICE"; then
    case "$CAN_SERVICE" in
        "$BATTERY_DIR/bin/micom-send") CAN_SOURCE=battery ;;
        "$RW_DIR/bin/micom-send") CAN_SOURCE=local ;;
        *) CAN_SOURCE=config ;;
    esac
else
    CAN_SOURCE=dbus
fi
log "micom CAN helper effective: source=$CAN_SOURCE path=${CAN_SERVICE:-unset}"

# Mirror the two disclaimer settings as small files for AppStandbyClock.
printf '%s' "$(cfg_value disclaimer_auto 1)" > "$RW_DIR/disclaimer_auto"
printf '%s' "$(cfg_value disclaimer_timeout_ms 2000)" > "$RW_DIR/disclaimer_timeout_ms"
chmod 600 "$RW_DIR/disclaimer_auto" "$RW_DIR/disclaimer_timeout_ms" 2>/dev/null || true

if [ "$(cfg_value ota_block 0)" = "1" ]; then
    mkdir -p "$(dirname "$OFFLINE_STATUS")" 2>/dev/null || true
    printf '1' > "$OFFLINE_STATUS" 2>/dev/null || true
    printf '1' > "$RW_DIR/ota_block_owned" 2>/dev/null || true
else
    if [ -f "$RW_DIR/ota_block_owned" ]; then
        printf '0' > "$OFFLINE_STATUS" 2>/dev/null || true
    fi
    rm -f "$RW_DIR/ota_block_owned" 2>/dev/null || true
fi

# ---- QML ---------------------------------------------------------------
install_qml() {
    src="$1"
    dst="$2"
    ref="$3"
    [ -f "$src" ] || fail "payload QML missing: $src"
    label=$(getfattr -n security.SMACK64 --only-values "$ref" 2>/dev/null || true)
    io_mkdir "$(dirname "$dst")" || fail "cannot create dir for $dst"
    io_copy "$src" "$dst" || fail "copy failed: $dst"
    chmod 644 "$dst" 2>/dev/null || true
    chown 0:0 "$dst" 2>/dev/null || true
    [ -n "$label" ] && setfattr -n security.SMACK64 -v "$label" "$dst" 2>/dev/null || true
}

Q="$PAYLOAD/qml/AppHomeScreen/qml_eco3.0"
# The home-screen variants are per installed-package combination: a build only
# carries the ones it had a base for, and a missing one ships the page without
# the tile instead of failing the whole stage.
install_variant() {
    [ -f "$1" ] || { log "no home-screen variant: $(basename "$1") - tile skipped"; return 0; }
    install_qml "$1" "$2" "$3"
}
# The five menu files are shared by every package: each one carries the tile set of
# the bundle that built it, so installing them from a subset run (MODE=tweaks)
# would drop the other packages' tiles (2026-11-26), and a MODE=all run drops every
# block the bundle does not carry (2026-12-02: the SCOURGE launcher card, ambient
# and engine-sound tiles).  The verdict is data-driven, not MODE-driven
# (payload/lib/components.sh); the result line reports it either way.
_force_menu=0
[ -f "${SCOURGE_STICK_DIR:-$USB_DIR}/force_menu" ] && _force_menu=1
# Factory menu tiles are not installed any more (owner decision,
# 2026-12-11): the SCOURGE launcher is the only app entry point. Stock
# menu files replace tile-carrying live files; the launcher card is
# re-injected by the launcher stage afterwards. SCOURGE_FACTORY_TILES=1
# restores the old tile variants.
if [ "${SCOURGE_FACTORY_TILES:-0}" != 1 ]; then
    adv_variant=stock; wide_variant=stock; all_variant=stock; setup_variant=stock; custom_variant=stock
    _force_menu=1
fi
_staged_adv="$Q/HomeScreen/QHMI_HomeScreenMain_Advanced.$adv_variant.qml"
_lost_blocks=$(menu_markers_lost "$cur_adv" "$_staged_adv")
_swap_verdict=$(menu_swap_verdict "$cur_adv" "$_staged_adv" TWEAKS_PAYLOAD_260128 \
    "$_force_menu" "${SCOURGE_SUBSET_RUN:-0}")
case "$_swap_verdict" in keep:*) install_menus=0 ;; *) install_menus=1 ;; esac
menus_reason=${_swap_verdict#*:}
case "$menus_reason" in
    subset) log "menus kept: subset run over a home screen that already carries the Tweaks tile (drop force_menu on the stick to replace the menus)" ;;
    foreign) log "menus kept: the live home screen owns blocks this bundle cannot re-inject ($_lost_blocks) - drop force_menu on the stick to replace them anyway" ;;
    own_missing) log "WARNING: replacing the home screen drops blocks this bundle cannot re-inject ($_lost_blocks); the packages that own them have to run again after this stage" ;;
esac
if [ "$install_menus" = 1 ]; then
install_variant "$Q/HomeScreen/QHMI_HomeScreenMain_Advanced.$adv_variant.qml" "$cur_adv" "$cur_adv"
install_variant "$Q/HomeScreen/QHMI_HomeScreenMain_Wide.$wide_variant.qml" "$cur_wide" "$cur_wide"
install_variant "$Q/HomeScreen/Screen_HomeScreen_AllMenus.$all_variant.qml" "$cur_all" "$cur_all"
install_variant "$Q/HomeScreen/Screen_HomeScreen_Submenu_Setup.$setup_variant.qml" "$cur_setup" "$cur_setup"
install_variant "$Q/component/QCustomizedMenuListAllowEmpty.$custom_variant.qml" "$cur_custom" "$cur_custom"
fi
if ! grep -q 'indexOf("file://")' "$cur_theme" 2>/dev/null; then
    install_qml "$Q/component/common/Q_ThemeImage.qml" "$cur_theme" "$cur_theme"
fi

for f in HomeScreen/TweaksPage.qml HomeScreen/RebootPage.qml \
         component/TweaksTile.qml component/RebootTile.qml \
         component/TweaksSwitch.qml component/TweaksButton.qml \
         component/TweaksZonePicker.qml; do
    install_qml "$Q/$f" "$QML_DIR/$f" "$cur_adv"
done

# The launcher lists Restart from a manifest (docs/33): the tile lives only
# in the SCOURGE launcher, not in the factory menus.
if [ -f "$PAYLOAD/lib/apps.sh" ]; then
    . "$PAYLOAD/lib/apps.sh"
    if apps_install_bundle "$PAYLOAD/qml/AppHomeScreen/qml_eco3.0" "$QML_DIR"; then
        log "apps: launcher catalog regenerated ($app_bundle_registered registered, $app_registry_count listed)"
    else
        log "WARNING: launcher catalog regeneration failed"
    fi
fi

# AppStandbyClock disclaimer auto-accept. Takes effect on the next boot.
# Skipped with the rest of the standby-clock work when asked: this QML is the
# one that took AppHomeScreen down on 2026-11-22, and it is not needed for the
# tile or the daemon.
if [ "$SKIP_STANDBY" != 1 ]; then
for base in qml_eco3.0 new_qml qml_genesis; do
    dst_dir="$STANDBY_ROOT/$base"
    [ -d "$dst_dir" ] || continue
    for f in main.qml Screen_AppStandbyClock_Confirm.qml Screen_AppStandbyClock_Confirm_Profile.qml; do
        src="$PAYLOAD/qml/AppStandbyClock/$base/$f"
        [ -f "$src" ] || continue
        install_qml "$src" "$dst_dir/$f" "$dst_dir/$f"
    done
done
fi

# Clear QML caches.
io_capture_qml "$QML_DIR" "$USB_DIR/qml_after" || log "WARNING: QML after-snapshot unavailable"
rm -rf /root/.cache/qtshadercache 2>/dev/null || true
rm -rf /root/.cache/AppHomeScreen 2>/dev/null || true
rm -rf /tmp/qmlcache 2>/dev/null || true
rm -rf /tmp/qt-qml-cache 2>/dev/null || true

sync


# ---- fastboot (Tier 1: Qt JIT + AppLauncher groups + async home) -------
# Measured Gen5W_L boot bottlenecks (bench A/Bs): stock AppLauncher.sh
# forces the QV4 interpreter, AppLauncher spawns every app group at once
# and starves the home screen, and the home QML instantiates all pages
# synchronously.  All three are vendor-supported switches; every patched
# file is backed up first (backup/fastboot/) and the restore script puts
# the stock files back.
FB_BACKUP="$RW_DIR/backup/fastboot"
_fb_patch() {
    _f=$1; shift
    [ -f "$_f" ] || return 0
    mkdir -p "$FB_BACKUP" 2>/dev/null || return 0
    _bak="$FB_BACKUP/$(echo "$_f" | tr '/' '_').orig"
    if [ ! -f "$_bak" ]; then io_copy "$_f" "$_bak" 2>/dev/null || return 0; fi
    _label=$(getfattr -n security.SMACK64 --only-values "$_f" 2>/dev/null || true)
    _mode=$(stat -c '%a' "$_f" 2>/dev/null || echo 644)
    sed "$@" "$_f" > "$_f.fastboot.tmp" 2>/dev/null || return 0
    chmod "$_mode" "$_f.fastboot.tmp" 2>/dev/null || true
    [ -n "$_label" ] && chsmack -a "$_label" "$_f.fastboot.tmp" 2>/dev/null || true
    mv -f "$_f.fastboot.tmp" "$_f" 2>/dev/null || return 0
    log "fastboot: patched $_f"
}
fastboot_apply() {
    fastboot_state=skipped
    mkdir -p "$FB_BACKUP" 2>/dev/null || true
    # 1) Qt V4 JIT on + AppLauncher remain-threshold 1 with the group gate:
    #    hold Groups 2-7 (SIGSTOP) while Group 1 renders the home screen,
    #    released by early-background exit (6.6s failsafe).  The file is
    #    rebuilt from its pristine backup (idempotent, no sed patterns):
    #    drop the QV4 exports and the stock launch line, append ours.
    if grep -q 'QV4_FORCE_INTERPRETER' /app/bin/AppLauncher.sh 2>/dev/null || \
       grep -q 'fastboot gate' /app/bin/AppLauncher.sh 2>/dev/null; then
        mkdir -p "$FB_BACKUP" 2>/dev/null || true
        _bak="$FB_BACKUP/_app_bin_AppLauncher.sh.orig"
        if [ ! -f "$_bak" ]; then io_copy /app/bin/AppLauncher.sh "$_bak" 2>/dev/null || true; fi
        if [ -f "$_bak" ]; then
            _label=$(getfattr -n security.SMACK64 --only-values /app/bin/AppLauncher.sh 2>/dev/null || true)
            _mode=$(stat -c '%a' /app/bin/AppLauncher.sh 2>/dev/null || echo 755)
            if grep -v 'QV4_NO_SSA=\|QV4_FORCE_INTERPRETER=\|^/app/bin/AppLauncher 3&' "$_bak" > /app/bin/AppLauncher.sh.fastboot.tmp 2>/dev/null; then
                printf '%s\n' '/usr/bin/nice -n -10 /app/bin/AppLauncher 1 &' >> /app/bin/AppLauncher.sh.fastboot.tmp
                # No SIGSTOP gate: measured in the VM, holding AppLauncher
                # until early-background exits serialises on the failsafe
                # (early-background needs AppLauncher running) and delays
                # BootComplete by ~6 s.  The group config + threshold 1 pace
                # the spawns without stopping the launcher itself.
                chmod "$_mode" /app/bin/AppLauncher.sh.fastboot.tmp 2>/dev/null || true
                [ -n "$_label" ] && chsmack -a "$_label" /app/bin/AppLauncher.sh.fastboot.tmp 2>/dev/null || true
                if mv -f /app/bin/AppLauncher.sh.fastboot.tmp /app/bin/AppLauncher.sh 2>/dev/null; then
                    fastboot_state=on
                    log "fastboot: AppLauncher.sh rebuilt (JIT on, threshold 1, gate appended)"
                fi
            fi
        fi
    fi
    # 2) Native AppLauncher group config.
    if [ -f "$PAYLOAD/applaunch-config.json" ]; then
        # Back up a pre-existing config only when it is not already ours
        # (cmp): a reinstall must not turn our own config into the "orig".
        if [ -f /rw_data/applaunch-config.json ] && [ ! -f "$FB_BACKUP/applaunch-config.json.orig" ] && ! cmp -s /rw_data/applaunch-config.json "$PAYLOAD/applaunch-config.json" 2>/dev/null; then
            io_copy /rw_data/applaunch-config.json "$FB_BACKUP/applaunch-config.json.orig" 2>/dev/null || true
        fi
        if io_copy "$PAYLOAD/applaunch-config.json" /rw_data/applaunch-config.json 2>/dev/null; then
            fastboot_state=on
            log "fastboot: applaunch-config.json installed"
        fi
    fi
    # 3) Async off-screen home pages (Advanced + Wide).
    for _q in "$QML_DIR/$ADV" "$QML_DIR/$WIDE"; do
        [ -f "$_q" ] || continue
        _fb_patch "$_q" \
            -e 's#//                asynchronous: AppHomeModel.currentHomeAdvancedPageIdx == index || index == 0 ? false : true;#                asynchronous: (index !== 0 \&\& AppHomeModel.currentHomeAdvancedPageIdx !== index)#' \
            -e 's#displayMarginBeginning: homepage.width\*(totalPagesNormalMode + 1)#displayMarginBeginning: 0#' \
            -e 's#homepage.positionViewAtIndex(2,ListView.Beginning)#// fastboot: avoid eager page-2 instantiation at boot#'
    done
    log "fastboot: state=$fastboot_state"
}
fastboot_apply

# ---- start daemon ------------------------------------------------------
daemon_status="not-started"
if command -v systemctl >/dev/null 2>&1; then
    systemctl daemon-reload >> "$LOG" 2>&1 || true
    if systemctl enable tweaks-daemon.service >> "$LOG" 2>&1; then
        if systemctl restart tweaks-daemon.service >> "$LOG" 2>&1; then
            daemon_status="systemd-ok"
        else
            daemon_status="systemd-restart-failed"
        fi
    else
        daemon_status="systemd-enable-failed"
    fi
fi
if [ "$daemon_status" != "systemd-ok" ]; then
    if [ -x "$RW_DIR/tweaks_daemon" ] && ! pidof tweaks_daemon >/dev/null 2>&1; then
        ( "$RW_DIR/tweaks_daemon" --port 8091 >> "$RW_DIR/daemon.log" 2>&1 & ) 2>/dev/null || true
        sleep 1
    fi
    if pidof tweaks_daemon >/dev/null 2>&1; then
        daemon_status="$daemon_status+manual"
    fi
fi
log "daemon=$daemon_status"

io_restore_root || fail "cannot restore root mount state"

# ---- restart AppHomeScreen --------------------------------------------
restart="not-attempted"
if [ "${SCOURGE_DEFER_UI_RESTART:-0}" = 1 ]; then
    # The master restarts AppHomeScreen once after every stage has installed,
    # instead of one restart per package (4-5 UI flickers per run, 2026-11-24).
    restart="deferred"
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
if command -v dbus-send >/dev/null 2>&1; then
    dbus-send --session --type=method_call --dest=com.lge.avn.applauncher /Request \
        com.lge.avn.applauncher.request.terminate int32:11 >> "$LOG" 2>&1 || true
    sleep 2
    restart="dbus-launch-failed"
    for i in 1 2 3; do
        if dbus-send --session --type=method_call --dest=com.lge.avn.applauncher /Request \
            com.lge.avn.applauncher.request.launch int32:11 \
            string:AppHomeScreen string:/app/bin/AppHomeScreen >> "$LOG" 2>&1; then
            restart="dbus-ok"
            break
        fi
        sleep 2
    done
else
    restart="dbus-send-missing"
fi
if [ "$restart" != "dbus-ok" ]; then
    for p in /proc/[0-9]*; do
        [ -r "$p/comm" ] || continue
        if [ "$(cat "$p/comm" 2>/dev/null)" = "AppHomeScreen" ]; then
            kill -TERM "${p#/proc/}" 2>/dev/null || true
        fi
    done
    restart="$restart (reboot required if UI does not return)"
fi
fi
log "restart=$restart"

# UI health gate: the tile/page install either leaves AppHomeScreen alive or not,
# and a dead home screen is a reboot loop the owner has to pull the stick out of.
# Watch it here; if it dies, put the previous QML back automatically and say so on
# the stick instead of shipping a black screen.
ui_after=unknown
_home_pid=""
for _t in 1 2 3 4 5 6 7 8 9 10; do
    sleep 1
    _home_pid=$(pidof AppHomeScreen 2>/dev/null || true)
    if [ -n "$_home_pid" ]; then ui_after=alive; else ui_after=dead; fi
    [ "$ui_after" = alive ] && [ "$_t" -ge 5 ] && break
done
log "ui health: state=$ui_after pid=${_home_pid:-none}"
if [ "$ui_after" != alive ]; then
    log "UI DID NOT COME BACK - rolling the home-screen QML back"
    for f in "$ADV" "$WIDE" "$ALL" "$SETUP" "$CUSTOM" "$THEME"; do
        [ -f "$BACKUP_HU/$f" ] || continue
        io_copy "$BACKUP_HU/$f" "$QML_DIR/$f" >> "$LOG" 2>&1 || log "rollback failed: $f"
    done
    sync
    echo "ui_rollback=1" >> "$USB_DIR/tweaks_trace.log"
    ui_after=rolled-back
fi
sync

# The Reboot hard-reset fallback is only allowed to reach the micom service
# from the floor label.  Prove both the file exec label and the running
# process label; TWEAKS_DAEMON_SMACK is a test-only override for fake roots.
RUNNING_SMACK="${TWEAKS_DAEMON_SMACK:-}"
if [ -z "$RUNNING_SMACK" ]; then
    for _try in 1 2 3 4 5; do
        for p in /proc/[0-9]*; do
            [ -r "$p/comm" ] || continue
            if [ "$(cat "$p/comm" 2>/dev/null)" = "tweaks_daemon" ]; then
                RUNNING_SMACK=$(cat "$p/attr/current" 2>/dev/null | tr -d '\r\n')
                break
            fi
        done
        [ -n "$RUNNING_SMACK" ] && break
        sleep 1
    done
fi
smack_check=unknown
# "not running yet" is a deferred condition, not a failure: the daemon starts
# from systemd and the SMACK check runs within a second or two of it. Failing
# here is what produced the two-beep FAIL on 2026-11-22 while the tile and the
# daemon were actually fine (ui_after=alive). The master re-checks it at the end.
daemon_verify=ok
case "$DAEMON_SMACK" in
    "$SMACK_SELF")
        if [ -n "$RUNNING_SMACK" ]; then
            if [ "$RUNNING_SMACK" = "$SMACK_SELF" ]; then
                smack_check=ok
            else
                smack_check=mismatch
                log "SMACK MISMATCH: running tweaks_daemon='$RUNNING_SMACK' expected='$SMACK_SELF'"
            fi
        else
            log "SMACK UNKNOWN: tweaks_daemon is not running yet; deferred to the end of the run"
            smack_check=pending
            daemon_verify=pending
        fi
        ;;
    unverified)
        if [ "$RUNNING_SMACK" = "$SMACK_SELF" ]; then
            smack_check=ok
        elif [ -n "$RUNNING_SMACK" ]; then
            smack_check=mismatch
            log "SMACK MISMATCH: running tweaks_daemon='$RUNNING_SMACK' expected='$SMACK_SELF'"
        else
            log "SMACK UNKNOWN: tweaks_daemon file label unreadable and process not found; deferred"
            smack_check=pending
            daemon_verify=pending
        fi
        ;;
    *)
        smack_check=mismatch
        log "SMACK MISMATCH: tweaks_daemon file label='$DAEMON_SMACK' expected='$SMACK_SELF'"
        ;;
esac
if [ "$PERSIST_SMACK" != "$SMACK_SELF" ] && [ "$PERSIST_SMACK" != "absent" ] && [ "$PERSIST_SMACK" != "unverified" ]; then
    log "SMACK MISMATCH: tweaks_persist='$PERSIST_SMACK' expected='$SMACK_SELF'"
    smack_check=mismatch
fi
# PERSIST_SMACK=unverified is accepted only because the helper is exec'd by
# the daemon whose running label smack_check verifies (see set_exec_label):
# with no readable exec attribute the helper inherits the daemon's '_'
# context.  A readable wrong label above remains fatal.
final_status=OK
case "$smack_check" in
    ok) : ;;
    pending) final_status=DAEMON_UNVERIFIED ;;
    *) final_status=FAIL ;;
esac
# One probe at the end, always: "the page opens but nothing reacts" is the daemon,
# and the answer has to be on the stick rather than in a guess.
probe_tweaks "end of install (smack_check=$smack_check)"

# A rolled-back UI means the install did not survive the boot: report it as such,
# so the combo master stops here instead of carrying on into the next stage.
[ "${ui_after:-unknown}" = rolled-back ] && final_status=UI_ROLLED_BACK

result "status=$final_status" "variant=$adv_variant/$wide_variant/$all_variant/$setup_variant/$custom_variant" \
       "backup=$BACKUP_HU" "daemon=$daemon_status" "restart=$restart" \
       "smack_self=$SMACK_SELF" "smack=$DAEMON_SMACK" \
       "persist_smack=$PERSIST_SMACK" "daemon_smack=${RUNNING_SMACK:-none}" \
       "smack_check=$smack_check" "daemon_verify=${daemon_verify:-ok}" \
       "can_service=${CAN_SERVICE:-unset}" "can_source=$CAN_SOURCE" \
       "disclaimer=next-boot" "tzdata=$(cat "$RW_DIR/tzdata_version" 2>/dev/null | head -n 1)" \
       "ota_block=$(cfg_value ota_block 0)" "asset_warnings=$ASSET_WARNINGS" \
       "ui_after=${ui_after:-unknown}" "fastboot=${fastboot_state:-skipped}" "menus=${install_menus}" "menus_reason=${menus_reason:-clean}" \
       "menus_dropped=$(printf '%s' "${_lost_blocks:-none}" | sed 's/ /,/g')" "trace=$USB_DIR/tweaks_trace.log" "log=$LOG"
log "=== tweaks payload done ==="
# DAEMON_UNVERIFIED is deferred, not failed: the master re-checks the daemon at
# the end of the run. Exiting 1 here is what produced the two-beep stop.
case "$final_status" in
    OK|DAEMON_UNVERIFIED) exit 0 ;;
    *) exit 1 ;;
esac
exit 0
