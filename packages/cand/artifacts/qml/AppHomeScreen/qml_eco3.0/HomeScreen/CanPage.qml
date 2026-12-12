// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// CAND_PAYLOAD_260128
import QtQuick 2.0
import "../component"
import "../component/common"
import HMIEVENTS 1.0
import AppHome_Enum 1.0

// CAN monitor — the debugger for the cand gateway (packages/cand).
//
// Four views over the same daemon:
//   Signals  the decoded map: what a page can read, how old it is, what is a guess
//   Frames   every known id: rate, period and the last payload in hex
//   Trace    the raw frame stream, newest last, decoded ids white / unknown amber
//   Unknown  the ids nobody decodes yet — that list IS the decode backlog
//
// Built from the shared component set (packages/common/qml/component):
// STheme for colours/sizes, SCard for the table panels, SLabel/SStatusLine for
// text, SButton for the tabs and Home.
//
// Read-only on purpose: the gateway's single write path is gated and stays in
// the daemon, so this page cannot make the car do anything.  It is also the
// page a new CAN signal is validated on: pick an id in "Unknown", do exactly
// one thing in the car, watch its bytes.
Item {
    id: root
    width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
    height: DEVICE_HEIGHT - ConstantModel.MENU_BAR_Y

    STheme { id: theme }

    signal goHome()

    property string base: "http://127.0.0.1:8092"
    property bool requested: false
    // Set by the SCOURGE launcher Loader when it hosts this page.
    property bool launcherManaged: false
    property bool atOtherApp: typeof AppHomeModel !== "undefined"
                               ? AppHomeModel.isAtOtherApp : false
    visible: requested && (launcherManaged || !atOtherApp)
    focus: visible
    enabled: !(typeof AppHomeModel !== "undefined"
               && AppHomeModel.sysPopupShowing)

    property int tab: 0
    property double openedAt: 0
    property int traceCursor: 0
    property var traceLines: []
    property var unknownRows: []
    property int unknownCount: -1
    property string traceError: ""
    property string unknownError: ""
    property int homeSeqBaseline: -1
    property bool traceFollow: true
    // Campaign: walk a labelled checklist during a drive so the recording
    // can be decoded per action afterwards (cand --mode campaign).
    //
    // Each step is { label, group }: the group filter picks what you are
    // testing (one dropdown, e.g. Doors), "Mark" writes a marker for exactly
    // one step (a single thing measured on its own), "Next" marks the current
    // step of the filter and moves on.
    property var campaignSteps: [
        { label: "Start", group: "Session" },
        { label: "Door FL open", group: "Doors" }, { label: "Door FL close", group: "Doors" },
        { label: "Door FR open", group: "Doors" }, { label: "Door FR close", group: "Doors" },
        { label: "Door RL open", group: "Doors" }, { label: "Door RL close", group: "Doors" },
        { label: "Door RR open", group: "Doors" }, { label: "Door RR close", group: "Doors" },
        { label: "Trunk open", group: "Doors" }, { label: "Trunk close", group: "Doors" },
        { label: "Lights off", group: "Lights" }, { label: "Lights low", group: "Lights" },
        { label: "Lights high", group: "Lights" }, { label: "Hazard on", group: "Lights" },
        { label: "Hazard off", group: "Lights" }, { label: "Turn left", group: "Lights" },
        { label: "Turn right", group: "Lights" },
        { label: "Auto high beam", group: "Lights" },
        { label: "Ambient on", group: "Ambient" }, { label: "Ambient off", group: "Ambient" },
        { label: "Ambient bright up", group: "Ambient" }, { label: "Ambient bright down", group: "Ambient" },
        { label: "Ambient color next", group: "Ambient" },
        { label: "Gear R", group: "Drive" }, { label: "Gear N", group: "Drive" },
        { label: "Gear D", group: "Drive" }, { label: "Gear P", group: "Drive" },
        { label: "Brake press", group: "Drive" }, { label: "Brake release", group: "Drive" },
        { label: "Pedal press", group: "Drive" }, { label: "Pedal release", group: "Drive" },
        { label: "Wheel left", group: "Steering" }, { label: "Wheel right", group: "Steering" },
        { label: "Horn", group: "Steering" },
        { label: "Wiper off", group: "Wiper" }, { label: "Wiper slow", group: "Wiper" },
        { label: "Wiper medium", group: "Wiper" }, { label: "Wiper fast", group: "Wiper" },
        { label: "Wiper auto", group: "Wiper" },
        { label: "Wiper auto sensitivity up", group: "Wiper" },
        { label: "Wiper auto sensitivity down", group: "Wiper" },
        { label: "Wiper speed up", group: "Wiper" }, { label: "Wiper speed down", group: "Wiper" },
        { label: "End", group: "Session" }
    ]
    property var campaignGroups: ["All", "Doors", "Lights", "Ambient", "Drive", "Steering", "Wiper", "Session"]
    property int campaignGroup: 0
    property bool campaignGroupOpen: false
    property int campaignStep: 0
    property var campaignLog: []
    property string campaignError: ""

    // The gateway client: HTTP /can, falling back to /rw_data/cand/can.json.
    SCanModel {
        id: can
        enabled: root.visible
    }

    property var signalRows: buildSignals()
    property var frameRows: buildFrames()

    function fmt(v, unit) {
        if (typeof v !== "number") return "-"
        var s = Math.abs(v - Math.round(v)) < 0.05 ? String(Math.round(v))
                                                   : v.toFixed(1)
        return unit && unit.length ? s + " " + unit : s
    }

    function buildSignals() {
        var out = []
        var sigs = can.signals ? can.signals : ({})
        for (var k in sigs) {
            var s = sigs[k]
            if (!s) continue
            out.push({
                name: k,
                value: fmt(s.v, s.unit),
                label: s.text ? s.text : "",
                age: s.age_ms === undefined ? -1 : s.age_ms,
                stale: s.stale === true,
                guess: s.guess === true
            })
        }
        out.sort(function(a, b) { return a.name < b.name ? -1 : (a.name > b.name ? 1 : 0) })
        return out
    }

    function buildFrames() {
        var out = []
        var fr = can.frames ? can.frames : ({})
        for (var k in fr) {
            var f = fr[k]
            if (!f) continue
            out.push({
                id: k,
                name: f.name ? f.name : "UNKNOWN",
                dlc: f.dlc,
                period: f.period_ms === undefined ? -1 : f.period_ms,
                count: f.count,
                stale: f.stale === true,
                data: f.data ? f.data : ""
            })
        }
        out.sort(function(a, b) { return a.id < b.id ? -1 : (a.id > b.id ? 1 : 0) })
        return out
    }

    // The render harness and the Qt tests push a canned snapshot; this is the
    // same seam BatteryPage exposes as applyStatus (tools/qmlrender).
    function applyStatus(doc) {
        can.applyDocument(doc)
    }

    function open() {
        requested = true
        openedAt = Date.now()
        traceCursor = 0
        traceLines = []
        unknownRows = []
        homeSeqBaseline = -1
        can.refresh()
    }

    function close() {
        if (!requested) return
        requested = false
        // Only a managed host needs goHome to unload; stock wrappers call
        // close() from their own onGoHome (emitting there would recurse).
        if (launcherManaged) goHome()
    }

    function autoClose() {
        if (Date.now() - openedAt < 1200) return
        close()
    }

    // -- close on every navigation/foreground change (overlay checklist) --
    Connections {
        target: typeof AppHomeModel !== "undefined" ? AppHomeModel : null
        onButtonBackClicked: root.autoClose()
        onIsAtOtherAppChanged: if (AppHomeModel.isAtOtherApp && !root.launcherManaged) root.autoClose()
        onCurrentScreenChanged: if (!root.launcherManaged) root.autoClose()
        onCurrentHomeAdvancedPageIdxChanged: if (!root.launcherManaged) root.autoClose()
        onRequestHomeByPPChanged: if (AppHomeModel.requestHomeByPP && !root.launcherManaged) root.autoClose()
    }

    // -- Home/Star close: the steering-wheel key is a session-bus event and the
    //    battery daemon is the one that tails it.  Without it the counter never
    //    arrives and the other hooks still work. --
    function applyHomeSeq(v) {
        if (homeSeqBaseline < 0) {
            homeSeqBaseline = v
        } else if (v !== homeSeqBaseline) {
            homeSeqBaseline = v
            if (requested) close()
        }
    }

    function fetchHomeSeq() {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status !== 200 || !xhr.responseText) return
            try {
                var d = JSON.parse(xhr.responseText)
                if (typeof d.home_seq === "number") applyHomeSeq(d.home_seq)
            } catch (e) { }
        }
        xhr.open("GET", "http://127.0.0.1:8088/status")
        xhr.send()
    }

    function fetchTrace() {
        var xhr = new XMLHttpRequest()
        var cursor = traceCursor
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status !== 200 || !xhr.responseText) {
                traceError = "no answer from " + base
                return
            }
            var lines = xhr.responseText.split("\n")
            var add = []
            var next = cursor
            for (var i = 0; i < lines.length; i++) {
                var line = lines[i]
                if (!line) continue
                if (line.charAt(0) === "@") {
                    if (line.indexOf("@seq ") === 0) next = parseInt(line.substring(5), 10)
                    continue
                }
                var f = line.split(" ")
                if (f.length < 3) continue
                add.push({
                    seq: f[0],
                    id: f[1],
                    dlc: f[2],
                    data: f.slice(3).join(" "),
                    unknown: can.frames[f[1]] === undefined
                })
            }
            traceCursor = next
            if (add.length) {
                var merged = traceLines.concat(add)
                while (merged.length > 120) merged.shift()
                traceLines = merged
                traceFollow = true
            }
            traceError = ""
        }
        xhr.open("GET", base + "/can/raw.txt?since=" + cursor + "&limit=200")
        xhr.send()
    }

    function campaignMark(label) {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status !== 200) { campaignError = "marker failed · HTTP " + xhr.status; return }
            campaignError = ""
            fetchMarkers()
        }
        xhr.open("GET", base + "/can/marker?label=" + encodeURIComponent(label))
        xhr.send()
    }

    // Steps of the selected group, as rows for the list.
    function campaignRows() {
        var g = campaignGroups[campaignGroup]
        var out = []
        for (var i = 0; i < campaignSteps.length; i++) {
            if (g !== "All" && campaignSteps[i].group !== g) continue
            out.push({ idx: i, label: campaignSteps[i].label, group: campaignSteps[i].group })
        }
        return out
    }

    // Position of campaignStep inside the filtered list (-1 when the current
    // step is not in this group).
    function campaignPos() {
        var rows = campaignRows()
        for (var i = 0; i < rows.length; i++) if (rows[i].idx === campaignStep) return i
        return -1
    }

    // One tap: mark the current step, then move to the next one of the group.
    function campaignNext() {
        var rows = campaignRows()
        var pos = campaignPos()
        if (pos < 0) pos = 0
        if (pos >= rows.length) return
        campaignMark(campaignSteps[rows[pos].idx].label)
        campaignStep = pos + 1 < rows.length ? rows[pos + 1].idx : rows[pos].idx
    }

    // Mark exactly one step, without moving: a single thing measured alone.
    function campaignPick(i) {
        campaignStep = i
        campaignMark(campaignSteps[i].label)
    }

    function campaignSetGroup(g) {
        campaignGroup = g
        campaignGroupOpen = false
        var rows = campaignRows()
        if (rows.length) campaignStep = rows[0].idx
    }

    function fetchMarkers() {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status !== 200 || !xhr.responseText) return
            try {
                var d = JSON.parse(xhr.responseText)
                campaignLog = d.markers ? d.markers : []
            } catch (e) { }
        }
        xhr.open("GET", base + "/can/markers")
        xhr.send()
    }

    function fetchUnknown() {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status !== 200 || !xhr.responseText) {
                unknownError = "no answer from " + base
                return
            }
            try {
                var d = JSON.parse(xhr.responseText)
                var rows = []
                for (var i = 0; i < d.frames.length; i++) {
                    var f = d.frames[i]
                    rows.push({
                        id: f.id,
                        count: f.count,
                        period: f.period_ms === undefined ? -1 : f.period_ms,
                        data: f.data ? f.data : ""
                    })
                }
                unknownRows = rows
                unknownCount = d.unknown === undefined ? rows.length : d.unknown
                unknownError = ""
            } catch (e) {
                unknownError = "bad answer"
            }
        }
        xhr.open("GET", base + "/can/ids?unknown=1")
        xhr.send()
    }

    Timer {
        interval: 500
        running: root.visible && root.tab === 2
        repeat: true
        triggeredOnStart: true
        onTriggered: root.fetchTrace()
    }
    Timer {
        interval: 2000
        running: root.visible && root.tab === 3
        repeat: true
        triggeredOnStart: true
        onTriggered: root.fetchUnknown()
    }
    Timer {
        interval: 1500
        running: root.visible
        repeat: true
        onTriggered: root.fetchHomeSeq()
    }

    // ---- background + input shield (checklist: content above it) ----
    Rectangle {
        anchors.fill: parent
        color: theme.pageBg
    }
    MouseArea {
        anchors.fill: parent
        z: 1
        preventStealing: true
        acceptedButtons: Qt.AllButtons
        onPressed: mouse.accepted = true
        onReleased: mouse.accepted = true
        onClicked: mouse.accepted = true
        onWheel: wheel.accepted = true
    }

    Item {
        id: content
        anchors.fill: parent
        z: 2

        // ---------------- header ----------------
        SLabel {
            x: 28
            y: 8
            text: "CAN monitor"
            fontSize: theme.fontSizeButton
            textColor: theme.textPrimary
        }
        SLabel {
            x: 28
            y: 40
            width: parent.width - 320
            elideText: true
            fontSize: theme.fontSizeSmall
            textColor: can.alive ? theme.textMuted : theme.warn
            text: {
                if (can.alive) {
                    var parts = []
                    if (can.lastFrameAge >= 0) parts.push("last frame " + can.lastFrameAge + " ms")
                    parts.push("ids " + can.idCount)
                    parts.push("frames " + can.framesTotal)
                    if (unknownCount > 0) parts.push(unknownCount + " unknown")
                    parts.push("read-only")
                    return base + "  \u00b7  " + parts.join("  \u00b7  ")
                }
                if (can.lastError.length) return can.lastError + "  \u2014  cand is not answering"
                return "waiting for the gateway  \u2014  " + base
            }
        }

        SButton {
            id: homeButton
            anchors.right: parent.right
            anchors.rightMargin: 24
            y: 8
            width: 140
            height: theme.pillHeight
            radius: theme.radiusPill
            fontSize: theme.fontSizeTitle
            label: "\u2039  Home"
            bg: theme.oemPanel
            borderColor: theme.oemFocus
            beepOnClick: true
            labelInset: -1
            onClicked: root.close()
        }

        // ---------------- tabs ----------------
        Row {
            id: tabs
            x: 24
            y: 72
            spacing: theme.gap
            Repeater {
                model: ["Signals", "Frames", "Trace", "Unknown", "Campaign"]
                delegate: SButton {
                    label: modelData
                    width: 150
                    height: theme.pillHeight
                    radius: theme.radiusPill
                    fontSize: theme.fontSizeBody
                    selected: root.tab === index
                    beepOnClick: true
                    onClicked: {
                        root.tab = index
                        if (index === 0) can.refresh()
                        if (index === 2) root.fetchTrace()
                        if (index === 3) root.fetchUnknown()
                        if (index === 4) root.fetchMarkers()
                    }
                }
            }
        }

        SLabel {
            anchors.right: parent.right
            anchors.rightMargin: 24
            y: 88
            text: can.alive ? "gateway ok" : "no gateway"
            fontSize: theme.fontSizeSmall
            textColor: can.alive ? theme.ok : theme.errorText
        }

        // ---------------- signals ----------------
        SCard {
            id: signalsView
            x: 24
            y: 128
            width: parent.width - 48
            height: parent.height - 170
            radius: theme.radiusCard
            bg: theme.cardBg
            borderColor: theme.cardBorder
            padding: 8
            visible: root.tab === 0

            Row {
                width: parent.width
                height: 24
                SLabel { width: 330; text: "signal"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 150; text: "value"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 180; text: "label"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 120; text: "age"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 160; text: "note"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
            }

            Flickable {
                id: signalFlick
                y: 26
                width: parent.width
                height: parent.height - 26
                clip: true
                contentHeight: signalColumn.height
                Column {
                    id: signalColumn
                    width: signalFlick.width
                    Repeater {
                        model: root.signalRows
                        delegate: Rectangle {
                            width: signalColumn.width
                            height: 34
                            color: index % 2 ? theme.cardBg : theme.pageBg
                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                SLabel {
                                    width: 330
                                    text: modelData.name
                                    fontSize: theme.fontSizeBody
                                    textColor: modelData.stale ? theme.textMuted : theme.textPrimary
                                }
                                SLabel {
                                    width: 150
                                    text: modelData.value
                                    fontSize: theme.fontSizeBody
                                    textColor: modelData.stale ? theme.warn : theme.ok
                                }
                                SLabel {
                                    width: 180
                                    text: modelData.label
                                    fontSize: theme.fontSizeSmall
                                    textColor: theme.textDim
                                }
                                SLabel {
                                    width: 120
                                    text: modelData.age >= 0 ? (modelData.age + " ms") : "-"
                                    fontSize: theme.fontSizeSmall
                                    textColor: modelData.stale ? theme.errorText : theme.textMuted
                                }
                                SLabel {
                                    width: 160
                                    text: modelData.guess ? "guess" : ""
                                    fontSize: theme.fontSizeSmall
                                    textColor: theme.warn
                                }
                            }
                        }
                    }
                }
            }

            SLabel {
                anchors.centerIn: parent
                visible: root.signalRows.length === 0
                text: can.alive ? "no signal decoded on this bus yet"
                                : "start cand: systemctl start cand"
                fontSize: theme.fontSizeBody
                textColor: theme.textMuted
            }
        }

        // ---------------- frames ----------------
        SCard {
            id: framesView
            x: 24
            y: 128
            width: parent.width - 48
            height: parent.height - 170
            radius: theme.radiusCard
            bg: theme.cardBg
            borderColor: theme.cardBorder
            padding: 8
            visible: root.tab === 1

            Row {
                width: parent.width
                height: 24
                SLabel { width: 70; text: "id"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 470; text: "frame"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 50; text: "dlc"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 110; text: "period"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 110; text: "count"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 300; text: "last payload"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
            }

            Flickable {
                y: 26
                width: parent.width
                height: parent.height - 26
                clip: true
                contentHeight: frameColumn.height
                Column {
                    id: frameColumn
                    width: framesView.width - 16
                    Repeater {
                        model: root.frameRows
                        delegate: Rectangle {
                            width: frameColumn.width
                            height: 30
                            color: index % 2 ? theme.cardBg : theme.pageBg
                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                SLabel {
                                    width: 70
                                    text: modelData.id
                                    fontSize: theme.fontSizeBody
                                    textColor: theme.stateOn
                                }
                                SLabel {
                                    width: 470
                                    text: modelData.name
                                    fontSize: theme.fontSizeSmall
                                    textColor: modelData.stale ? theme.textMuted : theme.textSecondary
                                }
                                SLabel {
                                    width: 50
                                    text: modelData.dlc
                                    fontSize: theme.fontSizeSmall
                                    textColor: theme.textDim
                                }
                                SLabel {
                                    width: 110
                                    text: modelData.period > 0 ? (modelData.period + " ms") : "-"
                                    fontSize: theme.fontSizeSmall
                                    textColor: theme.textDim
                                }
                                SLabel {
                                    width: 110
                                    text: modelData.count
                                    fontSize: theme.fontSizeSmall
                                    textColor: theme.textDim
                                }
                                SLabel {
                                    width: 300
                                    text: modelData.data
                                    fontSize: theme.fontSizeSmall
                                    textColor: modelData.stale ? theme.textMuted : theme.textSecondary
                                }
                            }
                        }
                    }
                }
            }

            SLabel {
                anchors.centerIn: parent
                visible: root.frameRows.length === 0
                text: "no frame seen yet"
                fontSize: theme.fontSizeBody
                textColor: theme.textMuted
            }
        }

        // ---------------- trace ----------------
        SCard {
            id: traceView
            x: 24
            y: 128
            width: parent.width - 48
            height: parent.height - 170
            radius: theme.radiusCard
            bg: theme.cardBg
            borderColor: theme.cardBorder
            padding: 8
            visible: root.tab === 2

            Row {
                width: parent.width
                height: 24
                SLabel { width: 80; text: "seq"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 80; text: "id"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 50; text: "dlc"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 500; text: "data"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
            }

            Flickable {
                id: traceFlick
                y: 26
                width: parent.width
                height: parent.height - 26
                clip: true
                contentHeight: traceColumn.height
                onContentHeightChanged: {
                    if (root.traceFollow)
                        contentY = Math.max(0, contentHeight - height)
                }
                Column {
                    id: traceColumn
                    width: traceFlick.width
                    Repeater {
                        model: root.traceLines.slice(Math.max(0, root.traceLines.length - 60))
                        delegate: Row {
                            width: traceColumn.width
                            height: 24
                            SLabel {
                                width: 80
                                text: modelData.seq
                                fontSize: theme.fontSizeSmall
                                textColor: theme.textMuted
                            }
                            SLabel {
                                width: 80
                                text: modelData.id
                                fontSize: theme.fontSizeSmall
                                textColor: modelData.unknown ? theme.warn : theme.stateOn
                            }
                            SLabel {
                                width: 50
                                text: modelData.dlc
                                fontSize: theme.fontSizeSmall
                                textColor: theme.textMuted
                            }
                            SLabel {
                                width: 500
                                text: modelData.data
                                fontSize: theme.fontSizeSmall
                                textColor: modelData.unknown ? theme.warn : theme.textSecondary
                            }
                        }
                    }
                }
            }

            SLabel {
                anchors.centerIn: parent
                visible: root.traceLines.length === 0
                text: root.traceError.length ? root.traceError
                                             : "the bus is quiet \u2014 no frame in the window"
                fontSize: theme.fontSizeBody
                textColor: root.traceError.length ? theme.warn : theme.textMuted
            }
        }

        // ---------------- unknown ids ----------------
        SCard {
            id: unknownView
            x: 24
            y: 128
            width: parent.width - 48
            height: parent.height - 170
            radius: theme.radiusCard
            bg: theme.cardBg
            borderColor: theme.cardBorder
            padding: 8
            visible: root.tab === 3

            SLabel {
                width: parent.width
                text: "Ids no decoder claims yet \u2014 this list is the decode backlog. "
                      + "Watch one while you do exactly one thing in the car."
                fontSize: theme.fontSizeSmall
                textColor: theme.textMuted
            }

            Row {
                y: 26
                width: parent.width
                height: 24
                SLabel { width: 80; text: "id"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 120; text: "frames"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 120; text: "period"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
                SLabel { width: 400; text: "last payload"; fontSize: theme.fontSizeSmall; textColor: theme.textMuted }
            }

            Flickable {
                y: 52
                width: parent.width
                height: parent.height - 52
                clip: true
                contentHeight: unknownColumn.height
                Column {
                    id: unknownColumn
                    width: unknownView.width - 16
                    Repeater {
                        model: root.unknownRows
                        delegate: Rectangle {
                            width: unknownColumn.width
                            height: 30
                            color: index % 2 ? theme.cardBg : theme.pageBg
                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                SLabel {
                                    width: 80
                                    text: modelData.id
                                    fontSize: theme.fontSizeBody
                                    textColor: theme.warn
                                }
                                SLabel {
                                    width: 120
                                    text: modelData.count
                                    fontSize: theme.fontSizeSmall
                                    textColor: theme.textDim
                                }
                                SLabel {
                                    width: 120
                                    text: modelData.period > 0 ? (modelData.period + " ms") : "-"
                                    fontSize: theme.fontSizeSmall
                                    textColor: theme.textDim
                                }
                                SLabel {
                                    width: 400
                                    text: modelData.data
                                    fontSize: theme.fontSizeSmall
                                    textColor: theme.textSecondary
                                }
                            }
                        }
                    }
                }
            }

            SLabel {
                anchors.centerIn: parent
                visible: root.unknownRows.length === 0
                text: root.unknownError.length ? root.unknownError
                                               : "every id on this bus has a name"
                fontSize: theme.fontSizeBody
                textColor: root.unknownError.length ? theme.warn : theme.textMuted
            }
        }

        Item {
            id: footer
            x: 24
            width: parent.width - 48
            height: 26
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            SStatusLine {
                text: "read-only monitor \u00b7 cand " + root.base
                      + " \u00b7 transmit stays in the daemon"
            }
        }
    }
    // ---------------- campaign ----------------
    SCard {
        id: campaignView
        x: 24
        y: 128
        width: parent.width - 48
        height: parent.height - 170
        radius: theme.radiusCard
        bg: theme.cardBg
        borderColor: theme.cardBorder
        padding: 8
        visible: root.tab === 4

        SLabel {
            width: parent.width
            text: "Walk the checklist during the drive: each tap writes a timestamped marker into the recording, "
                  + "so afterwards \u201ccand --replay <dump> --mode campaign\u201d prints what each step changed."
            fontSize: theme.fontSizeSmall
            textColor: theme.textMuted
        }

        // Group dropdown: what you are testing right now (Doors, Lights, …).
        // One row per step below, so a single thing can be measured alone.
        SButton {
            id: groupButton
            y: 24
            width: 250
            height: 46
            radius: theme.radiusButton
            fontSize: theme.fontSizeBody
            label: "Group: " + root.campaignGroups[root.campaignGroup] + "  \u25BE"
            bg: theme.panelBg
            borderColor: root.campaignGroupOpen ? theme.stateOn : theme.panelBorder
            beepOnClick: true
            onClicked: root.campaignGroupOpen = !root.campaignGroupOpen
        }
        SButton {
            x: 262
            y: 24
            width: 250
            height: 46
            radius: theme.radiusButton
            fontSize: theme.fontSizeBody
            label: "Next: " + (root.campaignPos() >= 0
                                ? root.campaignSteps[root.campaignStep].label : "\u2014")
            selected: true
            beepOnClick: true
            onClicked: root.campaignNext()
        }
        SLabel {
            x: 524
            y: 36
            width: parent.width - 536
            text: root.campaignError.length ? root.campaignError
                  : ("step " + (root.campaignPos() + 1) + "/" + root.campaignRows().length
                     + "  \u00b7  " + root.campaignLog.length + " marker(s) recorded")
            fontSize: theme.fontSizeSmall
            textColor: root.campaignError.length ? theme.warn : theme.textDim
            elideText: true
        }

        // The dropdown panel (own list, no QtQuick.Controls dependency).
        Column {
            id: groupList
            visible: root.campaignGroupOpen
            y: 78
            width: 250
            z: 20
            Repeater {
                model: root.campaignGroups
                delegate: SButton {
                    width: 250
                    height: 40
                    radius: 0
                    fontSize: theme.fontSizeBody
                    labelInset: -1
                    label: modelData
                    selected: index === root.campaignGroup
                    bg: theme.panelBg
                    bgSelected: theme.selection
                    borderColor: theme.panelBorder
                    beepOnClick: true
                    onClicked: root.campaignSetGroup(index)
                }
            }
        }

        Flickable {
            y: 82
            visible: !root.campaignGroupOpen
            width: parent.width
            height: parent.height - 92
            clip: true
            contentHeight: campaignColumn.height
            Column {
                id: campaignColumn
                width: campaignView.width - 16
                spacing: 6
                Repeater {
                    model: root.campaignRows()
                    delegate: Row {
                        property var row: modelData
                        width: campaignColumn.width
                        height: 44
                        spacing: 8
                        Rectangle {
                            width: parent.width - 260
                            height: 44
                            radius: 8
                            color: row.idx === root.campaignStep ? theme.rowBg : "transparent"
                            border.width: 1
                            border.color: row.idx === root.campaignStep ? theme.stateOn : "transparent"
                            SLabel {
                                x: 12
                                anchors.verticalCenter: parent.verticalCenter
                                text: row.label
                                fontSize: theme.fontSizeBody
                                textColor: row.idx === root.campaignStep ? theme.textPrimary : theme.textSecondary
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: root.campaignStep = row.idx
                            }
                        }
                        SButton {
                            width: 120
                            height: 44
                            radius: 8
                            fontSize: theme.fontSizeSmall
                            label: "Mark"
                            bg: theme.panelBg
                            borderColor: theme.panelBorder
                            beepOnClick: true
                            onClicked: root.campaignPick(row.idx)
                        }
                        SButton {
                            width: 120
                            height: 44
                            radius: 8
                            fontSize: theme.fontSizeSmall
                            label: "Mark + next"
                            bg: theme.panelBg
                            borderColor: theme.panelBorder
                            beepOnClick: true
                            onClicked: { root.campaignStep = row.idx; root.campaignNext() }
                        }
                    }
                }
                SLabel {
                    visible: root.campaignLog.length > 0
                    text: "Recorded markers (newest last)"
                    fontSize: theme.fontSizeSmall
                    textColor: theme.textMuted
                }
                Repeater {
                    model: root.campaignLog
                    delegate: SLabel {
                        text: (modelData.ms !== undefined ? "@" + modelData.ms + "  " : "") + modelData.label
                        fontSize: theme.fontSizeSmall
                        textColor: theme.textSecondary
                    }
                }
            }
        }
    }

}
