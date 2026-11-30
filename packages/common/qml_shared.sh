#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# Copy the shared QML components into a package payload.
#
# One source of truth: packages/common/qml/component/*.qml.  Every package that
# ships a page copies the same bytes, so a partial install (MODE=wifi) can never
# install a different SButton than a MODE=all run - the per-package manifest
# digests make a divergent copy fail closed instead of drifting silently.
#
# Usage: sh packages/common/qml_shared.sh <payload-qml-root>
#        e.g. .../out/usb/payload/qml/AppHomeScreen/qml_eco3.0
#
# Called by the package build scripts BEFORE they generate manifest.md5.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SRC="$HERE/qml/component"
TARGET=${1:?usage: qml_shared.sh <payload-qml-root>}

[ -d "$SRC" ] || { echo "shared QML components missing: $SRC" >&2; exit 1; }
[ -d "$TARGET/component" ] || mkdir -p "$TARGET/component"

copied=0
for f in "$SRC"/*.qml; do
    [ -f "$f" ] || continue
    name=$(basename "$f")
    # Never shadow a package-specific component with the same name.
    if [ -f "$TARGET/component/$name" ] && ! cmp -s "$f" "$TARGET/component/$name"; then
        echo "qml_shared: WARNING $name differs between the shared set and $TARGET/component" >&2
    fi
    cp -f "$f" "$TARGET/component/$name"
    copied=$((copied + 1))
done
echo "qml_shared: $copied shared component(s) into $TARGET/component"
