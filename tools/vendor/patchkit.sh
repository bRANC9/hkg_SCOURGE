#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Vendor-derivation patch kit.
#
# The vendor files of this head unit (QML pages, daemons, firmware) are not ours
# to redistribute: shipping a modified copy of one is a derivative work.  What
# we can redistribute is OUR delta plus the hashes that pin the base.  So every
# artifact that started life as a vendor file is stored as a unified diff and
# applied, on the owner's own dump, at build time.
#
#   tools/vendor/patchkit.sh mk    <vendor-stock> <our-file> <out.patch>
#   tools/vendor/patchkit.sh apply <vendor-stock> <in.patch> <out-file>
#   tools/vendor/patchkit.sh check <tracked-root> <vendor-root>
#
# mk writes <out.patch> plus <out.patch>.sha256 (base and result digests).
# apply fails closed when the base does not match: a different firmware build
# must not be patched blindly.  check lists tracked files that are byte-equal
# to, or derived from, a vendor file and therefore must not be committed whole.
set -euo pipefail
cmd=${1:-}
case "$cmd" in
mk)
    [ $# -eq 4 ] || { echo "usage: $0 mk <vendor-stock> <our-file> <out.patch>" >&2; exit 2; }
    base=$2; ours=$3; out=$4
    [ -f "$base" ] && [ -f "$ours" ] || { echo "missing input" >&2; exit 1; }
    mkdir -p "$(dirname -- "$out")"
    diff -u --label "a/$(basename "$base")" --label "b/$(basename "$base")" "$base" "$ours" > "$out" || true
    {
        printf "base_sha256=%s\n" "$(sha256sum "$base" | cut -d" " -f1)"
        printf "result_sha256=%s\n" "$(sha256sum "$ours" | cut -d" " -f1)"
        printf "base=%s\n" "$base"
        printf "artifact=%s\n" "$ours"
        printf "sub=%s\n" "${ours##*qml_eco3.0/}"
    } > "$out.sha256"
    printf "%s: %s lines, %s base %s\n" "$out" "$(wc -l < "$out")" \
        "$(grep -c "^[+-][^+-]" "$out" || true)" "$(sed -n "s/^base_sha256=//p" "$out.sha256")"
    ;;
apply)
    [ $# -eq 4 ] || { echo "usage: $0 apply <vendor-stock> <in.patch> <out-file>" >&2; exit 2; }
    base=$2; patchfile=$3; out=$4
    [ -f "$base" ] && [ -f "$patchfile" ] || { echo "missing input" >&2; exit 1; }
    want=$(sed -n "s/^base_sha256=//p" "$patchfile.sha256" 2>/dev/null || true)
    have=$(sha256sum "$base" | cut -d" " -f1)
    if [ -n "$want" ] && [ "$want" != "$have" ]; then
        echo "refusing: base digest $have does not match the pinned $want" >&2; exit 3
    fi
    cp -f "$base" "$out"
    patch --batch --forward -p0 -i "$patchfile" -o "$out.patched" "$out" >/dev/null
    mv -f "$out.patched" "$out"
    got=$(sha256sum "$out" | cut -d" " -f1)
    expect=$(sed -n "s/^result_sha256=//p" "$patchfile.sha256" 2>/dev/null || true)
    if [ -n "$expect" ] && [ "$got" != "$expect" ]; then
        echo "patched result digest $got does not match the pinned $expect" >&2; exit 4
    fi
    echo "ok: $out ($got)"
    ;;
check)
    [ $# -eq 3 ] || { echo "usage: $0 check <tracked-root> <vendor-root>" >&2; exit 2; }
    tracked=$2; vendor=$3; bad=0
    # Family match: our variants carry an extra dot-segment
    # (QHMI_HomeScreenMain_Advanced.wifi.qml derives from the vendor
    # QHMI_HomeScreenMain_Advanced.qml), so the same-name test alone misses them.
    while IFS= read -r f; do
        rel=${f#"$tracked"/}
        if [ ! -f "$vendor/$rel" ]; then
            dir=$(dirname -- "$rel"); stem=$(basename -- "$rel")
            case "$stem" in
                *.*.*) short=${stem%%.*}.${stem##*.}
                       [ -f "$vendor/$dir/$short" ] && rel="$dir/$short" ;;
            esac
        fi
        [ -f "$vendor/$rel" ] || continue
        if cmp -s "$f" "$vendor/$rel"; then
            echo "COPY    ${f#"$tracked"/} (byte-identical to vendor $rel)"; bad=$((bad+1))
        else
            n=$(diff "$vendor/$rel" "$f" | grep -c "^[<>]" || true)
            v=$(wc -l < "$vendor/$rel")
            if [ "$v" -gt 0 ] && [ $((n * 100 / v)) -lt 60 ]; then
                echo "DERIVED ${f#"$tracked"/} (vs vendor $rel: $n of $v lines differ)"; bad=$((bad+1))
            fi
        fi
    done < <(find "$tracked" -type f 2>/dev/null)
    echo "flagged=$bad"; [ "$bad" -eq 0 ] ;;
mkall)
    # mkall <artifacts-root> <vendor-root> <out-dir>: patch every vendor-derived
    # artifact in the tree, so the whole package can be published as deltas.
    [ $# -eq 4 ] || { echo "usage: $0 mkall <artifacts-root> <vendor-root> <out-dir>" >&2; exit 2; }
    tracked=$2; vendor=$3; outdir=$4;
    mkdir -p "$outdir"; n=0
    while IFS= read -r f; do
        rel=${f#"$tracked"/}
        vrel=$rel
        if [ ! -f "$vendor/$vrel" ]; then
            dir=$(dirname -- "$vrel"); stem=$(basename -- "$vrel")
            case "$stem" in
                *.*.*) short=${stem%%.*}.${stem##*.}
                       [ -f "$vendor/$dir/$short" ] && vrel="$dir/$short" ;;
            esac
        fi
        [ -f "$vendor/$vrel" ] || continue
        cmp -s "$f" "$vendor/$vrel" && { echo "COPY skipped: $rel is the vendor file itself"; continue; }
        lines=$(diff "$vendor/$vrel" "$f" | grep -c "^[<>]" || true)
        v=$(wc -l < "$vendor/$vrel")
        [ "$v" -gt 0 ] || continue
        [ $((lines * 100 / v)) -lt 60 ] || continue
        name=$(printf "%s" "$rel" | tr "/" "_" | sed "s/\.qml$//")
        "$0" mk "$vendor/$vrel" "$f" "$outdir/$name.patch" >/dev/null
        n=$((n+1))
    done < <(find "$tracked" -type f -name "*.qml" 2>/dev/null)
    echo "$outdir: $n patch(es)"
    ;;
applyall)
    # applyall <artifacts-root> <vendor-root> <patches-dir>: rebuild the artifacts
    # from the owner's own dump plus our deltas, into artifacts-root (or a staging
    # copy of it passed as the first argument).  Use it in the build in place of
    # committing vendor-derived files.
    [ $# -eq 4 ] || { echo "usage: $0 applyall <artifacts-root> <vendor-root> <patches-dir>" >&2; exit 2; }
    tout=$2; vendor=$3; pdir=$4; n=0;
    for p in "$pdir"/*.patch; do
        [ -f "$p" ] || continue
        sub=$(sed -n "s/^sub=//p" "$p.sha256")
        [ -n "$sub" ] || { echo "FAILED $p (no sub= field)" >&2; exit 1; }
        rel="$tout/$sub"
        name=$(basename -- "$sub")
        vrel=$sub
        if [ ! -f "$vendor/$vrel" ]; then
            stem=${name%%.*}.${name##*.}
            vrel="$(dirname -- "$sub")/$stem"
        fi
        mkdir -p "$(dirname -- "$rel")"
        "$0" apply "$vendor/$vrel" "$p" "$rel" >/dev/null || { echo "FAILED $p" >&2; exit 1; }
        n=$((n+1))
    done
    echo "rebuilt $n file(s) under $tout"
    ;;
*)
    sed -n "2,16p" "$0"; exit 2 ;;
esac
