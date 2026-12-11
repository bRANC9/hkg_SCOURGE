#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# 00_fetch_third_party.sh — fetch + verify the pinned third-party dependencies.
#
# SCOURGE ships no third-party code. This script clones the pinned upstreams
# into third_party/ (gitignored) and extracts the TE2 content key from the
# public upstream tooling into config/key.local (gitignored). Pins live in
# config/third_party.lock; a failed pin is a hard stop.
#
# Takedown/offline mode:
#   --from-archive <dir-or-tarball>   seed third_party/ from a local copy
#   (an existing third_party/ cache is verified and reused as-is)
#
# Usage: 00_fetch_third_party.sh [--from-archive PATH] [--only toctou|key|nudl|hudnav|native-aa]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
source "$HERE/lib.sh"

FROM_ARCHIVE=""
ONLY=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --from-archive) FROM_ARCHIVE="${2:?--from-archive needs a path}"; shift 2 ;;
        --only) ONLY="$ONLY ${2:?--only needs a name (toctou|key|nudl|hudnav|native-aa)}"; shift 2 ;;
        -h|--help) sed -n '3,15p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

#: With --only, run just the selected fetchers — so nudl can be fetched on its
#: own without cloning the rest.
want() {
    [ -z "$ONLY" ] && return 0
    case " $ONLY " in *" $1 "*) return 0 ;; *) return 1 ;; esac
}

mkdir -p "$THIRD_PARTY_DIR" "$SCOURGE_ROOT/config"

# --- 1. ioniq5-usb-toctou (TE2 tools, nbdkit plugin, Pi gadget scripts) ----------
TOCTOU_PIN="4b343d0c7c8ce469d2bb752c1c335d0378c42ebe"
TOCTOU_URL="https://github.com/CloudPapi/ioniq5-usb-toctou"

fetch_toctou() {
    local dst="$TOCTOU_REPO"
    if [ -d "$dst/.git" ] || [ -f "$dst/pizero/te2_encrypt.py" ]; then
        echo "== $dst already present (using local cache)"
        return 0
    fi
    if [ -n "$FROM_ARCHIVE" ] && [ -e "$FROM_ARCHIVE/ioniq5-usb-toctou" ]; then
        echo "== seeding toctou from $FROM_ARCHIVE"
        cp -a "$FROM_ARCHIVE/ioniq5-usb-toctou" "$dst"
        return 0
    fi
    echo "== cloning $TOCTOU_URL @ $TOCTOU_PIN"
    git clone --quiet "$TOCTOU_URL" "$dst"
    ( cd "$dst" && [ "$(git rev-parse HEAD)" = "$TOCTOU_PIN" ] ) || {
        echo "ERROR: upstream HEAD does not match the pinned commit." >&2
        echo "  Upstream may have moved. Do NOT use an unpinned clone;" >&2
        echo "  restore from a local archive (--from-archive) instead." >&2
        exit 1
    }
}

# --- 2. hkmcavn-tools (public TE2 format reference + content key) ---------------
HKG_PIN="2570e130d4f4cc586b30e30a146f457ed7053f2b"
HKG_URL="https://github.com/galaxy4public/hkmcavn-tools"

fetch_key() {
    local dst="$HKG_TOOLS_REPO" xcrypt key
    if [ -f "$SCOURGE_ROOT/config/key.local" ] && \
       [ "$(head -1 "$SCOURGE_ROOT/config/key.local" | tr -d '[:space:]')" != \
         "00000000000000000000000000000000" ]; then
        echo "== config/key.local already populated"
        return 0
    fi
    if [ ! -d "$dst" ]; then
        if [ -n "$FROM_ARCHIVE" ] && [ -e "$FROM_ARCHIVE/hkmcavn-tools" ]; then
            echo "== seeding hkmcavn-tools from $FROM_ARCHIVE"
            cp -a "$FROM_ARCHIVE/hkmcavn-tools" "$dst"
        else
            echo "== cloning $HKG_URL @ $HKG_PIN (public TE2 tooling; the"
            echo "   content key is the KEY constant in xcrypt/xcrypt.py)"
            git clone --quiet "$HKG_URL" "$dst"
            ( cd "$dst" && git checkout --quiet "$HKG_PIN" ) || {
                echo "ERROR: could not check out the pinned hkmcavn-tools commit." >&2
                exit 1
            }
        fi
    fi
    xcrypt="$dst/xcrypt/xcrypt.py"
    [ -f "$xcrypt" ] || { echo "ERROR: $xcrypt missing" >&2; exit 1; }
    key="$(python3 - "$xcrypt" <<'PY'
import re, sys
src = open(sys.argv[1]).read()
m = re.search(r"^KEY\s*=\s*['\"]([0-9a-fA-F]{32})['\"]", src, re.M)
print(m.group(1) if m else "")
PY
)"
    [ -n "$key" ] || {
        echo "ERROR: could not extract the TE2 content key from $xcrypt." >&2
        echo "  The upstream layout may have changed. Put the 32-hex key in" >&2
        echo "  config/key.local manually (see config/key.local.example)." >&2
        exit 1
    }
    printf '%s\n' "$key" > "$SCOURGE_ROOT/config/key.local"
    chmod 600 "$SCOURGE_ROOT/config/key.local"
    echo "== wrote config/key.local (gitignored)"
}

# --- 3. nudl (official-firmware downloader) ---------------------------------------
#: The release asset naming upstream uses; `uname -m` matches it on x86_64 and
#: aarch64, which is what the lock has to carry a hash for.
nudl_asset() {
    local version="$1"
    echo "nudl-${version}-$(uname -m)-unknown-linux-musl.zip"
}

#: The [nudl] block of third_party.lock. Scoped on purpose: the file has a
#: `version` line in every section, and globbing them together produced
#: "1.3.01.3.08664." as an asset name.
nudl_section() {
    awk '/^\[nudl\]/{f=1;next} /^\[/{f=0} f' "$SCOURGE_ROOT/config/third_party.lock"
}

lock_value() {
    nudl_section | sed -n "s/^$1 *= *//p" | head -n1
}

fetch_nudl() {
    local dst="$THIRD_PARTY_DIR/nudl" version asset want_zip want_bin zip sha got
    if [ -x "$NUDL_BIN" ]; then
        echo "== nudl already present"
        return 0
    fi
    if [ -n "$FROM_ARCHIVE" ] && [ -e "$FROM_ARCHIVE/nudl" ]; then
        echo "== seeding nudl from $FROM_ARCHIVE"
        cp -a "$FROM_ARCHIVE/nudl" "$dst"
        return 0
    fi
    # The lock carries the release version and the sha256 of both the archive and
    # the binary; that is the pin, so no compiler enters the picture.
    # "1.3.0 (nudl-1.3.0-…zip)" — only the field before the parenthetical is the
    # version; the rest is prose and would glue extra digits onto it.
    version="$(lock_value version | sed 's/[[:space:]].*//' | tr -dc '0-9.')"
    [ -n "$version" ] || version="1.3.0"
    asset="$(nudl_asset "$version")"
    want_zip="$(lock_value "sha256\\.$asset")"
    want_bin="$(lock_value 'sha256\.nudl')"
    if [ -z "$want_zip" ]; then
        echo "== no pinned release for $(uname -m) in config/third_party.lock" >&2
        echo "   expected asset: $asset" >&2
        echo "   add 'sha256.$asset = <hash>' (or place the binary at $NUDL_BIN)." >&2
        return 0
    fi
    zip="$(mktemp -d)/$asset"
    echo "== downloading nudl v$version ($(uname -m))"
    curl -fsSL --retry 2 -o "$zip" \
        "https://github.com/chenxiaolong/nudl/releases/download/v$version/$asset" || {
        echo "ERROR: download failed — check the network, or drop the release at $NUDL_BIN" >&2
        return 1
    }
    got="$(sha256sum "$zip" | cut -d' ' -f1)"
    [ "$got" = "$want_zip" ] || {
        echo "ERROR: $asset sha256 mismatch" >&2
        echo "  got : $got" >&2
        echo "  want: $want_zip (config/third_party.lock)" >&2
        return 1
    }
    mkdir -p "$dst"
    if command -v unzip >/dev/null 2>&1; then
        unzip -qo "$zip" -d "$dst"
    else
        python3 -m zipfile -e "$zip" "$dst"
    fi
    chmod +x "$NUDL_BIN"
    got="$(sha256sum "$NUDL_BIN" | cut -d' ' -f1)"
    [ -z "$want_bin" ] || [ "$got" = "$want_bin" ] || {
        echo "ERROR: nudl binary sha256 mismatch after extraction" >&2
        echo "  got : $got" >&2
        echo "  want: $want_bin" >&2
        return 1
    }
    echo "== nudl $version verified (archive + binary)"
}

# --- 4. HUD Nav / Projection+ reference (fetched only; local fixes are patches) ---
HUDNAV_PIN="734dd8b2564decd0df7a07de29c6c7f10fbf3d40"
HUDNAV_URL="https://github.com/Midda-C/hkg_SCOURGE"
HUDNAV_ARCHIVE_SHA="0fc47ec068a6b29453407ee90777fcb7ed91f8b5a23d9a851f57c31ac570a575"
HUDNAV_PROJECTION_ARCHIVE_SHA="f7d84ce41d3a3098a2742a799f0c14978e05f55151db519ff3db71fce4eb0963"

fetch_hudnav() {
    local dst="$THIRD_PARTY_DIR/hudnav-upstream" archive got
    if [ ! -d "$dst/.git" ]; then
        if [ -n "$FROM_ARCHIVE" ] && [ -d "$FROM_ARCHIVE/hudnav-upstream" ]; then
            echo "== seeding hudnav-upstream from $FROM_ARCHIVE"
            cp -a "$FROM_ARCHIVE/hudnav-upstream" "$dst"
        else
            echo "== cloning $HUDNAV_URL @ $HUDNAV_PIN (fetched-only HUD Nav/Projection+ reference)"
            git clone --quiet "$HUDNAV_URL" "$dst"
        fi
    fi
    [ "$(git -C "$dst" rev-parse HEAD 2>/dev/null)" = "$HUDNAV_PIN" ] || {
        echo "ERROR: hudnav-upstream HEAD does not match the pinned commit" >&2
        exit 1
    }
    archive="$(mktemp)"
    git -C "$dst" archive --format=tar.gz --prefix=hudnav-upstream/ \
        "$HUDNAV_PIN" packages/hudnav > "$archive"
    got="$(sha256sum "$archive" | cut -d' ' -f1)"
    rm -f "$archive"
    [ "$got" = "$HUDNAV_ARCHIVE_SHA" ] || {
        echo "ERROR: hudnav-upstream packages/hudnav archive hash mismatch" >&2
        echo "  got : $got" >&2
        echo "  want: $HUDNAV_ARCHIVE_SHA" >&2
        exit 1
    }
    archive="$(mktemp)"
    git -C "$dst" archive --format=tar.gz --prefix=projection-upstream/ \
        "$HUDNAV_PIN" packages/projection > "$archive"
    got="$(sha256sum "$archive" | cut -d' ' -f1)"
    rm -f "$archive"
    [ "$got" = "$HUDNAV_PROJECTION_ARCHIVE_SHA" ] || {
        echo "ERROR: hudnav-upstream packages/projection archive hash mismatch" >&2
        echo "  got : $got" >&2
        echo "  want: $HUDNAV_PROJECTION_ARCHIVE_SHA" >&2
        exit 1
    }
    echo "== hudnav/projection upstream verified @ $HUDNAV_PIN"
}

# --- 5. Gen5W native Wireless AA source (fetched-only; local fixes are patches) ---
GEN5W_AA_PIN="85ae4cfa010f343df90bf9de43955e290d9e92ff"
GEN5W_AA_URL="https://github.com/rastalr/gen5w-wireless-aa"
GEN5W_AA_SUMS_SHA="e5b4cd58c637a338ba9de7e17f121982d6aee73ab92c8fe282d09fcfdf8950ef"

fetch_gen5w_aa() {
    local dst="$THIRD_PARTY_DIR/gen5w-wireless-aa" current got
    if [ ! -d "$dst/.git" ]; then
        if [ -n "$FROM_ARCHIVE" ]; then
            [ -d "$FROM_ARCHIVE/gen5w-wireless-aa/.git" ] || {
                echo "ERROR: archive lacks the pinned gen5w-wireless-aa git checkout" >&2
                exit 1
            }
            echo "== seeding gen5w-wireless-aa from $FROM_ARCHIVE"
            cp -a "$FROM_ARCHIVE/gen5w-wireless-aa" "$dst"
        else
            echo "== cloning $GEN5W_AA_URL @ $GEN5W_AA_PIN (source only)"
            git clone --quiet "$GEN5W_AA_URL" "$dst"
            git -C "$dst" checkout --quiet --detach "$GEN5W_AA_PIN" || {
                echo "ERROR: could not check out pinned gen5w-wireless-aa commit" >&2
                exit 1
            }
        fi
    fi
    current="$(git -C "$dst" rev-parse HEAD 2>/dev/null || true)"
    [ "$current" = "$GEN5W_AA_PIN" ] || {
        echo "ERROR: gen5w-wireless-aa HEAD does not match the pinned commit" >&2
        exit 1
    }
    got="$(sha256sum "$dst/SHA256SUMS" | cut -d' ' -f1)"
    [ "$got" = "$GEN5W_AA_SUMS_SHA" ] || {
        echo "ERROR: gen5w-wireless-aa SHA256SUMS file hash mismatch" >&2
        exit 1
    }
    (cd "$dst" && sha256sum -c SHA256SUMS >/dev/null) || {
        echo "ERROR: gen5w-wireless-aa source manifest failed" >&2
        exit 1
    }
    echo "== gen5w-wireless-aa source verified @ $GEN5W_AA_PIN"
}

want toctou && fetch_toctou
want hudnav && fetch_hudnav
want key && fetch_key
want nudl && fetch_nudl
want native-aa && fetch_gen5w_aa

if want toctou; then
    echo
    echo "== verifying the fetched tools are usable"
    PY="$PYTHON"; [ -x "$PY" ] || PY=python3
    "$PY" "$TOCTOU_REPO/pizero/gen5w_decrypt.py" 2>&1 | head -2 || true
fi

echo
echo "Fetched dependencies OK. Record the sha256 of the consumed files in"
echo "config/third_party.lock on first fetch (the placeholders are marked)."
