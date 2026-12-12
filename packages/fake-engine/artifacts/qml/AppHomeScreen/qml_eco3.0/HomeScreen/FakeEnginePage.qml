// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// FAKE_ENGINE_PAYLOAD_260128
import QtQuick 2.0
import "../component"
import "../component/common"
import HMIEVENTS 1.0
import AppHome_Enum 1.0

// Virtual engine sound (NDG-derived synth, live on the daemon): the sound
// follows the feed the daemon writes (speed/pedal files today, CAN decodes
// when wired). Profiles, pops, virtual gearbox and regen paddles are plain
// settings keys the synth re-reads every second, so changes apply live.
//
//   GET  /status                 merged daemon + synth live state
//   POST /sound?action=start|stop|demo|tone&value=secs
//   POST /sound?action=volume|profile&value=N
//   POST /sound?action=setting&key=NSOUND_POPS&value=N
//
// Sound only: nothing here changes how the car drives.
Item {
    id: root
    STheme { id: theme }
    width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
    height: DEVICE_HEIGHT - ConstantModel.MENU_BAR_Y

    signal goHome()

    property bool requested: false
    // Set by the SCOURGE launcher Loader when it hosts this page: the
    // atOtherApp/screen-change auto-close must not fight the launcher.
    property bool launcherManaged: false
    property bool atOtherApp: typeof AppHomeModel !== "undefined"
                               ? AppHomeModel.isAtOtherApp : false
    visible: requested && (launcherManaged || !atOtherApp)
    focus: visible
    enabled: !(typeof AppHomeModel !== "undefined"
               && AppHomeModel.sysPopupShowing)

    property double openedAt: 0
    property bool playing: false
    property string engineState: "stopped"
    property int profile: 1
    property int vol: 50
    property int pops: 1
    property bool shiftsOn: true
    property bool paddleOn: true
    property int rpm: 0
    property int gear: 0
    property real speedKmh: 0
    property int loadPct: 0
    property string lastError: ""
    readonly property var profileNames: ["N 2.0T", "V8", "Flat-6", "I5 turbo", "V12", "Rotary", "V-twin", "Electric+"]
    readonly property var popsNames: ["Off", "Mild", "Wild", "Race"]
    readonly property string daemonBase: "http://127.0.0.1:8095"

    function autoClose() {
        if (Date.now() - openedAt < 1200) return
        close()
    }
    function open() {
        requested = true
        openedAt = Date.now()
        refresh()
    }
    function close() {
        if (!requested) return
        requested = false
        // Only the launcher host needs goHome to unload; on stock hosts the
        // wrapper's onGoHome calls close() itself (emit would recurse).
        if (launcherManaged) goHome()
    }

    Connections {
        target: typeof AppHomeModel !== "undefined" ? AppHomeModel : null
        onButtonBackClicked: root.autoClose()
        onIsAtOtherAppChanged: if (AppHomeModel.isAtOtherApp && !root.launcherManaged) root.autoClose()
        onCurrentScreenChanged: if (!root.launcherManaged) root.autoClose()
        onCurrentHomeAdvancedPageIdxChanged: if (!root.launcherManaged) root.autoClose()
    }

    function refresh() {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status === 200) {
                try {
                    var d = JSON.parse(xhr.responseText)
                    playing = d.playing === true
                    if (typeof d.profile === "number") profile = d.profile
                    if (typeof d.vol === "number") vol = d.vol
                    if (typeof d.pops === "number") pops = d.pops
                    if (typeof d.shifts === "number") shiftsOn = d.shifts !== 0
                    if (typeof d.paddle === "number") paddleOn = d.paddle !== 0
                    var s = d.synth || {}
                    if (typeof s.st === "string") engineState = s.st
                    if (typeof s.rpm === "number") rpm = Math.round(s.rpm)
                    if (typeof s.g === "number") gear = s.g
                    if (typeof s.spd === "number") speedKmh = s.spd
                    if (typeof s.ld === "number") loadPct = Math.round(s.ld * 100)
                    lastError = ""
                } catch (e) { lastError = "bad answer" }
            } else {
                lastError = "http " + xhr.status
            }
        }
        xhr.open("GET", daemonBase + "/status")
        xhr.send()
    }

    function post(action, value) {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status !== 200) lastError = "http " + xhr.status
            refresh()
        }
        var url = daemonBase + "/sound?action=" + action
        if (value !== undefined) url += "&value=" + value
        xhr.open("POST", url)
        xhr.send()
    }

    function stateText() {
        if (lastError.length) return "daemon: " + lastError
        if (engineState === "run") return qsTr("Engine running")
        if (engineState === "auto-stop") return qsTr("Auto-stopped (standing still)")
        if (engineState === "no-data") return qsTr("No car data — silent")
        if (engineState === "stopped") return qsTr("Engine off")
        return engineState
    }

    Timer {
        interval: 500
        running: root.visible
        repeat: true
        triggeredOnStart: true
        onTriggered: root.refresh()
    }

    Rectangle {
        anchors.fill: parent
        color: "#0B0B0B"
    }

    QText {
        x: 28
        y: 10
        text: "Engine sound"
        font.pixelSize: ConstantModel.FONT_SIZE_24
        color: "#FFFFFF"
    }
    QText {
        x: 28
        y: 40
        width: parent.width - 300
        text: root.stateText()
        font.pixelSize: ConstantModel.FONT_SIZE_18
        color: root.lastError.length ? "#FFB300" : "#9A9A9A"
        elide: Text.ElideRight
    }

    Rectangle {
        id: homeButton
        anchors.right: parent.right
        anchors.rightMargin: 24
        y: 8
        width: 140
        height: 50
        radius: 25
        color: theme.oemPanel
        border.color: theme.oemFocus
        border.width: 1
        QText {
            anchors.centerIn: parent
            text: "\u2039  Home"
            font.pixelSize: ConstantModel.FONT_SIZE_21
            color: HomeThemeHelper.normalTextColor
        }
        MouseArea {
            anchors.fill: parent
            onReleased: root.close()
        }
    }

    SCard {
        x: 24; y: 86; width: parent.width - 48; height: 150
        SLabel { x: 16; y: 12; width: parent.width - 32; height: 30; text: root.playing || engineState === "run" ? qsTr("Running") : qsTr("Off"); fontSize: theme.fontSizeLarge }
        SLabel { x: 16; y: 52; width: parent.width - 32; height: 26; text: qsTr("RPM ") + root.rpm + "  ·  " + qsTr("Gear ") + root.gear + "  ·  " + Math.round(root.speedKmh) + " km/h  ·  " + qsTr("Load ") + root.loadPct + "%" }
        Row {
            x: 16; y: 92; spacing: 8
            SButton { width: 220; label: root.playing ? qsTr("Stop") : qsTr("Start"); selected: root.playing; beepOnClick: true; onClicked: root.post(root.playing ? "stop" : "start") }
            SButton { width: 160; label: qsTr("Demo"); beepOnClick: true; onClicked: root.post("demo","40") }
            SButton { width: 160; label: qsTr("Tone"); beepOnClick: true; onClicked: root.post("tone","3") }
        }
    }

    SCard {
        x: 24; y: 248; width: parent.width - 48; height: 244
        SLabel { x: 16; y: 12; width: parent.width - 32; height: 26; text: qsTr("Engine") }
        Grid {
            x: 16; y: 44; columns: 4; spacing: 8
            Repeater {
                model: root.profileNames.length
                delegate: SButton {
                    width: 216; height: 54
                    label: root.profileNames[index]
                    selected: root.profile === index
                    beepOnClick: true
                    onClicked: root.post("profile", index)
                }
            }
        }
        Row {
            x: 16; y: 120; spacing: 8
            SButton { width: 170; label: qsTr("Pops: ") + root.popsNames[root.pops]; beepOnClick: true; onClicked: root.post("setting&key=NSOUND_POPS", (root.pops + 1) % 4) }
            SButton { width: 190; label: qsTr("Shifts"); selected: root.shiftsOn; beepOnClick: true; onClicked: { root.shiftsOn = !root.shiftsOn; root.post("setting&key=NSOUND_SHIFTS", root.shiftsOn ? 1 : 0) } }
            SButton { width: 190; label: qsTr("Paddles"); selected: root.paddleOn; beepOnClick: true; onClicked: { root.paddleOn = !root.paddleOn; root.post("setting&key=NSOUND_PADDLE", root.paddleOn ? 1 : 0) } }
        }
        Row {
            x: 16; y: 176; spacing: 8
            SButton { width: 150; label: qsTr("Vol -"); beepOnClick: true; onClicked: root.post("volume", Math.max(0, root.vol - 10)) }
            SLabel { width: 180; height: 44; text: root.vol + "%"; horizontalAlignment: Text.AlignHCenter }
            SButton { width: 150; label: qsTr("Vol +"); beepOnClick: true; onClicked: root.post("volume", Math.min(100, root.vol + 10)) }
        }
    }
}
