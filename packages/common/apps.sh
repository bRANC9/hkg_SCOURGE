#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# apps.sh — app registrations for the SCOURGE launcher.
#
# Every package that ships a launcher page also ships ONE manifest,
# apps/<id>.app (key=value, one per line):
#
#   id=can
#   title=CAN monitor
#   detail=Signals · frames · live trace
#   glyph=CAN
#   page=CanPage.qml
#   component=cand
#   order=60
#
# The installer registers it with apps_register (which copies the manifest into
# <qml>/apps/ on the unit) and calls apps_generate.  The launcher never keeps a
# hardcoded catalog: the GENERATED section of HomeScreen/ScourgeAppsRegistry.qml is
# rewritten from the
# installed manifests, so adding an app is a manifest + a page file, nothing else.
#
# Why a generation step and not a directory scan in QML: the unit runs Qt 5.15
# without Qt.labs.folderlistmodel, so QML cannot list a directory.  The generated
# file is a plain QML array literal - no JSON parser needed on the unit, and no
# awk (the unit's awk aborts, see packages/ambient/scripts/qml_inject.sh).

APPS_DIR_NAME="apps"
# The catalog is generated INSIDE the registry file, between these markers.  A
# separate generated type would have to be instantiated inside a QtObject, which
# has no default property: that is a QML error that takes the home screen down
# with it (black screen, 2026-12-03 in the car).
APPS_REGISTRY_NAME="HomeScreen/ScourgeAppsRegistry.qml"
APPS_MARK_BEGIN="    // >>> GENERATED (apps_generate) - do not edit between the markers"
APPS_MARK_END="    // <<< GENERATED"
APPS_REQUIRED="id title glyph page order"

# app_field <manifest> <key> -> value (empty when absent)
app_field() {
    sed -n "s/^$2=//p" "${1:-/dev/null}" 2>/dev/null | head -n 1
}

# apps_register <qml-dir> <manifest> -> copies the manifest into <qml-dir>/apps/
apps_register() {
    _ar_qml=${1:-}
    _ar_src=${2:-}
    [ -n "$_ar_qml" ] && [ -f "$_ar_src" ] || return 1
    _ar_id=$(app_field "$_ar_src" id)
    [ -n "$_ar_id" ] || return 1
    mkdir -p "$_ar_qml/$APPS_DIR_NAME" || return 1
    cp -f "$_ar_src" "$_ar_qml/$APPS_DIR_NAME/$_ar_id.app" || return 1
}

# apps_generate <qml-dir> [registry-source] -> rewrites the generated catalog
# section of <qml-dir>/HomeScreen/ScourgeAppsRegistry.qml.
# Only manifests whose page file exists are listed: a page that is not installed
# must not show up as a dead tile.  Order comes from the manifest's order= field.
apps_generate() {
    _ag_qml=${1:-}
    _ag_out="$_ag_qml/$APPS_REGISTRY_NAME"
    [ -n "$_ag_qml" ] || return 1
    # The rootfs is remounted read-only between install_io operations; the
    # catalog lives on it.  Re-open it for this one write (the test fixture
    # has no install_io.sh, hence the command check).
    command -v io_ensure_rw >/dev/null 2>&1 && { io_ensure_rw >> "${LOG:-/dev/null}" 2>&1 || true; }
    # No app directory is not an error: the catalog is simply empty.  Never touch
    # the registry before the marker checks below - an early truncate would wipe the
    # launcher's own file on a unit that has no manifests yet.
    _ag_staged=$(mktemp "${TMPDIR:-/tmp}/apps.XXXXXX") || return 1
    _ag_count=0
    _ag_skipped=""
    for _ag_file in "$_ag_qml/$APPS_DIR_NAME"/*.app; do
        [ -f "$_ag_file" ] || continue
        _ag_page=$(app_field "$_ag_file" page)
        _ag_id=$(app_field "$_ag_file" id)
        [ -n "$_ag_id" ] || continue
        if [ -z "$_ag_page" ] || [ ! -f "$_ag_qml/HomeScreen/$_ag_page" ]; then
            _ag_skipped="$_ag_skipped $_ag_id"
            continue
        fi
        _ag_order=$(app_field "$_ag_file" order)
        case "$_ag_order" in ''|*[!0-9]*) _ag_order=500 ;; esac
        printf '%s\t%s\n' "$_ag_order" "$_ag_file" >> "$_ag_staged"
        _ag_count=$((_ag_count + 1))
    done
    # Rewrite only the generated section of the registry: everything outside the
    # markers is the package's own QML and must survive untouched.
    _ag_src=${2:-$_ag_qml/$APPS_REGISTRY_NAME}
    [ -f "$_ag_src" ] || { rm -f "$_ag_staged"; return 1; }
    grep -qF "$APPS_MARK_BEGIN" "$_ag_src" || { rm -f "$_ag_staged"; return 1; }
    grep -qF "$APPS_MARK_END" "$_ag_src" || { rm -f "$_ag_staged"; return 1; }
    _ag_head=$(grep -n -F "$APPS_MARK_BEGIN" "$_ag_src" | head -n 1 | cut -d: -f1)
    _ag_tail=$(grep -n -F "$APPS_MARK_END" "$_ag_src" | head -n 1 | cut -d: -f1)
    [ -n "$_ag_head" ] && [ -n "$_ag_tail" ] && [ "$_ag_tail" -gt "$_ag_head" ] \
        || { rm -f "$_ag_staged"; return 1; }
    head -n "$_ag_head" "$_ag_src" > "$_ag_out.tmp" || { rm -f "$_ag_staged" "$_ag_out.tmp"; return 1; }
    # Two artefacts from one pass:
    #   the QML catalog (boot-time default) and apps.json (read at runtime by the hub
    #   so a new or removed app appears WITHOUT restarting AppHomeScreen).
    mkdir -p "$_ag_qml/$APPS_DIR_NAME" 2>/dev/null || true
    _ag_json="$_ag_qml/$APPS_DIR_NAME/apps.json"
    _ag_entries=$(mktemp "${TMPDIR:-/tmp}/appentries.XXXXXX") || { rm -f "$_ag_staged"; return 1; }
    {
        printf '%s\n' "$APPS_MARK_BEGIN"
        printf '%s\n' "    readonly property var catalog: ["
        if [ "$_ag_count" -gt 0 ]; then
            sort -n "$_ag_staged" 2>/dev/null | while IFS="$APPS_TAB" read -r _ag_o _ag_file; do
                [ -f "$_ag_file" ] || continue
                _ag_id=$(app_field "$_ag_file" id)
                _ag_title=$(app_field "$_ag_file" title)
                _ag_detail=$(app_field "$_ag_file" detail)
                _ag_glyph=$(app_field "$_ag_file" glyph)
                _ag_page=$(app_field "$_ag_file" page)
                _ag_signal=$(app_field "$_ag_file" signalIcon)
                _ag_icon=$(app_field "$_ag_file" icon)
                _ag_line="        { id: \"$_ag_id\", title: \"$_ag_title\", glyph: \"$_ag_glyph\", page: \"$_ag_page\""
                [ -z "$_ag_detail" ] || _ag_line="$_ag_line, detail: \"$_ag_detail\""
                [ -z "$_ag_icon" ] || _ag_line="$_ag_line, icon: \"$_ag_icon\""
                [ "$_ag_signal" = "1" ] && _ag_line="$_ag_line, signalIcon: true"
                printf '%s },%s\n' "$_ag_line" ""
                _ag_json_line="  {\"id\":\"$_ag_id\",\"title\":\"$_ag_title\",\"glyph\":\"$_ag_glyph\",\"page\":\"$_ag_page\""
                [ -z "$_ag_detail" ] || _ag_json_line="$_ag_json_line,\"detail\":\"$_ag_detail\""
                [ -z "$_ag_icon" ] || _ag_json_line="$_ag_json_line,\"icon\":\"$_ag_icon\""
                [ "$_ag_signal" = "1" ] && _ag_json_line="$_ag_json_line,\"signalIcon\":true"
                printf '%s}\n' "$_ag_json_line" >> "$_ag_entries"
            done
        fi
        printf '%s\n' "    ]"
    } >> "$_ag_out.tmp" || { rm -f "$_ag_staged" "$_ag_entries" "$_ag_out.tmp"; return 1; }
    tail -n +"$_ag_tail" "$_ag_src" >> "$_ag_out.tmp" || { rm -f "$_ag_staged" "$_ag_entries" "$_ag_out.tmp"; return 1; }
    mv -f "$_ag_out.tmp" "$_ag_out" || { rm -f "$_ag_staged" "$_ag_entries"; return 1; }
    {
        printf '%s\n' "["
        [ ! -s "$_ag_entries" ] || sed -e '$!s/$/,/' "$_ag_entries"
        printf '%s\n' "]"
    } > "$_ag_json.tmp" 2>/dev/null && mv -f "$_ag_json.tmp" "$_ag_json" 2>/dev/null \
        || { rm -f "$_ag_json.tmp"; return 1; }
    rm -f "$_ag_staged" "$_ag_entries"
    app_registry_count=$_ag_count
    app_registry_skipped=${_ag_skipped# }
}

# apps_install_bundle <payload-qml-dir> <qml-dir> -> registers every manifest this
# bundle ships for the launcher and regenerates the catalog.  Returns 1 when the
# catalog write failed; the caller logs it (a page still works from its OEM tile,
# so this must not fail the whole stage).
apps_install_bundle() {
    _ab_payload=${1:-}
    _ab_qml=${2:-}
    _ab_registry="$_ab_payload/HomeScreen/ScourgeAppsRegistry.qml"
    app_bundle_registered=0
    [ -d "$_ab_payload/$APPS_DIR_NAME" ] || return 0
    # The catalog lives on the read-only rootfs; a stage that already restored it
    # must re-open it for this one write (install_io.sh owns the contract).
    command -v io_ensure_rw >/dev/null 2>&1 && { io_ensure_rw >> "${LOG:-/dev/null}" 2>&1 || true; }
    [ -n "$_ab_qml" ] || return 1
    for _ab_m in "$_ab_payload/$APPS_DIR_NAME"/*.app; do
        [ -f "$_ab_m" ] || continue
        apps_register "$_ab_qml" "$_ab_m" && app_bundle_registered=$((app_bundle_registered + 1))
    done
    if [ -f "$_ab_registry" ]; then
        apps_generate "$_ab_qml" "$_ab_registry"
    else
        apps_generate "$_ab_qml" "$_ab_qml/$APPS_REGISTRY_NAME"
    fi
}

# apps_list <qml-dir> -> "id" per line, from the installed manifests.
apps_list() {
    for _al_file in "${1:-}/$APPS_DIR_NAME"/*.app; do
        [ -f "$_al_file" ] || continue
        app_field "$_al_file" id
    done
}
APPS_TAB=$(printf '\t')
