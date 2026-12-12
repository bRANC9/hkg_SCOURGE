#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# components.sh — the ONE registry of SCOURGE components, the shared
# home-screen blocks each of them owns, and the dependency edges between them.
#
# Why this file exists (2026-12-02): the five home-screen menu files are shared by
# every package.  battery, wifi and tweaks install them as a whole prebuilt
# variant ("this bundle's tile set"), while ambient, fake-engine and cand inject a
# brace-matched block into the live file.  A variant swap therefore deletes every
# block its build matrix did not know about: the 14:53 wifi run dropped the
# SCOURGE launcher card (SCOURGE_APPS_CAROUSEL_260128), the ambient and the
# engine-sound tiles from a car that had all three installed, and nothing put them
# back because cand was not in that bundle's STAGE_ORDER.
#
# The lesson: the decision cannot be MODE-driven ("MODE=all assumes every package
# is in the bundle" is exactly the assumption that broke).  It has to be
# data-driven: compare the blocks the live file carries with the blocks the staged
# file carries, and keep the live file when it owns something the staged one
# cannot re-inject.
#
# Registry format, one component per line, '|' separated:
#   component|package|requires (space separated, '-' for none)|menu blocks owned
#
# A requirement prefixed with '?' is a RUNTIME dependency: the component needs that
# capability on the unit, but this bundle does not have to carry it (aa and carplay
# ride the vintage WiFi/BT stack, wifi1b can be installed standalone beside a WiFi
# app that another bundle installed).  compose.sh fails on a missing hard
# requirement and prints a note for a missing soft one.
# Keep the block column complete: a missing marker is a silently deleted feature.
# No awk, no python: the unit's awk aborts (see packages/ambient/scripts/qml_inject.sh).

SCOURGE_COMPONENTS='
wifi-core|wifi|-|WIFI_PAYLOAD_260128 SCOURGE_PROJECTION_PAGE_260128
wifi-bt|wifi|wifi-core|-
battery|battery|-|BATTERY_PAYLOAD_260128 HELLO_PAYLOAD_260128
tweaks|tweaks|-|TWEAKS_PAYLOAD_260128 REBOOT_PAYLOAD_260128 TWEAKS_DISCLAIMER_260128
ambient|ambient|-|AMBIENT_PAYLOAD_260128 AMBIENT_TILE_V2
fake-engine|fake-engine|-|FAKE_ENGINE_PAYLOAD_260128 FAKE_ENGINE_TILE_V2 FAKE_ENGINE_TILE_V2_FALLBACK
cand|cand|-|CAND_PAYLOAD_260128 CAND_CARD_260128 CAND_PAGE_260128 CAND_TILE_260128 SCOURGE_APPS_HUB_260128 SCOURGE_APPS_CAROUSEL_260128
launcher|launcher|-|SCOURGE_LAUNCHER_260128 SCOURGE_LAUNCHER_CARD_260128 SCOURGE_STORE_260128
aa-boot|aa|?wifi-core ?wifi-bt|-
carplay|wifi1b|?wifi-core ?wifi-bt|WIFI1B_PAYLOAD_260128
java|java|-|-
hudnav|hudnav|-|-
projection|projection|hudnav|-
migrate|migrate|?wifi-core ?wifi1b|-
clean|clean|-|SCOURGE_CLEAN_260128
'

# components_rows — normalised registry, one row per line.
components_rows() {
    while IFS='|' read -r _cr_c _cr_p _cr_req _cr_b; do
        case "${_cr_c:-}" in ''|'#'*) continue ;; esac
        printf '%s|%s|%s|%s\n' "$_cr_c" "$_cr_p" "${_cr_req:--}" "${_cr_b:--}"
    done <<EOF
$SCOURGE_COMPONENTS
EOF
}

# component_package <component> -> providing package (empty when unknown).
component_package() {
    components_rows | while IFS='|' read -r _cp_c _cp_p _cp_r _cp_b; do
        [ "$_cp_c" = "${1:-}" ] && { printf '%s' "$_cp_p"; break; }
    done
}

# component_requires <component> -> space separated component list.
component_requires() {
    components_rows | while IFS='|' read -r _cq_c _cq_p _cq_r _cq_b; do
        [ "$_cq_c" = "${1:-}" ] || continue
        [ "$_cq_r" = "-" ] || printf '%s' "$_cq_r"
        break
    done
}

# package_components <package> -> space separated component list.
package_components() {
    components_rows | while IFS='|' read -r _pc_c _pc_p _pc_r _pc_b; do
        [ "$_pc_p" = "${1:-}" ] && printf '%s ' "$_pc_c"
    done
}

# package_requires <package> -> union of its components' requirements, minus the
# ones this package provides itself (wifi-bt requires wifi-core; that is internal).
package_requires() {
    _pr_out=""
    _pr_own=$(package_components "${1:-}")
    for _pr_c in $_pr_own; do
        for _pr_d in $(component_requires "$_pr_c"); do
            case " $_pr_own " in *" $_pr_d "*) continue ;; esac
            case " $_pr_out " in *" $_pr_d "*) continue ;; esac
            _pr_out="$_pr_out $_pr_d"
        done
    done
    printf '%s' "${_pr_out# }"
}

# package_blocks <package> -> space separated menu markers it owns.
package_blocks() {
    components_rows | while IFS='|' read -r _pb_c _pb_p _pb_r _pb_b; do
        [ "$_pb_p" = "${1:-}" ] || continue
        [ "$_pb_b" = "-" ] || printf '%s ' "$_pb_b"
    done
}

# The launcher runs FIRST: it installs the app host (the hub page, the registry and
# an empty catalog), and every app package after it only registers a manifest and
# regenerates the catalog (packages/common/apps.sh).  Its carousel card is the one
# thing that must survive the menu swaps, so the card is re-ensured by a separate
# step after the last stage (combo master -> combo/launcher/card.sh), not by the
# install order.
#
# Packages here must run after every menu-swapping stage, even when nothing
# requires them: they inject a block into the live file and a later whole-file swap
# would drop it.  menu_swap_verdict() already protects the block, but running last
# keeps the result identical to a hand-run install.
SCOURGE_ORDER_BASE="launcher battery wifi aa tweaks ambient fake-engine wifi1b migrate java cand hudnav projection button-gate applauncher dmclient-gate"
# cand is last among menu writers; AA bootstrap is the final install stage.
SCOURGE_ORDER_TAIL="cand aa"

# components_order <package>... -> install order: dependencies first, canonical
# order otherwise, tail last.  The canonical order is the tie-break between
# independent packages (battery rewrites the menu file first, tweaks patches on
# top of it); a requirement overrides it.  Unknown names keep their input order at
# the end.  A cycle emits what is left instead of looping; components_missing()
# reports the real problem.
components_order() {
    _co_remaining="$*"
    _co_sorted=""
    _co_pool=$SCOURGE_ORDER_BASE
    for _co_x in $_co_remaining; do
        case " $_co_pool " in *" $_co_x "*) continue ;; esac
        _co_pool="$_co_pool $_co_x"
    done
    _co_rounds=0
    while [ -n "$_co_remaining" ] && [ "$_co_rounds" -lt 64 ]; do
        _co_rounds=$((_co_rounds + 1))
        _co_progress=0
        for _co_pkg in $_co_pool; do
            case " $_co_remaining " in *" $_co_pkg "*) ;; *) continue ;; esac
            _co_blocked=0
            for _co_dep in $(package_requires "$_co_pkg"); do
                _co_provider=$(component_package "${_co_dep#\?}")
                [ -n "$_co_provider" ] || continue
                [ "$_co_provider" = "$_co_pkg" ] && continue
                case " $_co_remaining " in
                    *" $_co_provider "*) _co_blocked=1 ;;
                esac
            done
            [ "$_co_blocked" = 1 ] && continue
            _co_sorted="$_co_sorted $_co_pkg"
            _co_progress=1
            _co_rest=""
            for _co_x in $_co_remaining; do
                [ "$_co_x" = "$_co_pkg" ] || _co_rest="$_co_rest $_co_x"
            done
            _co_remaining="$_co_rest"
        done
        [ "$_co_progress" = 1 ] || break
    done
    _co_sorted="$_co_sorted $_co_remaining"
    for _co_pkg in $_co_sorted; do
        case " $SCOURGE_ORDER_TAIL " in *" $_co_pkg "*) continue ;; esac
        printf '%s\n' "$_co_pkg"
    done
    # Emit the tail in its declared sequence, not in canonical/package order.
    for _co_pkg in $SCOURGE_ORDER_TAIL; do
        case " $_co_sorted " in *" $_co_pkg "*) printf '%s\n' "$_co_pkg" ;; esac
    done
}

# components_missing <package>... -> "pkg:component:provider" per unmet HARD
# requirement (the ones without a leading '?').
components_missing() {
    for _cm_pkg in "$@"; do
        for _cm_dep in $(package_requires "$_cm_pkg"); do
            case "$_cm_dep" in \?*) continue ;; esac
            _cm_provider=$(component_package "$_cm_dep")
            if [ -z "$_cm_provider" ]; then
                printf '%s:%s:unknown\n' "$_cm_pkg" "$_cm_dep"
                continue
            fi
            _cm_found=0
            for _cm_sel in "$@"; do
                [ "$_cm_sel" = "$_cm_provider" ] && _cm_found=1
            done
            [ "$_cm_found" = 1 ] || printf '%s:%s:%s\n' "$_cm_pkg" "$_cm_dep" "$_cm_provider"
        done
    done
}

# components_soft_missing <package>... -> "pkg:component:provider" per unmet
# RUNTIME requirement ('?' prefixed): a note for the packager, not a failure.
components_soft_missing() {
    for _cs_pkg in "$@"; do
        for _cs_dep in $(package_requires "$_cs_pkg"); do
            case "$_cs_dep" in \?*) ;; *) continue ;; esac
            _cs_dep=${_cs_dep#\?}
            _cs_provider=$(component_package "$_cs_dep")
            if [ -z "$_cs_provider" ]; then
                printf '%s:%s:unknown\n' "$_cs_pkg" "$_cs_dep"
                continue
            fi
            _cs_found=0
            for _cs_sel in "$@"; do
                [ "$_cs_sel" = "$_cs_provider" ] && _cs_found=1
            done
            [ "$_cs_found" = 1 ] || printf '%s:%s:%s\n' "$_cs_pkg" "$_cs_dep" "$_cs_provider"
        done
    done
}

# The marker universe of the shared menu files, derived from the registry.
SCOURGE_MENU_MARKERS=$(components_rows | while IFS='|' read -r _sm_c _sm_p _sm_r _sm_b; do
    [ "$_sm_b" = "-" ] || printf '%s\n' "$_sm_b"
done)

# menu_markers_present <file> -> markers the file carries.
menu_markers_present() {
    _mp_out=""
    [ -f "${1:-}" ] || { printf ''; return 0; }
    for _mp_m in $SCOURGE_MENU_MARKERS; do
        grep -q -F -- "$_mp_m" "$1" 2>/dev/null && _mp_out="$_mp_out $_mp_m"
    done
    printf '%s' "${_mp_out# }"
}

# menu_markers_not_owned_by_package <file> <package> -> registered markers present
# on the file that belong to components provided by other packages.
menu_markers_not_owned_by_package() {
    _mop_file=${1:-}
    _mop_package=${2:-}
    _mop_owned=" $(package_blocks "$_mop_package") "
    _mop_out=""
    for _mop_marker in $(menu_markers_present "$_mop_file"); do
        case "$_mop_owned" in *" $_mop_marker "*) continue ;; esac
        _mop_out="$_mop_out $_mop_marker"
    done
    printf '%s' "${_mop_out# }"
}

# menu_markers_lost <live-file> <staged-file> -> what a whole-file swap deletes.
menu_markers_lost() {
    _ml_out=""
    [ -f "${1:-}" ] && [ -f "${2:-}" ] || { printf ''; return 0; }
    for _ml_m in $SCOURGE_MENU_MARKERS; do
        grep -q -F -- "$_ml_m" "$1" 2>/dev/null || continue
        grep -q -F -- "$_ml_m" "$2" 2>/dev/null && continue
        _ml_out="$_ml_out $_ml_m"
    done
    printf '%s' "${_ml_out# }"
}

# menu_swap_verdict <live> <staged> <own-marker> <force 0|1> <subset 0|1>
# Prints "keep:<reason>" or "install:<reason>".
#   force_menu   — an explicit force_menu file on the stick overrides everything
#   subset       — subset run over a screen that already carries this tile
#   foreign      — the live file owns blocks the staged file cannot re-inject
#   own_missing  — a swap is required for this package's own tile; blocks are lost
#   clean        — nothing to lose
menu_swap_verdict() {
    _sv_live=${1:-}
    _sv_staged=${2:-}
    _sv_own=${3:-}
    _sv_force=${4:-0}
    _sv_subset=${5:-0}
    _sv_lost=$(menu_markers_lost "$_sv_live" "$_sv_staged")
    _sv_has_own=0
    if [ -n "$_sv_own" ] && [ -f "$_sv_live" ] && grep -q -F -- "$_sv_own" "$_sv_live" 2>/dev/null; then
        _sv_has_own=1
    fi
    if [ "$_sv_force" = 1 ]; then
        printf 'install:force_menu'
    elif [ "$_sv_subset" = 1 ] && [ "$_sv_has_own" = 1 ]; then
        printf 'keep:subset'
    elif [ -n "$_sv_lost" ] && [ "$_sv_has_own" = 1 ]; then
        printf 'keep:foreign'
    elif [ -n "$_sv_lost" ]; then
        printf 'install:own_missing'
    else
        printf 'install:clean'
    fi
}
