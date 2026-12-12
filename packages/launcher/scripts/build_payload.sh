#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Assemble the launcher payload.  Usage: sh scripts/build_payload.sh [outdir]
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${1:-$HERE/out/usb}

if [ -e "$OUT/payload" ] || [ -e "$OUT/run_stuff.sh" ]; then
    echo "refusing to overwrite an existing payload in: $OUT" >&2
    exit 1
fi
mkdir -p "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/HomeScreen" \
         "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/component" \
         "$OUT/payload/qml/AppHomeScreen/qml_eco3.0/apps" \
         "$OUT/payload/qml" "$OUT/payload/lib" "$OUT/docs" \
         "$OUT/payload/bin" "$OUT/payload/systemd" "$OUT/payload/assets/launcher"

QML_OUT="$OUT/payload/qml/AppHomeScreen/qml_eco3.0"
cp -f "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ScourgeAppsPage.qml" "$QML_OUT/HomeScreen/"
cp -f "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ScourgeAppsRegistry.qml" "$QML_OUT/HomeScreen/"
cp -f "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/component/STile.qml" "$QML_OUT/component/"
cp -f "$HERE/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/AppStorePage.qml" "$QML_OUT/HomeScreen/"
cp -f "$HERE/artifacts/assets/launcher/store_icon_n.png" "$OUT/payload/assets/launcher/"
cp -f "$HERE/artifacts/assets/launcher/store_icon_d.png" "$OUT/payload/assets/launcher/"
# Manifests this bundle carries on its own (the launcher itself registers nothing).
for manifest in "$HERE"/apps/*.app; do
    [ -f "$manifest" ] || continue
    cp -f "$manifest" "$QML_OUT/apps/"
done
# The runtime catalogue the hub polls (an install fills it from the manifests).
printf '%s\n' "[" "]" > "$QML_OUT/apps/apps.json"
# The carousel-page block and its patcher (all-or-nothing, no awk).
cp -f "$HERE/scripts/card.instance.qml" "$OUT/payload/qml/ScourgeLauncherCard.instance.qml"
cp -f "$HERE/scripts/card_page.sh" "$OUT/payload/lib/card_page.sh"
# Shared components (STheme/SButton/SCard/SLabel/SStatusLine): one source of truth.
# Runs BEFORE the manifest is generated so the copies are digested too.
sh "$HERE/../common/qml_shared.sh" "$QML_OUT"
# The injection helper is the ambient one: brace-matched insertion, backup and
# --revert.  Copied (not linked) so this package stands alone.
cp -f "$HERE/../ambient/scripts/qml_inject.sh" "$OUT/payload/lib/"
# The app-manifest registry helper (apps_register/apps_generate) and the root-mount
# helper: the launcher writes /app and /etc, both on the read-only rootfs.
cp -f "$HERE/../common/apps.sh" "$OUT/payload/lib/"
cp -f "$HERE/../common/components.sh" "$OUT/payload/lib/"
cp -f "$HERE/../common/install_io.sh" "$OUT/payload/lib/"
cp -f "$HERE/scripts/run_stuff.sh" "$OUT/run_stuff.sh"
cp -f "$HERE/scripts/payload.sh" "$OUT/payload.sh"
chmod 755 "$OUT/payload.sh" 2>/dev/null || true
cp -f "$HERE/scripts/run_stuff_restore.sh" "$OUT/run_stuff_restore.sh"
# The card re-ensure step the combo master calls after the last stage.
cp -f "$HERE/scripts/card.sh" "$OUT/card.sh"
printf '%s\n' "SCOURGE launcher — the app hub: one carousel card, one tile per installed app." \
    "Run it from a combo stick (MODE=all or MODE=launcher). It reads every" \
    "apps/*.app manifest the other packages installed and regenerates" \
    "the GENERATED section of HomeScreen/ScourgeAppsRegistry.qml. Restore reverses" \
    "the card patch; recover-no-ui.sh does it from the stick when the screen is dark." > "$OUT/README.txt"

# App-store daemon (prebuilt; nothing is compiled on the car).
CC=${CC:-cc}
"$CC" -O2 -Wall -Wextra -march=x86-64 -mtune=generic -static \
    -o "$OUT/payload/bin/scourge-store-daemon" "$HERE/src/store_daemon.c"
cp -f "$HERE/artifacts/systemd/scourge-store.service" "$OUT/payload/systemd/"

# The manifest covers what the stick keeps verbatim.  run_stuff.sh is renamed to
# stage.sh by the combo stager, so it is not listed here; card.sh is copied as is.
( cd "$OUT" && { find payload -type f; printf '%s\n' card.sh; } \
    | LC_ALL=C sort | xargs md5sum > manifest.md5 )
( cd "$OUT" && md5sum -c manifest.md5 >/dev/null )
echo "payload built at: $OUT"
