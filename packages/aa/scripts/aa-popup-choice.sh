#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# aa-popup-choice.sh — add a selectable Android Auto / CarPlay row to the
# factory SystemPopup USB "connect a phone" dialog.
#
# The vendor QML is not tracked.  The script only inserts a marked block and
# keeps a byte-exact backup; revert removes the block and restores the backup.
set -eu
ACTION=${1:-apply}
QML=${AA_PROJECTION_POPUP_QML:-/app/share/SystemPopup/qml_eco3.0/typeA.qml}
BASE=${AA_RW_DIR:-/rw_data/aa}
BACKUP="$BASE/backup/SystemPopup-typeA.qml.orig"
MARKER="SCOURGE AA projection choice"
LOG="$BASE/aa_popup.log"

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
# md5sum is what the stage scripts already trust (manifest.md5 verify), so the
# backup rotation below needs nothing extra on the unit.
md5of() { md5sum "$1" 2>/dev/null | cut -d' ' -f1; }

if [ -f "$BASE/lib/install_io.sh" ]; then
    . "$BASE/lib/install_io.sh"
    trap 'io_restore_root' EXIT
fi

apply_patch() {
    [ -f "$QML" ] || { log "missing $QML"; exit 1; }
    if [ -f "$BASE/lib/install_io.sh" ]; then
        io_init >/dev/null 2>&1 || true
        io_settle_root >/dev/null 2>&1 || { log "root did not settle writable"; exit 1; }
    fi
    if grep -q "$MARKER" "$QML" 2>/dev/null; then
        log "already patched: $QML"
        return 0
    fi
    mkdir -p "$BASE/backup" 2>/dev/null
    # No marker here, so this is a vendor file.  An infotainment update rewrites
    # /app and takes the patch with it: if the file no longer matches the backup,
    # the backup is a pre-update original and restoring it later would put an old
    # popup on a newer unit.  Rotate the old original under its own hash and take
    # a fresh one instead of keeping the stale copy.
    previous=$(md5of "$BACKUP")
    current=$(md5of "$QML")
    if [ ! -f "$BACKUP" ]; then
        cp -f "$QML" "$BACKUP" || { log "cannot back up $QML"; exit 1; }
        log "backed up $QML as $BACKUP"
    elif [ "$current" != "$previous" ]; then
        cp -f "$BACKUP" "$BACKUP.$previous" 2>/dev/null || { log "cannot rotate the old backup"; exit 1; }
        cp -f "$QML" "$BACKUP" || { log "cannot back up $QML"; exit 1; }
        log "vendor popup changed since the last backup; old original kept as $BACKUP.$previous"
    fi

    prop=$(mktemp "$BASE/.popup-prop.XXXXXX")
    row=$(mktemp "$BASE/.popup-row.XXXXXX")
    one=$(mktemp "$BASE/.popup-1.XXXXXX")
    two=$(mktemp "$BASE/.popup-2.XXXXXX")
    trap 'rm -f "$prop" "$row" "$one" "$two"' EXIT

    cat > "$prop" <<'EOF'
    // SCOURGE AA projection choice
    property bool projectionUsbChoice: {
        // The body arrives already localised (Hungarian unit: "csatlakoztassa a
        // telefont USB-vel"), so a literal "USB" + "Android Auto" match silently
        // never fires and the chooser never shows.  Compare lowercase and accept
        // the plausible spellings of the device and of the projection brand.
        var t = ("" + qsTr(notiBody)).toLowerCase()
        var device = t.indexOf("usb") >= 0 || t.indexOf("telefon") >= 0 ||
                     t.indexOf("phone") >= 0 || t.indexOf("kabel") >= 0 || t.indexOf("káb") >= 0
        var proj = t.indexOf("android") >= 0 || t.indexOf("carplay") >= 0 ||
                   t.indexOf("car play") >= 0 || t.indexOf("projection") >= 0 ||
                   t.indexOf("projek") >= 0
        return device && proj
    }
    property string projectionAp: "SCOURGE-AA"
    property string projectionBt: "SCOURGE-AA"
    Component.onCompleted: refreshProjectionNames()
    function refreshProjectionNames() {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status !== 200) return
            try {
                var d = JSON.parse(xhr.responseText)
                projectionAp = d.ap_ssid || d.carplay_ssid || d.ssid || projectionAp
                projectionBt = d.pair_message || projectionAp
            } catch (e) {}
        }
        xhr.open("GET", "http://127.0.0.1:8090/status")
        xhr.send()
    }
    function chooseProjection(kind) {
        var xhr = new XMLHttpRequest()
        xhr.open("POST", "http://127.0.0.1:8090/ap/start?method=static&purpose=" + kind)
        xhr.send()
        rec_parent.btnResponse = 0
        AppSystemPopupEngine.systemPopupResponse(notiPlane, notiFromAppID, notiID, 0)
        rec_parent.startClose()
    }
EOF

    cat > "$row" <<'EOF'
        Text {
            visible: root.projectionUsbChoice
            anchors.horizontalCenter: parent.horizontalCenter
            y: 0
            text: "Wireless Projection"
            color: "#e8eef4"; font.pixelSize: 18; font.bold: true
        }
        Row {
            id: projectionChoice
            visible: root.projectionUsbChoice
            anchors.horizontalCenter: parent.horizontalCenter
            y: 27
            spacing: 18
            Rectangle {
                width: 158; height: 64; radius: 12
                color: "#102b23"; border.width: 1; border.color: "#2f7a5c"
                QThemeImage { anchors.left: parent.left; anchors.leftMargin: 12; anchors.verticalCenter: parent.verticalCenter; themeSource: DefineModel.pro_ic_aos_n }
                Text { anchors.left: parent.left; anchors.leftMargin: 66; anchors.verticalCenter: parent.verticalCenter; text: "Android Auto"; color: "#66d9a0"; font.pixelSize: 16; font.bold: true }
                MouseArea { anchors.fill: parent; onClicked: root.chooseProjection("aa") }
            }
            Rectangle {
                width: 150; height: 64; radius: 12
                color: "#102735"; border.width: 1; border.color: "#2f6f8a"
                QThemeImage { anchors.left: parent.left; anchors.leftMargin: 12; anchors.verticalCenter: parent.verticalCenter; themeSource: DefineModel.pro_ic_ios_n }
                Text { anchors.left: parent.left; anchors.leftMargin: 66; anchors.verticalCenter: parent.verticalCenter; text: "CarPlay"; color: "#6cc7f0"; font.pixelSize: 16; font.bold: true }
                MouseArea { anchors.fill: parent; onClicked: root.chooseProjection("carplay") }
            }
        }
        Text {
            visible: root.projectionUsbChoice
            anchors.horizontalCenter: parent.horizontalCenter
            y: 100
            text: "BT: " + root.projectionBt + "  \u00b7  AP: " + root.projectionAp
            color: "#a9bccb"; font.pixelSize: 15
        }
EOF

    # The unit's BusyBox awk aborts on this getline pattern (core dump, rc=134).
    # Use the shell's own head/tail so the patch does not depend on awk at all.
    anchor=$(grep -n 'property bool closePopupWhenPressOut' "$QML" 2>/dev/null | head -n 1 | cut -d: -f1)
    [ -n "$anchor" ] || { log "cannot find the root property anchor in $QML"; exit 1; }
    head -n "$anchor" "$QML" > "$one" || exit 1
    cat "$prop" >> "$one" || exit 1
    tail -n +$((anchor + 1)) "$QML" >> "$one" || exit 1

    # Hide the stock projection icons while our chooser is on screen.  The vendor
    # rewording this line used to be a silent no-op: the stage still logged a clean
    # "patched" while the unit showed two rows.  Check the result instead of the
    # intent - if the guard did not land, keep patching but report vendor_row=visible.
    vendor_row=hidden
    sed 's/visible: iconType === 1 || iconType === 2 || iconType === 4/visible: (iconType === 1 || iconType === 2 || iconType === 4) \&\& !root.projectionUsbChoice/' "$one" > "$two"
    if ! grep -qF '!root.projectionUsbChoice' "$two" 2>/dev/null; then
        vendor_row=visible
        cp -f "$one" "$two" || { log "cannot stage the patched popup"; exit 1; }
        log "WARN: vendor icon-row binding not found; the stock projection icons stay visible"
    fi

    anchor=$(grep -n 'id : textDeviceName' "$two" 2>/dev/null | head -n 1 | cut -d: -f1)
    [ -n "$anchor" ] || { log "cannot find the textDeviceName anchor in $QML"; exit 1; }
    # Sibling, NOT child: `id : textDeviceName` lives inside the vendor's
    # `QText {` element.  Inserting before the id line nested the whole chooser
    # inside that text item, where it is laid out in the text's own box and never
    # seen (measured on the unit 2026-12-01: popup=patched vendor_row=hidden, no
    # chooser on screen).  Anchor on the line that OPENS the element instead.
    # BusyBox awk 1.23 (the unit's only awk) aborts with "free(): invalid pointer"
    # on that scan, so the opener is found with grep over the prefix instead: the
    # last line before the anchor that ends with an opening brace.
    open=$(head -n $((anchor - 1)) "$two" 2>/dev/null | \
        grep -n -E '^[[:space:]]*[A-Za-z_][A-Za-z0-9_.]*[[:space:]]*\{[[:space:]]*$' | \
        tail -n 1 | cut -d: -f1)
    [ "${open:-0}" -gt 0 ] || { log "cannot find the element opening the textDeviceName anchor in $QML"; exit 1; }
    head -n $((open - 1)) "$two" > "$one" || exit 1
    cat "$row" >> "$one" || exit 1
    tail -n +"$open" "$two" >> "$one" || exit 1
    [ -s "$one" ] || { log "cannot place the chooser in $QML"; exit 1; }

    cp -f "$one" "$QML" || { log "cannot write $QML"; exit 1; }
    printf 'popup=patched vendor_row=%s base=%s\n' "$vendor_row" "$(md5of "$BACKUP")" \
        > "$BASE/popup.state" 2>/dev/null
    log "patched $QML (vendor_row=$vendor_row)"
}

revert_patch() {
    [ -f "$QML" ] || { log "missing $QML"; exit 0; }
    if [ -f "$BASE/lib/install_io.sh" ]; then
        io_init >/dev/null 2>&1 || true
        io_settle_root >/dev/null 2>&1 || { log "root did not settle writable"; exit 1; }
    fi
    if ! grep -qF "$MARKER" "$QML" 2>/dev/null; then
        # Nothing of ours is in the file - leave it alone.  Copying the backup over
        # it here is exactly how a pre-update popup would land on a newer unit.
        printf 'popup=absent\n' > "$BASE/popup.state" 2>/dev/null
        log "not patched, leaving $QML alone"
        exit 0
    fi
    if [ -f "$BACKUP" ]; then
        cp -f "$BACKUP" "$QML" || { log "cannot restore $QML"; exit 1; }
        printf 'popup=reverted\n' > "$BASE/popup.state" 2>/dev/null
        log "restored $QML"
    else
        log "no backup for $QML"
    fi
}

case "$ACTION" in
    apply) apply_patch ;;
    revert) revert_patch ;;
    *) echo "usage: $0 apply|revert" >&2; exit 2 ;;
esac
