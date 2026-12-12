#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Fastboot (Tier 1) apply/revert, shared by the tweaks installer and the
# tweaks daemon's fastboot toggle.  Measured Gen5W_L boot bottlenecks:
# stock AppLauncher.sh forces the QV4 interpreter, AppLauncher spawns
# every app group at once and starves the home screen, and the home QML
# instantiates all pages synchronously.  Every patched file is backed up
# first (backup/fastboot/); revert puts the stock files back.
#
# Usage: fastboot.sh apply|revert
# Env: RW_DIR (default /rw_data/tweaks), QML_DIR, PAYLOAD (config source),
#      ADV, WIDE.  Prints "fastboot=on" (apply), "fastboot=off" (revert)
#      or "fastboot=skipped" as its last line.
set -u
RW_DIR=${RW_DIR:-/rw_data/tweaks}
QML_DIR=${QML_DIR:-/app/share/AppHomeScreen/qml_eco3.0}
ADV=${ADV:-HomeScreen/QHMI_HomeScreenMain_Advanced.qml}
WIDE=${WIDE:-HomeScreen/QHMI_HomeScreenMain_Wide.qml}
FB_BACKUP="$RW_DIR/backup/fastboot"
FB_STATE=skipped
# /app is on the read-only rootfs: remount rw for the patch window and
# restore ro on exit (the daemon and installer both run as root here).
FB_RO=0
mount -o remount,rw / 2>/dev/null && FB_RO=1 || true
trap '[ "$FB_RO" = 1 ] && mount -o remount,ro / 2>/dev/null; true' EXIT

_fb_patch() {
    _f=$1; shift
    [ -f "$_f" ] || return 0
    mkdir -p "$FB_BACKUP" 2>/dev/null || return 0
    _bak="$FB_BACKUP/$(echo "$_f" | tr '/' '_').orig"
    if [ ! -f "$_bak" ]; then cp -f "$_f" "$_bak" 2>/dev/null || return 0; fi
    _label=$(getfattr -n security.SMACK64 --only-values "$_f" 2>/dev/null || true)
    _mode=$(stat -c '%a' "$_f" 2>/dev/null || echo 644)
    sed "$@" "$_f" > "$_f.fastboot.tmp" 2>/dev/null || return 0
    chmod "$_mode" "$_f.fastboot.tmp" 2>/dev/null || true
    [ -n "$_label" ] && chsmack -a "$_label" "$_f.fastboot.tmp" 2>/dev/null || true
    mv -f "$_f.fastboot.tmp" "$_f" 2>/dev/null || return 0
    echo "fastboot: patched $_f"
}

fb_apply() {
    mkdir -p "$FB_BACKUP" 2>/dev/null || true
    # Already patched (reinstall): the QV4 exports are gone - report the
    # applied state instead of skipped.
    if [ -f /app/bin/AppLauncher.sh ] && ! grep -q QV4_FORCE_INTERPRETER /app/bin/AppLauncher.sh 2>/dev/null; then
        FB_STATE=on
    fi
    # 1) Qt V4 JIT on + AppLauncher remain-threshold 1 (no SIGSTOP gate:
    #    holding AppLauncher until early-background exits serialises on
    #    the failsafe - measured +6 s BootComplete in the VM A/B).
    #    Rebuilt from the pristine backup, so re-runs are idempotent.
    if grep -q 'QV4_FORCE_INTERPRETER' /app/bin/AppLauncher.sh 2>/dev/null || \
       grep -q 'fastboot gate' /app/bin/AppLauncher.sh 2>/dev/null; then
        _bak="$FB_BACKUP/_app_bin_AppLauncher.sh.orig"
        if [ ! -f "$_bak" ]; then cp -f /app/bin/AppLauncher.sh "$_bak" 2>/dev/null || true; fi
        if [ -f "$_bak" ]; then
            _label=$(getfattr -n security.SMACK64 --only-values /app/bin/AppLauncher.sh 2>/dev/null || true)
            _mode=$(stat -c '%a' /app/bin/AppLauncher.sh 2>/dev/null || echo 755)
            if grep -v 'QV4_NO_SSA=\|QV4_FORCE_INTERPRETER=\|^/app/bin/AppLauncher 3&' "$_bak" > /app/bin/AppLauncher.sh.fastboot.tmp 2>/dev/null; then
                printf '%s\n' '/usr/bin/nice -n -10 /app/bin/AppLauncher 1 &' >> /app/bin/AppLauncher.sh.fastboot.tmp
                chmod "$_mode" /app/bin/AppLauncher.sh.fastboot.tmp 2>/dev/null || true
                [ -n "$_label" ] && chsmack -a "$_label" /app/bin/AppLauncher.sh.fastboot.tmp 2>/dev/null || true
                if mv -f /app/bin/AppLauncher.sh.fastboot.tmp /app/bin/AppLauncher.sh 2>/dev/null; then
                    FB_STATE=on
                    echo "fastboot: AppLauncher.sh rebuilt (JIT on, threshold 1)"
                fi
            fi
        fi
    fi
    # 2) Native AppLauncher group config (backup only a foreignpre-existing
    #    config, never our own on reinstall).
    _cfg_src=${PAYLOAD:-}/applaunch-config.json
    [ -f "$_cfg_src" ] || _cfg_src="$(dirname "$0")/applaunch-config.json"
    if [ -f "$_cfg_src" ]; then
        if [ -f /rw_data/applaunch-config.json ] && [ ! -f "$FB_BACKUP/applaunch-config.json.orig" ] && ! cmp -s /rw_data/applaunch-config.json "$_cfg_src" 2>/dev/null; then
            cp -f /rw_data/applaunch-config.json "$FB_BACKUP/applaunch-config.json.orig" 2>/dev/null || true
        fi
        if cp -f "$_cfg_src" /rw_data/applaunch-config.json 2>/dev/null; then
            FB_STATE=on
            echo "fastboot: applaunch-config.json installed"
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
    echo "fastboot=$FB_STATE"
}

fb_revert() {
    # AppLauncher.sh back to stock.
    if [ -f "$FB_BACKUP/_app_bin_AppLauncher.sh.orig" ]; then
        cp -f "$FB_BACKUP/_app_bin_AppLauncher.sh.orig" /app/bin/AppLauncher.sh 2>/dev/null && chmod 755 /app/bin/AppLauncher.sh 2>/dev/null || true
        echo "fastboot: AppLauncher.sh restored"
    fi
    # Group config: a backed-up foreign original goes back, else ours goes.
    if [ -f "$FB_BACKUP/applaunch-config.json.orig" ]; then
        cp -f "$FB_BACKUP/applaunch-config.json.orig" /rw_data/applaunch-config.json 2>/dev/null || true
    else
        rm -f /rw_data/applaunch-config.json 2>/dev/null || true
    fi
    # Home QML back to the pre-patch originals.
    for _q in "$ADV" "$WIDE"; do
        _bak="$FB_BACKUP/$(echo "/app/share/AppHomeScreen/qml_eco3.0/$_q" | tr '/' '_').orig"
        [ -f "$_bak" ] || continue
        _label=$(getfattr -n security.SMACK64 --only-values "$QML_DIR/$_q" 2>/dev/null || true)
        mkdir -p "$(dirname "$QML_DIR/$_q")" 2>/dev/null || true
        cp -f "$_bak" "$QML_DIR/$_q" 2>/dev/null || continue
        chmod 644 "$QML_DIR/$_q" 2>/dev/null || true
        [ -n "$_label" ] && chsmack -a "$_label" "$QML_DIR/$_q" 2>/dev/null || true
        echo "fastboot: restored $_q"
    done
    echo "fastboot=off"
}

case "$1" in
    apply) fb_apply ;;
    revert) fb_revert ;;
    *) echo "usage: fastboot.sh apply|revert" >&2; exit 2 ;;
esac
