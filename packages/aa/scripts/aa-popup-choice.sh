#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Add the wireless AA/CarPlay chooser to AppProjection itself. Its QML dims on a
# SystemPopup OSD status even when no notification row is actually delivered;
# patching a SystemPopup type therefore cannot create the app's missing chooser.
set -eu
ACTION=apply
if [ "$#" -gt 0 ]; then ACTION=$1; fi
set +u
QML=/app/share/AppProjection/qml/main.qml
if [ -n "$AA_PROJECTION_POPUP_QML" ]; then QML=$AA_PROJECTION_POPUP_QML; fi
BASE=/rw_data/aa
if [ -n "$AA_RW_DIR" ]; then BASE=$AA_RW_DIR; fi
set -u
mkdir -p "$BASE" 2>/dev/null || true
BACKUP="$BASE/backup/AppProjection-main.qml.orig"
MARKER="SCOURGE AA projection app chooser"
LOG="$BASE/aa_popup.log"
TMP_PROP=""; TMP_OVERLAY=""; TMP_ONE=""; TMP_TWO=""; TMP_QML=""
IO_LOADED=0

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
md5of() { md5sum "$1" 2>/dev/null | cut -d' ' -f1; }
cleanup() {
    rm -f "$TMP_PROP" "$TMP_OVERLAY" "$TMP_ONE" "$TMP_TWO" "$TMP_QML" 2>/dev/null || true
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
    TMP_QML=$(mktemp "$(dirname "$QML")/.aa-chooser.XXXXXX" 2>/dev/null) || return 1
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
        log "vendor AppProjection QML changed; old original retained as $BACKUP.$previous"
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
    TMP_PROP=$(mktemp "$BASE/.projection-prop.XXXXXX") || exit 1
    TMP_OVERLAY=$(mktemp "$BASE/.projection-overlay.XXXXXX") || exit 1
    TMP_ONE=$(mktemp "$BASE/.projection-1.XXXXXX") || exit 1
    TMP_TWO=$(mktemp "$BASE/.projection-2.XXXXXX") || exit 1

    cat > "$TMP_PROP" <<'EOF'
    // SCOURGE AA projection app chooser
    property bool projectionChoiceVisible: true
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
            projectionChoiceVisible = false
        }
        xhr.open("POST", "http://127.0.0.1:8090/ap/start?method=static&purpose=" + encodeURIComponent(kind))
        xhr.send()
    }
EOF

    cat > "$TMP_OVERLAY" <<'EOF'
    // SCOURGE AA projection app chooser UI (not a SystemPopup notification).
    Rectangle {
        id: scourgeProjectionChooser
        anchors.fill: parent
        z: 9999
        visible: idRoot.isViewShow && idRoot.projectionChoiceVisible
        color: "#cc000000"
        MouseArea { anchors.fill: parent }
        Rectangle {
            width: parent.width > 1160 ? 1080 : parent.width - 80
            height: 410
            anchors.centerIn: parent
            radius: 18
            color: "#101923"
            border.width: 2
            border.color: "#35475a"
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 42
                text: "Choose Wireless Projection"
                color: "#e8eef4"
                font.pixelSize: 36
                font.bold: true
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 132
                spacing: 40
                Rectangle {
                    width: 400; height: 112; radius: 14
                    color: "#102b23"; border.width: 2; border.color: "#2f7a5c"
                    Text { anchors.centerIn: parent; text: "Android Auto"; color: "#66d9a0"; font.pixelSize: 30; font.bold: true }
                    MouseArea { anchors.fill: parent; enabled: !idRoot.projectionRequestPending; onClicked: idRoot.chooseProjection("aa") }
                }
                Rectangle {
                    width: 400; height: 112; radius: 14
                    color: "#102735"; border.width: 2; border.color: "#2f6f8a"
                    Text { anchors.centerIn: parent; text: "CarPlay"; color: "#6cc7f0"; font.pixelSize: 30; font.bold: true }
                    MouseArea { anchors.fill: parent; enabled: !idRoot.projectionRequestPending; onClicked: idRoot.chooseProjection("carplay") }
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 286
                text: idRoot.projectionRequestPending ? "Starting..." : idRoot.projectionRequestError
                color: idRoot.projectionRequestError.length ? "#ff9b8e" : "#a9bccb"
                font.pixelSize: 20
            }
        }
    }
EOF

    anchor=$(grep -nF 'property bool isViewShow: false' "$QML" | head -n 1 | cut -d: -f1)
    [ -n "$anchor" ] || { log "cannot find AppProjection visibility property in $QML"; exit 1; }
    head -n "$anchor" "$QML" > "$TMP_ONE"
    cat "$TMP_PROP" >> "$TMP_ONE"
    tail -n +$((anchor + 1)) "$QML" >> "$TMP_ONE"

    anchor=$(grep -nF 'isViewShow = status;' "$TMP_ONE" | head -n 1 | cut -d: -f1)
    [ -n "$anchor" ] || { log "cannot find EngineListenerMain view activation in $QML"; exit 1; }
    head -n "$anchor" "$TMP_ONE" > "$TMP_TWO"
    printf '%s\n' '                if (status) { projectionChoiceVisible = true; projectionRequestError = ""; }' >> "$TMP_TWO"
    tail -n +$((anchor + 1)) "$TMP_ONE" >> "$TMP_TWO"

    anchor=$(grep -nF 'function touchAreaResize(' "$TMP_TWO" | head -n 1 | cut -d: -f1)
    [ -n "$anchor" ] || { log "cannot find AppProjection QML function insertion point in $QML"; exit 1; }
    head -n $((anchor - 1)) "$TMP_TWO" > "$TMP_ONE"
    cat "$TMP_OVERLAY" >> "$TMP_ONE"
    tail -n +$anchor "$TMP_TWO" >> "$TMP_ONE"

    open=$(tr -cd '{' < "$TMP_ONE" | wc -c)
    close=$(tr -cd '}' < "$TMP_ONE" | wc -c)
    [ "$open" = "$close" ] || { log "unbalanced AppProjection QML after patch open=$open close=$close"; exit 1; }
    grep -qF 'idRoot.chooseProjection("aa")' "$TMP_ONE" || { log "AA selection action missing after patch"; exit 1; }
    label=$(getfattr -n security.SMACK64 --only-values "$QML" 2>/dev/null || true)
    write_atomic "$TMP_ONE" "$label" || { log "atomic write/readback failed for $QML"; exit 1; }
    printf 'popup=patched surface=phone_projection_app base=%s\n' "$(md5of "$BACKUP")" > "$BASE/popup.state" 2>/dev/null
    log "patched AppProjection app chooser $QML (balanced=$open/$close)"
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
