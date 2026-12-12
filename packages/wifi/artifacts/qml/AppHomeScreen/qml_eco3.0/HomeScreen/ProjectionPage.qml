// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SCOURGE_PROJECTION_PAGE_260128
import QtQuick 2.0
import "../component"
import HMIEVENTS 1.0

Item {
    id: root
    objectName: "projectionPage"
    // Fill the host slot (launcher Loader, WifiPage overlay Loader, or the
    // stock wrapper): explicit 1920x720 bindings overflow every slot.
    anchors.fill: parent
    visible: requested && !AppHomeModel.isAtOtherApp
    enabled: !AppHomeModel.sysPopupShowing
    focus: visible
    signal goHome()

    property bool requested: false
    property bool busy: false
    property bool reading: false
    property int generation: 0
    property string source: "aa"
    property string message: ""
    property string summary: ""
    property var events: []
    property string projectionTab: "aa"
    property string radioMode: "off"
    property string apRole: "none"
    property bool apActive: false
    property string apSsid: ""
    property string carplaySsid: ""
    // 149 = this firmware's first valid 5 GHz channel (36-48 do not beacon on
    // the Broadcom FullMAC here); the daemon default is also 149.
    property int carplayChannel: 149
    property string wifiIp: ""
    property bool hudRunning: false
    property bool hudTapRunning: false
    property int hudDbusLines: 0
    property int hudTapLines: 0
    property bool hudUsbReady: false
    property int homeSeq: -1
    property double openedAt: 0
    readonly property string daemonBase: "http://127.0.0.1:8090"
    readonly property bool canConfigure: AppHomeModel.drivingRestriction === false
    // Set by the SCOURGE launcher/WiFiPage Loader when it hosts this page.
    property bool launcherManaged: false

    function open() {
        busy = false
        reading = false
        requested = true
        openedAt = Date.now()
        homeSeq = -1
        checkHome()
        refresh()
    }

    function close() {
        if (!requested) return
        requested = false
        ++generation
        // Stock-hosted, the wrapper's onGoHome calls close() itself;
        // emitting there too would recurse. Only the launcher needs it.
        if (launcherManaged) goHome()
    }

    function checkHome() {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE || !requested) return
            if (xhr.status !== 0 && xhr.status !== 200) return
            try {
                var d = JSON.parse(xhr.responseText)
                if (typeof d.seq !== "number") return
                if (homeSeq >= 0 && d.seq !== homeSeq && d.epoch * 1000 >= openedAt - 1000) close()
                homeSeq = d.seq
            } catch (e) { /* Native foreground/Back handlers remain active. */ }
        }
        xhr.open("GET", "file:///rw_data/wifi/home.json")
        xhr.send()
    }

    function request(method, path, done) {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            var d = null
            if (xhr.status === 200) {
                try { d = JSON.parse(xhr.responseText) } catch (e) { }
            }
            done(d && d.ok === true ? d : null, xhr.status)
        }
        xhr.open(method, daemonBase + path)
        xhr.send()
    }

    function refreshStatus() {
        request("GET", "/status", function(d) {
              if (!requested || !d) return
              radioMode = d.mode || "off"
              apRole = d.ap_role || "none"
            apActive = d.ap_active === true
            apSsid = d.ap_ssid || ""
            carplaySsid = d.carplay_ssid || ""
            carplayChannel = typeof d.carplay_channel === "number" && d.carplay_channel > 0 ? d.carplay_channel : 149
            wifiIp = d.ip || ""
          })
      }

      function refresh() {
          if (!requested || reading) return
        refreshStatus()
        refreshCapture()
        reading = true
        var serial = generation
        request("GET", "/projection/diagnostics?source=" + source, function(d) {
            if (serial !== generation || !requested) return
            reading = false
            summary = d ? d.summary : qsTr("Projection diagnostics unavailable")
            // Avoid jumping to the bottom on every unchanged poll.
            var next = d ? d.events : []
            if (JSON.stringify(events) !== JSON.stringify(next)) events = next
        })
    }

    function radioModeText() {
        if (radioMode === "client") return qsTr("Client")
        if (radioMode === "carplay" && apRole === "aa") return qsTr("Wireless AA AP")
        if (radioMode === "carplay") return qsTr("CarPlay AP")
        return qsTr("Off")
    }

    function refreshCapture() {
        request("GET", "/hud-capture/status", function(d) {
              if (!requested || !d) return
              hudRunning = d.running === true
              hudTapRunning = d.tap_running === true
              hudDbusLines = typeof d.dbus_lines === "number" ? d.dbus_lines : 0
              hudTapLines = typeof d.tap_lines === "number" ? d.tap_lines : 0
              hudUsbReady = d.usb_ready === true
          })
      }

    function hudStatusText() {
        var state = (hudRunning || hudTapRunning) ? qsTr("Capture fut") : qsTr("Capture áll")
        return state + " · D-Bus " + hudDbusLines + qsTr(" sor · MICOM ") + hudTapLines +
               qsTr(" sor") + (hudUsbReady ? "" : qsTr(" · nincs USB"))
    }

    function captureAction(path, accepted) {
        if (!canConfigure || busy) return
        busy = true
        request("POST", path, function(d, status) {
            busy = false
            if (!requested) return
            message = d ? accepted : qsTr("Capture request failed · HTTP ") + status
            refreshCapture()
            refresh()
        })
    }

    function startCaptureAndNavi() {
        if (!canConfigure || busy) return
        busy = true
        request("POST", "/hud-capture/start", function(d, status) {
            busy = false
            if (!requested) return
            if (!d) {
                message = qsTr("Capture start failed · HTTP ") + status
                refreshCapture()
                return
            }
            message = qsTr("Capture fut · gyári navi indul")
            refreshCapture()
            QML_Handler.qmlSendEvtKey(HMIEVENTS.KEY_EVT_REQUEST_TO_NAVI)
            close()
        })
    }

    function selectSource(kind) {
        if (source === kind) return
        ++generation
        reading = false
        source = kind
        summary = qsTr("Reading diagnostics…")
        events = []
        refresh()
    }

    function action(path, accepted) {
        if (!canConfigure || busy) return
        busy = true
        request("POST", path, function(d, status) {
            busy = false
            if (!requested) return
            message = d ? accepted : qsTr("Request failed · HTTP ") + status
            refresh()
        })
    }

    function openFactory() {
        // Native foreground event, independent of the Wi-Fi daemon.
        QML_Handler.qmlSendEvtKey(HMIEVENTS.EVT_MAIN_LIST_ITEMCLICKED, 502)
        close()
    }

    Connections {
        target: AppHomeModel
        ignoreUnknownSignals: true
        onButtonBackClicked: root.close()
        onSwitchToOtherApp: if (!root.launcherManaged) root.close()
        onIsAtOtherAppChanged: if (AppHomeModel.isAtOtherApp && !root.launcherManaged) root.close()
        onCurrentScreenChanged: if (!root.launcherManaged) root.close()
        onCurrentHomeAdvancedPageIdxChanged: if (!root.launcherManaged) root.close()
        onRequestHomeByPPChanged: if (AppHomeModel.requestHomeByPP && !root.launcherManaged) root.close()
        onSysPopupShowingChanged: if (AppHomeModel.sysPopupShowing && !root.launcherManaged) root.close()
    }
    Timer { interval: 4000; repeat: true; running: root.visible; onTriggered: root.refresh() }
    Timer { interval: 500; repeat: true; running: root.visible; onTriggered: root.checkHome() }
    STheme { id: theme }

    Rectangle {
        anchors.fill: parent
        anchors.topMargin: ConstantModel.MENU_BAR_Y
        color: theme.pageBg
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; preventStealing: true }

        Column {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 10
            Row {
                width: parent.width; spacing: 12
                SButton { width: 52; label: "‹"; beepOnClick: true; onClicked: root.close() }
                SLabel { width: 260; height: 40; text: qsTr("Phone Projection"); fontSize: theme.fontSizeLarge }
                SLabel {
                    width: parent.width - 360; height: 40
                    text: qsTr("Wi-Fi mode: ") + root.radioModeText() +
                          (root.apActive ? " · " + root.apSsid : "") +
                          (root.wifiIp ? " · " + root.wifiIp : "")
                    textColor: theme.textPrimary
                }
            }
            Row {
                width: parent.width; spacing: 10
                SButton { width: 190; label: qsTr("CarPlay"); selected: root.projectionTab === "carplay"; beepOnClick: true; onClicked: root.projectionTab = "carplay" }
                SButton { width: 240; label: qsTr("Wireless Android Auto"); selected: root.projectionTab === "aa"; beepOnClick: true; onClicked: root.projectionTab = "aa" }
            }
            SCard {
                width: parent.width; height: 64
                SLabel {
                    x: 16; y: 10; width: parent.width - 32; height: 44
                    text: root.radioModeText() + (root.apActive ? " · " + root.apSsid : "") +
                          (root.wifiIp ? " · IP " + root.wifiIp : "")
                    textColor: theme.textPrimary
                }
            }
            Row {
                width: parent.width; spacing: 8
                visible: root.projectionTab === "carplay"
                SButton { width: 190; label: qsTr("Factory projection"); beepOnClick: true; onClicked: root.openFactory() }
                SButton {
                    width: 210; label: qsTr("Start CarPlay AP"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/ap/start?method=static&purpose=carplay&channel=" + root.carplayChannel + "&ssid=" + encodeURIComponent(root.carplaySsid), qsTr("CarPlay access point requested"))
                }
                SButton {
                    width: 170; label: qsTr("Pair CarPlay"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/carplay/pair", qsTr("CarPlay pairing requested · not connected yet"))
                }
                SButton {
                    width: 140; label: qsTr("Pair Bluetooth"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/bt/pair", qsTr("Bluetooth pairing requested"))
                }
                SButton {
                    width: 140; label: qsTr("Stop pairing"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/bt/pair/stop", qsTr("Bluetooth stop requested"))
                }
                SButton {
                    width: 120; label: qsTr("Stop AP"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/ap/stop", qsTr("Access point stop requested"))
                }
            }
            Row {
                width: parent.width; spacing: 8
                visible: root.projectionTab === "aa"
                SButton {
                    width: 220; label: qsTr("Start Wireless AA AP"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/ap/start?method=static&purpose=aa&channel=149", qsTr("AA access point requested · not connected yet"))
                }
                SButton {
                    width: 166; label: qsTr("Pair Bluetooth"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/bt/pair", qsTr("Bluetooth pairing requested"))
                }
                SButton {
                    width: 150; label: qsTr("Stop pairing"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/bt/pair/stop", qsTr("Bluetooth stop requested"))
                }
                SButton {
                    width: 120; label: qsTr("Stop AP"); beepOnClick: true
                    buttonEnabled: root.canConfigure && !root.busy
                    onClicked: root.action("/ap/stop", qsTr("Access point stop requested"))
                }
            }
            SCard {
                width: parent.width; height: 132
                SLabel { x: 16; y: 8; width: parent.width - 32; height: 30; text: qsTr("Navi capture (HUD)"); fontSize: theme.fontSizeBody }
                SLabel { x: 16; y: 40; width: parent.width - 32; height: 26; text: root.hudStatusText() }
                Row {
                    x: 16; y: 68; spacing: 8
                    SButton { width: 280; label: qsTr("Capture + gyári navi"); beepOnClick: true; buttonEnabled: root.canConfigure && !root.busy; onClicked: root.startCaptureAndNavi() }
                    SButton { width: 130; label: qsTr("Stop"); beepOnClick: true; buttonEnabled: root.canConfigure && !root.busy; onClicked: root.captureAction("/hud-capture/stop", qsTr("Capture leállítva")) }
                    SButton { width: 220; label: qsTr("Mentés USB-re"); beepOnClick: true; buttonEnabled: root.canConfigure && !root.busy; onClicked: root.captureAction("/hud-capture/save", qsTr("Capture mentve USB-re")) }
                }
            }
            SLabel {
                width: parent.width; height: 26
                text: !root.canConfigure ? qsTr("Wireless settings available when parked")
                      : root.message || qsTr("An access point is not a projection session")
                textColor: theme.textDim
            }
            Row {
                width: parent.width; spacing: 8
                Repeater {
                    model: [{id: "aa", title: qsTr("Android Auto log")},
                            {id: "bt", title: qsTr("Bluetooth log")},
                            {id: "usb", title: qsTr("USB log")}]
                    delegate: SButton {
                        width: 190; label: modelData.title; selected: root.source === modelData.id
                        beepOnClick: true; onClicked: root.selectSource(modelData.id)
                    }
                }
                SButton { width: 140; label: qsTr("Refresh"); beepOnClick: true; onClicked: root.refresh() }
            }
            SCard {
                width: parent.width
                height: parent.height - y
                SLabel { x: 16; y: 12; width: parent.width - 32; height: 32; text: root.summary }
                ListView {
                    anchors.fill: parent
                    anchors.margins: 16
                    anchors.topMargin: 48
                    clip: true
                    model: root.events
                    onCountChanged: positionViewAtEnd()
                    delegate: SLabel { width: ListView.view.width; height: 28; text: modelData }
                }
                SLabel {
                    x: 16; y: 48; width: parent.width - 32; height: 28
                    visible: !root.events.length
                    text: qsTr("No matching events recorded")
                    textColor: theme.textMuted
                }
            }
        }
    }
}
