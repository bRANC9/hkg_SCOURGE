#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Patch the popup AppProjection actually opens: PopupGenerator maps SystemPopup
# types 10-13 and 32135/32136 to type_AA_Init_New_First.qml. typeA.qml is the
# generic USB-notification popup and is NOT the Phone Projection app chooser.
set -eu
ACTION=apply
if [ "$#" -gt 0 ]; then ACTION=$1; fi
# The installer exports these overrides only in tests / special recovery runs.
# Temporarily disable nounset while reading them because production has neither.
set +u
QML=/app/share/SystemPopup/qml_eco3.0/type_AA_Init_New_First.qml
[ -z "$AA_PROJECTION_POPUP_QML" ] || QML=$AA_PROJECTION_POPUP_QML
BASE=/rw_data/aa
[ -z "$AA_RW_DIR" ] || BASE=$AA_RW_DIR
set -u
mkdir -p "$BASE" 2>/dev/null || true
BACKUP="$BASE/backup/$(basename "$QML").orig"
MARKER="SCOURGE AA projection choice"
LOG="$BASE/aa_popup.log"
TMP_PROP=""
TMP_CHOOSER=""
TMP_ONE=""
TMP_TWO=""
TMP_QML=""
IO_LOADED=0

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
md5of() { md5sum "$1" 2>/dev/null | cut -d' ' -f1; }
cleanup() {
    rm -f "$TMP_PROP" "$TMP_CHOOSER" "$TMP_ONE" "$TMP_TWO" "$TMP_QML" 2>/dev/null || true
    if [ "$IO_LOADED" = 1 ]; then io_restore_root || true; fi
}
trap cleanup EXIT INT TERM HUP

load_io() {
    [ -f "$BASE/lib/install_io.sh" ] || return 0
    . "$BASE/lib/install_io.sh"
    IO_LOADED=1
    io_init >/dev/null 2>&1 || return 1
    io_settle_root >/dev/null 2>&1 || return 1
}

write_atomic() {
    src=$1
    label=$2
    TMP_QML=$(mktemp "$(dirname "$QML")/.aa-popup.XXXXXX" 2>/dev/null) || return 1
    cat "$src" > "$TMP_QML" 2>/dev/null || return 1
    cmp -s "$src" "$TMP_QML" 2>/dev/null || return 1
    [ -z "$label" ] || setfattr -n security.SMACK64 -v "$label" "$TMP_QML" 2>/dev/null || true
    mv -f "$TMP_QML" "$QML" 2>/dev/null || return 1
    TMP_QML=""
    cmp -s "$src" "$QML" 2>/dev/null
}

backup_current() {
    mkdir -p "$BASE/backup" 2>/dev/null || return 1
    previous=$(md5of "$BACKUP")
    current=$(md5of "$QML")
    if [ ! -f "$BACKUP" ]; then
        cp -f "$QML" "$BACKUP" || return 1
        log "backed up $QML as $BACKUP"
    elif [ "$current" != "$previous" ]; then
        cp -f "$BACKUP" "$BACKUP.$previous" 2>/dev/null || return 1
        cp -f "$QML" "$BACKUP" || return 1
        log "vendor popup changed; old original retained as $BACKUP.$previous"
    fi
}

apply_patch() {
    [ -f "$QML" ] || { log "missing $QML"; exit 1; }
    load_io || { log "root did not settle writable"; exit 1; }
    if grep -qF "$MARKER" "$QML" 2>/dev/null; then
        log "already patched: $QML"
        return 0
    fi
    backup_current || { log "cannot back up $QML"; exit 1; }

    TMP_PROP=$(mktemp "$BASE/.popup-prop.XXXXXX") || exit 1
    TMP_CHOOSER=$(mktemp "$BASE/.popup-choice.XXXXXX") || exit 1
    TMP_ONE=$(mktemp "$BASE/.popup-1.XXXXXX") || exit 1
    TMP_TWO=$(mktemp "$BASE/.popup-2.XXXXXX") || exit 1

    cat > "$TMP_PROP" <<'EOF'
    // SCOURGE AA projection choice - this file is the Phone Projection app's
    // actual init modal (PopupGenerator maps types 10-13 and 32135/32136 here).
    property bool projectionChooser: true
    property bool projectionRequestPending: false
    property string projectionRequestError: ""
    function chooseProjection(kind) {
        if (projectionRequestPending) return
        projectionRequestPending = true
        projectionRequestError = ""
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            projectionRequestPending = false
            if (xhr.status < 200 || xhr.status >= 300) {
                projectionRequestError = "Could not start " + kind + " (HTTP " + xhr.status + ")"
                return
            }
            rec_parent.btnResponse = 0
            AppSystemPopupEngine.systemPopupResponse(notiPlane, notiFromAppID, notiID, 0)
            rec_parent.startClose()
        }
        xhr.open("POST", "http://127.0.0.1:8090/ap/start?method=static&purpose=" + encodeURIComponent(kind))
        xhr.send()
    }
EOF

    cat > "$TMP_CHOOSER" <<'EOF'
        // SCOURGE AA projection choice UI replaces the generic init text; this is
        // inserted in PopupItem beside rec_Contain, not inside a QText item.
        Item {
            id: scourgeProjectionChooser
            anchors.fill: rec_Contain
            z: 50
            visible: root.projectionChooser
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 62
                text: "Choose wireless projection"
                color: NotiThemeHelper.normalTextColor
                font.pixelSize: 32
                font.bold: true
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 145
                spacing: 36
                Rectangle {
                    width: 340; height: 100; radius: 12
                    color: "#102b23"; border.width: 2; border.color: "#2f7a5c"
                    Text { anchors.centerIn: parent; text: "Android Auto"; color: "#66d9a0"; font.pixelSize: 28; font.bold: true }
                    MouseArea { anchors.fill: parent; enabled: !root.projectionRequestPending; onClicked: root.chooseProjection("aa") }
                }
                Rectangle {
                    width: 340; height: 100; radius: 12
                    color: "#102735"; border.width: 2; border.color: "#2f6f8a"
                    Text { anchors.centerIn: parent; text: "CarPlay"; color: "#6cc7f0"; font.pixelSize: 28; font.bold: true }
                    MouseArea { anchors.fill: parent; enabled: !root.projectionRequestPending; onClicked: root.chooseProjection("carplay") }
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 270
                text: root.projectionRequestPending ? "Starting..." : root.projectionRequestError
                color: root.projectionRequestError.length ? "#ff9b8e" : NotiThemeHelper.normalTextColor
                font.pixelSize: 20
            }
        }
EOF

    anchor=$(grep -n 'focus: true' "$QML" | head -n 1 | cut -d: -f1)
    [ -n "$anchor" ] || { log "cannot find root focus anchor in $QML"; exit 1; }
    head -n "$anchor" "$QML" > "$TMP_ONE"
    cat "$TMP_PROP" >> "$TMP_ONE"
    tail -n +$((anchor + 1)) "$QML" >> "$TMP_ONE"

    flick=$(grep -n 'id: flickable' "$TMP_ONE" | head -n 1 | cut -d: -f1)
    [ -n "$flick" ] || { log "cannot find popup body Flickable in $QML"; exit 1; }
    head -n "$flick" "$TMP_ONE" > "$TMP_TWO"
    printf '%s\n' '                visible: false // replaced by the explicit projection chooser' >> "$TMP_TWO"
    tail -n +$((flick + 1)) "$TMP_ONE" >> "$TMP_TWO"

    scroll=$(grep -n 'id: scrollID' "$TMP_TWO" | head -n 1 | cut -d: -f1)
    [ -n "$scroll" ] || { log "cannot find popup Scrollbar in $QML"; exit 1; }
    anchor=$(tail -n +$((scroll + 1)) "$TMP_TWO" | grep -n -m1 '^[[:space:]]*Item[[:space:]]*{' | cut -d: -f1)
    [ -n "$anchor" ] || { log "cannot find the popup footer after Scrollbar in $QML"; exit 1; }
    anchor=$((scroll + anchor))
    head -n $((anchor - 1)) "$TMP_TWO" > "$TMP_ONE"
    cat "$TMP_CHOOSER" >> "$TMP_ONE"
    tail -n +$anchor "$TMP_TWO" >> "$TMP_ONE"

    open=$(tr -cd '{' < "$TMP_ONE" | wc -c)
    close=$(tr -cd '}' < "$TMP_ONE" | wc -c)
    [ "$open" = "$close" ] || { log "unbalanced QML after patch open=$open close=$close"; exit 1; }
    label=$(getfattr -n security.SMACK64 --only-values "$QML" 2>/dev/null || true)
    write_atomic "$TMP_ONE" "$label" || { log "atomic write/readback failed for $QML"; exit 1; }
    printf 'popup=patched surface=phone_projection_init base=%s\n' "$(md5of "$BACKUP")" > "$BASE/popup.state" 2>/dev/null
    log "patched actual Phone Projection init popup $QML (balanced=$open/$close)"
}

revert_patch() {
    [ -f "$QML" ] || { log "missing $QML"; exit 0; }
    load_io || { log "root did not settle writable"; exit 1; }
    if ! grep -qF "$MARKER" "$QML" 2>/dev/null; then
        printf 'popup=absent\n' > "$BASE/popup.state" 2>/dev/null
        log "not patched; leaving $QML alone"
        return 0
    fi
    [ -f "$BACKUP" ] || { log "no backup for $QML"; exit 1; }
    label=$(getfattr -n security.SMACK64 --only-values "$QML" 2>/dev/null || true)
    write_atomic "$BACKUP" "$label" || { log "cannot atomically restore $QML"; exit 1; }
    printf 'popup=reverted\n' > "$BASE/popup.state" 2>/dev/null
    log "restored $QML from $BACKUP"
}

case "$ACTION" in
    apply) apply_patch ;;
    revert) revert_patch ;;
    *) echo "usage: $0 apply|revert" >&2; exit 2 ;;
esac
