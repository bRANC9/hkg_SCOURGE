// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Derived from luce by LocalPaperAI (GPL-3.0-or-later): LuceApp.qml,
// adapted as the SCOURGE Ambience page (launcher open/goHome contract
// plus a scale-to-slot wrapper for the 1920x720 design).
import QtQuick 2.3
import HMIEVENTS 1.0

/*
 * LuceApp.qml — Native Hyundai Gen5W_L eco3.0 "Vehicle settings -> Light -> Ambient light"
 * styled touchscreen app for luce (1920x720, Qt 5.4, pure QtQuick 2.3 + ES5 JS).
 *
 * Authentic 3-column Hyundai USM layout (640 | 640 | 640):
 *   - Top bar (y: 90..180): pure obsidian / day surface, minimal back button, centered title
 *   - Col 1 (x: 0..640):    single-line category rail (108px rows) with Hyundai cyan bottom-glow
 *   - Col 2 (x: 640..1280): native radio rows (with OEM color swatches) & checkbox rows (with subtext)
 *   - Col 3 (x: 1280..1920): centered context caption + monochrome IONIQ 6 cabin wireframe with live
 *                            dual-zone Upper (0x4AD) & Lower (0x05F) ambient light glow
 */
Item {
    id: root
    clip: true
    signal goHome()
    property bool launcherManaged: false
    function open() {}
    // Hide first (stock hosts have no close signal handler - the wrapper
    // listens to goHome and calls close() itself, so emitting there would
    // recurse). Only a managed host needs goHome to unload the page.
    function close() { visible = false; if (launcherManaged) goHome() }

    Rectangle {
        id: appRoot
        width: 1920
        height: 720
        transformOrigin: Item.TopCenter
        anchors.horizontalCenter: parent.horizontalCenter
        y: 0
        scale: root.height > 0 ? root.height / 720 : 1

    // Live Day / Night detection straight from AppHomeModel
    property bool isDay: (typeof AppHomeModel !== "undefined" && AppHomeModel.dayLightSuffix === "#GUI_DAY")

    // Language ("it" | "en"), persisted in /rw_data/luce/settings.conf via luced
    property string appLang: "en"
    function tr(itText, enText) {
        return appLang === "it" ? itText : enText;
    }

    // Authentic Hyundai Gen5W_L Vehicle Settings (USM Light) Palette
    property string cBg:          isDay ? "#F2F3F5" : "#0A0B0D"
    property string cTopBar:      isDay ? "#ECEEF1" : "#0D0E12"
    property string cDivider:     isDay ? "#D5D9DF" : "#1C1F25"
    property string cColDivider:  isDay ? "#CBD0D8" : "#22262E"
    property string cPressed:     isDay ? "#E0EFF7" : "#111922"
    property string cBtnBg:       isDay ? "#FFFFFF" : "#14161B"
    property string cBtnBorder:   isDay ? "#C5CCD4" : "#2A2E36"
    property string cCtrlOff:     isDay ? "#D4DAE2" : "#1D2027"
    property string cCtrlBorder:  isDay ? "#AEB7C2" : "#303540"
    property string cText:        isDay ? "#222830" : "#E6E9EE"
    property string cTextSub:     isDay ? "#67717D" : "#7B828E"
    property string cTextCaption: isDay ? "#454E59" : "#B6BCC6"
    property string cAccent:      isDay ? "#009AD6" : "#00B4F0"
    property string cTeal:        isDay ? "#00A88F" : "#12D1B4"
    property string cWarn:        isDay ? "#D97706" : "#F59E0B"
    property string cDanger:      isDay ? "#C93B3B" : "#EF5350"
    property string cToastBg:     isDay ? "#2C3540" : "#1A2029"

    color: cBg
    signal closeRequested()

    property string apiBase: "http://127.0.0.1:8790"
    property int currentTab: 0 // 0=Sync mode, 1=Alerts & effects, 2=BCM protection, 3=Live telemetry, 4=Settings
    property bool backendOnline: false
    property bool isDestroyed: false
    property bool statusInFlight: false
    property var statusXhr: null
    property string toastText: ""
    property bool toastIsError: false

    // Live daemon telemetry
    property string curMode: "dual"
    property string curProfile: "safe"
    property bool eepromSafe: true
    property int minIntervalMs: 2000
    property bool brightSync: false
    property bool autoCharge: true
    property bool regenOverlay: true
    property bool alertTurn: true
    property bool alertBsm: true
    property bool alertDoor: true

    property real speedKmh: 0.0
    property string speedSource: "none"
    property bool audioActive: false
    property real audioEnergy: 0.0
    property real audioBass: 0.0
    property real audioMid: 0.0
    property real audioHigh: 0.0
    property bool audioBeat: false

    property real evSoc: -1.0
    property bool evCharging: false
    property bool evDcCharging: false
    property real evChargeKw: 0.0
    property int evPowerKw: 0
    property bool evPowerValid: false

    property string activeAlert: "none"
    property bool turnLeft: false
    property bool turnRight: false
    property bool bsmWarn: false
    property bool doorOpen: false

    property int upperIdx: 8
    property string upperHex: "#00b4ff"
    property int lowerIdx: 15
    property string lowerHex: "#003eff"
    property int curBright: 7
    property bool bridgeConnected: false
    property bool driveLink: false

    property int txUpper: 0
    property int txLower: 0
    property int txBright: 0
    property int txLastHour: 0
    property int maxTxPerHour: 1800
    property int txRateLimited: 0

    // Prevent taps from falling through to Home grid underneath
    MouseArea {
        anchors.fill: parent
        onClicked: {}
    }

    function playBeep() {
        if (typeof QML_Handler !== "undefined") {
            QML_Handler.qmlSendEvtKey(HMIEVENTS.EVT_HOME_SOUND_BEEP_PLAY);
        }
    }

    function showToast(msg, isErr) {
        toastText = msg || "";
        toastIsError = !!isErr;
        toastTimer.restart();
    }

    function hexToRgba(h, alpha) {
        if (!h || h.length < 7) return "rgba(0,180,255," + alpha + ")";
        var r = parseInt(h.substr(1, 2), 16);
        var g = parseInt(h.substr(3, 2), 16);
        var b = parseInt(h.substr(5, 2), 16);
        return "rgba(" + r + "," + g + "," + b + "," + alpha + ")";
    }

    function rightCaption() {
        if (driveLink) {
            return tr("Disattiva 'Collega a modalità di guida' nelle impostazioni OEM per evitare sovrascritture.",
                      "Turn off OEM 'Link to drive mode' so the BCM does not override custom colours.");
        }
        if (currentTab === 0) {
            if (curMode === "dual")   return tr("Fascia superiore legata alla velocità, inferiore sincronizzata alla musica.", "Upper ambient strip tracks speed; lower strip pulses to playing music.");
            if (curMode === "speed")  return tr("Gradiente continuo di colore dall'azzurro al rosso in base alla velocità.", "Smoothly shifts ambient colour from ice blue to red with vehicle speed.");
            if (curMode === "music")  return tr("Analisi audio ALSA a 3 bande in tempo reale senza latenza né glitch.", "Real-time 3-band ALSA audio reactive ambient colour without glitches.");
            if (curMode === "charge") return tr("Colore e respiro luminoso guidati dalla percentuale batteria in ricarica.", "Pulses cabin lighting by battery state of charge while charging.");
            if (curMode === "regen")  return tr("Verde in frenata rigenerativa, ciano-rosso in forte accelerazione.", "Shifts upper strip green on heavy regen and cyan to red on acceleration.");
            return tr("Sincronizzazione disattivata. Ripristinato il colore originale dell'auto.", "Sync paused. Your saved stock ambient colour has been restored.");
        }
        if (currentTab === 1) {
            return tr("Scegli quali eventi dell'auto possono attivare accenti luminosi temporanei.",
                      "Select which vehicle events trigger temporary ambient light accents.");
        }
        if (currentTab === 2) {
            return tr("Limita la frequenza delle scritture CAN USM per proteggere la memoria EEPROM della BCM.",
                      "Rate-limits CAN USM setting writes to protect the BCM's EEPROM.");
        }
        if (currentTab === 3) {
            return tr("Valori CAN / D-Bus e spettro audio in tempo reale con test rapidi da fermo.",
                      "Live vehicle CAN / D-Bus signals and audio spectrum with parked demo triggers.");
        }
        return tr("Le preferenze di lingua, modalità e protezione sono salvate in /rw_data/luce/settings.conf.",
                  "Language, mode, and protection preferences persist across reboots.");
    }

    function applyStatus(d) {
        if (!d) return;
        backendOnline = true;
        if (d.lang === "en" || d.lang === "it") appLang = d.lang;
        if (d.mode !== undefined) curMode = d.mode;
        if (d.profile !== undefined) curProfile = d.profile;
        if (d.eeprom_safe !== undefined) eepromSafe = !!d.eeprom_safe;
        if (d.min_interval_ms !== undefined) minIntervalMs = d.min_interval_ms;
        if (d.bright_sync !== undefined) brightSync = !!d.bright_sync;
        if (d.auto_charge !== undefined) autoCharge = !!d.auto_charge;
        if (d.regen_overlay !== undefined) regenOverlay = !!d.regen_overlay;
        if (d.alert_turn !== undefined) alertTurn = !!d.alert_turn;
        if (d.alert_bsm !== undefined) alertBsm = !!d.alert_bsm;
        if (d.alert_door !== undefined) alertDoor = !!d.alert_door;

        if (d.speed_kmh !== undefined) speedKmh = d.speed_kmh;
        if (d.speed_source !== undefined) speedSource = d.speed_source;
        if (d.audio_active !== undefined) audioActive = !!d.audio_active;
        if (d.audio_energy !== undefined) audioEnergy = d.audio_energy;
        if (d.audio_bass !== undefined) audioBass = d.audio_bass;
        if (d.audio_mid !== undefined) audioMid = d.audio_mid;
        if (d.audio_high !== undefined) audioHigh = d.audio_high;
        if (d.beat !== undefined) audioBeat = !!d.beat;

        if (d.ev_soc !== undefined) evSoc = d.ev_soc;
        if (d.ev_charging !== undefined) evCharging = !!d.ev_charging;
        if (d.ev_dc_charging !== undefined) evDcCharging = !!d.ev_dc_charging;
        if (d.ev_charge_kw !== undefined) evChargeKw = d.ev_charge_kw;
        if (d.ev_power_kw !== undefined) evPowerKw = d.ev_power_kw;
        if (d.ev_power_valid !== undefined) evPowerValid = !!d.ev_power_valid;

        if (d.active_alert !== undefined) activeAlert = d.active_alert;
        if (d.turn_left !== undefined) turnLeft = !!d.turn_left;
        if (d.turn_right !== undefined) turnRight = !!d.turn_right;
        if (d.bsm_warn !== undefined) bsmWarn = !!d.bsm_warn;
        if (d.door_open !== undefined) doorOpen = !!d.door_open;

        var colorsChanged = false;
        if (d.upper_idx !== undefined) upperIdx = d.upper_idx;
        if (d.upper_hex !== undefined && d.upper_hex !== upperHex) { upperHex = d.upper_hex; colorsChanged = true; }
        if (d.lower_idx !== undefined) lowerIdx = d.lower_idx;
        if (d.lower_hex !== undefined && d.lower_hex !== lowerHex) { lowerHex = d.lower_hex; colorsChanged = true; }
        if (d.brightness !== undefined && d.brightness !== curBright) { curBright = d.brightness; colorsChanged = true; }
        if (d.bridge_connected !== undefined) bridgeConnected = !!d.bridge_connected;
        if (d.drive_link !== undefined) driveLink = !!d.drive_link;

        if (d.tx_count_upper !== undefined) txUpper = d.tx_count_upper;
        if (d.tx_count_lower !== undefined) txLower = d.tx_count_lower;
        if (d.tx_count_bright !== undefined) txBright = d.tx_count_bright;
        if (d.tx_last_hour !== undefined) txLastHour = d.tx_last_hour;
        if (d.max_tx_per_hour !== undefined) maxTxPerHour = d.max_tx_per_hour;
        if (d.tx_rate_limited !== undefined) txRateLimited = d.tx_rate_limited;

        if (colorsChanged) repaintCabin();
    }

    function fetchStatus() {
        if (isDestroyed || statusInFlight) return;
        statusInFlight = true;
        var xhr = new XMLHttpRequest();
        statusXhr = xhr;
        statusWatchdog.restart();
        xhr.onreadystatechange = function() {
            if (isDestroyed) return;
            if (xhr.readyState !== XMLHttpRequest.DONE) return;
            statusWatchdog.stop();
            statusXhr = null;
            statusInFlight = false;
            if (xhr.status === 200 && xhr.responseText) {
                try {
                    applyStatus(JSON.parse(xhr.responseText));
                } catch (e) {
                    backendOnline = false;
                }
            } else {
                backendOnline = false;
            }
        };
        xhr.open("GET", apiBase + "/status");
        xhr.send();
    }

    function sendCmd(path, okToast) {
        if (isDestroyed) return;
        var xhr = new XMLHttpRequest();
        xhr.onreadystatechange = function() {
            if (isDestroyed) return;
            if (xhr.readyState !== XMLHttpRequest.DONE) return;
            if (xhr.status === 200) {
                if (okToast) showToast(okToast, false);
                fetchStatus();
            } else {
                showToast(tr("Servizio luce non raggiungibile", "luce service unreachable"), true);
            }
        };
        xhr.open("GET", apiBase + path);
        xhr.send();
    }

    function setLanguage(langCode) {
        if (langCode !== "it" && langCode !== "en") return;
        appLang = langCode;
        sendCmd("/settings?lang=" + langCode,
                langCode === "en" ? "Language set to English." : "Lingua impostata su Italiano.");
    }

    Timer {
        id: statusWatchdog
        interval: 2500
        repeat: false
        onTriggered: {
            if (statusXhr) { try { statusXhr.abort(); } catch (e) {} statusXhr = null; }
            statusInFlight = false;
            backendOnline = false;
        }
    }

    Timer {
        id: pollTimer
        interval: 600
        repeat: true
        running: appRoot.visible && !(typeof AppHomeModel !== "undefined" && AppHomeModel.isAtOtherApp)
        onTriggered: fetchStatus()
    }

    Timer {
        id: toastTimer
        interval: 2400
        repeat: false
        onTriggered: toastText = ""
    }

    function repaintCabin() {
        upperGlowCanvas.requestPaint();
        lowerGlowCanvas.requestPaint();
    }

    onIsDayChanged: repaintCabin()
    onCurModeChanged: repaintCabin()

    Component.onCompleted: {
        fetchStatus();
        repaintCabin();
    }
    Component.onDestruction: {
        isDestroyed = true;
        pollTimer.stop();
        statusWatchdog.stop();
        if (statusXhr) { try { statusXhr.abort(); } catch (e) {} statusXhr = null; }
    }

    // =========================================================================
    // OEM TITLE BAR (y: 90..180, height: 90px) — Matches Vehicle settings -> Light
    // =========================================================================
    Rectangle {
        id: titleBar
        x: 0; y: 90; width: 1920; height: 90
        color: cTopBar
        z: 10

        Rectangle {
            anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
            height: 1; color: cDivider
        }

        // Minimal OEM rounded-square back button with crisp vector chevron
        Rectangle {
            x: 18; y: 12; width: 136; height: 66; radius: 12
            color: backMa.pressed ? cPressed : cBtnBg
            border.color: backMa.pressed ? cAccent : cBtnBorder
            border.width: 1
            Row {
                anchors.centerIn: parent
                spacing: 10
                Canvas {
                    id: backChevron
                    width: 16; height: 26
                    anchors.verticalCenter: parent.verticalCenter
                    property string col: backMa.pressed ? cAccent : cText
                    onColChanged: requestPaint()
                    Component.onCompleted: requestPaint()
                    onPaint: {
                        var ctx = getContext("2d");
                        ctx.clearRect(0, 0, width, height);
                        ctx.strokeStyle = col;
                        ctx.lineWidth = 2.6;
                        ctx.lineCap = "round";
                        ctx.lineJoin = "round";
                        ctx.beginPath();
                        ctx.moveTo(12, 4);
                        ctx.lineTo(4, 13);
                        ctx.lineTo(12, 22);
                        ctx.stroke();
                    }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Home"
                    color: backMa.pressed ? cAccent : cText
                    font.family: "HKMC_FONT_R"
                    font.pixelSize: 28
                }
            }
            MouseArea {
                id: backMa; anchors.fill: parent
                onClicked: { playBeep(); appRoot.closeRequested(); }
            }
        }

        // Centered clean Hyundai Settings title (HKMC_FONT_R 38px)
        Text {
            anchors.centerIn: parent
            text: tr("Luce ambientale · luce", "Ambient light · luce")
            color: cText
            font.family: "HKMC_FONT_R"
            font.pixelSize: 38
        }

        // Subtle right live connection dot (no noisy chrome)
        Row {
            anchors.right: parent.right; anchors.rightMargin: 28
            anchors.verticalCenter: parent.verticalCenter
            spacing: 10
            Rectangle {
                width: 10; height: 10; radius: 5
                anchors.verticalCenter: parent.verticalCenter
                color: !backendOnline ? cDanger : (bridgeConnected ? cTeal : cWarn)
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: !backendOnline ? "offline" : (curMode === "off" ? "OEM" : (curMode + " · " + curProfile))
                color: !backendOnline ? cDanger : cTextSub
                font.family: "HKMC_FONT_R"
                font.pixelSize: 24
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
            height: 1; color: cColDivider
        }
    }

    // =========================================================================
    // COLUMN 1: LEFT CATEGORY MENU (x: 0..640, y: 180..720) — 5 x 108px OEM Rows
    // =========================================================================
    Item {
        id: colLeft
        x: 0; y: 180; width: 640; height: 540

        Column {
            anchors.fill: parent

            Repeater {
                model: [
                    tr("Modalità sync", "Sync mode"),
                    tr("Avvisi ed effetti", "Alerts & effects"),
                    tr("Protezione BCM", "BCM protection"),
                    tr("Telemetria live", "Live telemetry"),
                    tr("Impostazioni", "Settings")
                ]
                delegate: Item {
                    width: 640; height: 106
                    property bool active: appRoot.currentTab === index

                    // Pressed highlight
                    Rectangle {
                        anchors.fill: parent
                        visible: railMa.pressed
                        color: cPressed
                    }

                    // Signature Hyundai USM subtle bottom cyan glow on selected category
                    Rectangle {
                        anchors.left: parent.left; anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 54
                        visible: parent.active
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: "transparent" }
                            GradientStop { position: 1.0; color: isDay ? "#20009AD6" : "#2200B4F0" }
                        }
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left; anchors.leftMargin: 36
                        anchors.right: parent.right; anchors.rightMargin: 28
                        text: modelData
                        color: parent.active ? cAccent : cText
                        font.family: "HKMC_FONT_R"
                        font.pixelSize: 36
                        elide: Text.ElideRight
                    }

                    // Hairline divider (or glowing cyan underline on active row)
                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left; anchors.right: parent.right
                        anchors.leftMargin: parent.active ? 0 : 20
                        anchors.rightMargin: parent.active ? 0 : 20
                        height: parent.active ? 2 : 1
                        color: parent.active ? cAccent : cDivider
                    }

                    MouseArea {
                        id: railMa; anchors.fill: parent
                        onClicked: {
                            playBeep();
                            appRoot.currentTab = index;
                        }
                    }
                }
            }
        }

        // Right vertical hairline divider separating Col 1 & Col 2
        Rectangle {
            anchors.top: parent.top; anchors.bottom: parent.bottom; anchors.right: parent.right
            width: 1; color: cColDivider
        }
    }

    // =========================================================================
    // COLUMN 2: MIDDLE INTERACTIVE LIST (x: 640..1280, y: 180..720) — Native USM Delegates
    // =========================================================================
    Item {
        id: colMid
        x: 640; y: 180; width: 640; height: 540
        clip: true

        // ---------- TAB 0: SYNC MODE (Exact Hyundai Ambient light -> Colour radio + swatch list) ----------
        ListView {
            id: modeList
            anchors.fill: parent
            visible: currentTab === 0
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: [
                { id: "dual",   label: tr("Dual-Zone (Velocità + Musica)", "Dual-Zone (Speed + Music)"), swA: upperHex, swB: lowerHex, dual: true },
                { id: "speed",  label: tr("Sincronizza con velocità", "Sync with speed"),                swA: "#00B4FF", swB: "#FE2200", dual: false },
                { id: "music",  label: tr("Sincronizza con musica", "Sync with music"),                  swA: "#E800FE", swB: "#E800FE", dual: false },
                { id: "charge", label: tr("Progresso ricarica EV", "EV charging glow"),                  swA: "#12D1B4", swB: "#12D1B4", dual: false },
                { id: "regen",  label: tr("Regen / Accelerazione", "Regen / Acceleration"),              swA: "#77FEC4", swB: "#FE001E", dual: true },
                { id: "off",    label: tr("Disattiva (Colore OEM)", "Off (Restore stock)"),              swA: "#6B7280", swB: "#6B7280", dual: false }
            ]
            delegate: Item {
                width: 632; height: 108
                property bool selected: appRoot.curMode === modelData.id

                Rectangle {
                    anchors.fill: parent
                    visible: modeRowMa.pressed
                    color: cPressed
                }

                // Native Hyundai circular radio button (left)
                Rectangle {
                    id: mRadio
                    x: 34; anchors.verticalCenter: parent.verticalCenter
                    width: 38; height: 38; radius: 19
                    color: parent.selected ? "transparent" : cCtrlOff
                    border.color: parent.selected ? cAccent : cCtrlBorder
                    border.width: parent.selected ? 3 : 1
                    Rectangle {
                        visible: parent.parent.selected
                        anchors.centerIn: parent
                        width: 18; height: 18; radius: 9
                        color: cAccent
                    }
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: mRadio.right; anchors.leftMargin: 26
                    anchors.right: swatchBox.left; anchors.rightMargin: 16
                    text: modelData.label
                    color: parent.selected ? cAccent : cText
                    font.family: "HKMC_FONT_R"
                    font.pixelSize: 32
                    elide: Text.ElideRight
                }

                // Native Hyundai 40x40 square colour swatch on right (matching Polar white / Ocean blue)
                Rectangle {
                    id: swatchBox
                    anchors.right: parent.right; anchors.rightMargin: 34
                    anchors.verticalCenter: parent.verticalCenter
                    width: 40; height: 40; radius: 3
                    color: modelData.swA
                    border.color: isDay ? "#30000000" : "#40FFFFFF"
                    border.width: 1
                    Rectangle {
                        visible: modelData.dual
                        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                        height: 20
                        color: modelData.swB
                    }
                }

                Rectangle {
                    anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                    anchors.leftMargin: 24; anchors.rightMargin: 24
                    height: 1; color: cDivider
                }

                MouseArea {
                    id: modeRowMa; anchors.fill: parent
                    onClicked: {
                        playBeep();
                        sendCmd("/mode?set=" + modelData.id, modelData.label);
                    }
                }
            }
        }

        // Thin OEM scrollbar for Mode list
        Rectangle {
            visible: currentTab === 0 && modeList.contentHeight > modeList.height
            anchors.right: parent.right; anchors.rightMargin: 4
            y: Math.max(8, (modeList.contentY / Math.max(1, modeList.contentHeight)) * modeList.height)
            width: 4; radius: 2
            height: Math.max(48, (modeList.height / Math.max(1, modeList.contentHeight)) * modeList.height - 16)
            color: cCtrlBorder
        }

        // ---------- TAB 1: ALERTS & EFFECTS (Exact Hyundai Dimmed in dark / Sync with speed checkboxes) ----------
        ListView {
            id: alertList
            anchors.fill: parent
            visible: currentTab === 1
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: [
                { key: "auto_charge",   val: autoCharge,   title: tr("Glow ricarica automatico", "Auto charging glow"),    sub: tr("Mostra il colore SoC% durante la ricarica AC o DC.", "Pulse ambient colour by battery SoC% while charging.") },
                { key: "regen_overlay", val: regenOverlay, title: tr("Overlay Regen / Accel", "Regen / accel overlay"),    sub: tr("Fascia superiore verde in regen forte, rossa in spinta.", "Shift upper strip green on heavy regen, red on hard pull.") },
                { key: "alert_bsm",     val: alertBsm,     title: tr("Avviso angolo cieco", "Blind-spot warning"),         sub: tr("Flash rosso ad alta visibilità su avviso BCW / RCCW.", "High-visibility red flash during BCW / RCCW warnings.") },
                { key: "alert_door",    val: alertDoor,    title: tr("Luce welcome porte", "Door-open welcome"),           sub: tr("Illuminazione chiara all'apertura di porte o bagagliaio.", "Bright welcome glow whenever a door or trunk opens.") },
                { key: "alert_turn",    val: alertTurn,    title: tr("Flash quattro frecce", "Hazard accent flash"),       sub: tr("Accento ambra su emergenza (can1 0x413; L/R su C-CAN).", "Amber accent flash on hazard switch (can1 0x413).") },
                { key: "bright_sync",   val: brightSync,   title: tr("Sincronizza luminosità", "Sync brightness"),         sub: tr("Regola automaticamente la luminosità con velocità e audio.", "Adjust ambient brightness automatically with speed and audio.") }
            ]
            delegate: Item {
                width: 632; height: 152

                Rectangle {
                    anchors.fill: parent
                    visible: chkMa.pressed
                    color: cPressed
                }

                // Native Hyundai 40x40 rounded-square checkbox with crisp vector checkmark
                Rectangle {
                    id: chkBox
                    x: 34; y: 28
                    width: 40; height: 40; radius: 8
                    color: modelData.val ? cAccent : cCtrlOff
                    border.color: modelData.val ? cAccent : cCtrlBorder
                    border.width: 1
                    Canvas {
                        visible: modelData.val
                        anchors.centerIn: parent
                        width: 24; height: 22
                        onVisibleChanged: if (visible) requestPaint()
                        Component.onCompleted: requestPaint()
                        onPaint: {
                            var ctx = getContext("2d");
                            ctx.clearRect(0, 0, width, height);
                            ctx.strokeStyle = "#FFFFFF";
                            ctx.lineWidth = 3.2;
                            ctx.lineCap = "round";
                            ctx.lineJoin = "round";
                            ctx.beginPath();
                            ctx.moveTo(4, 11.5);
                            ctx.lineTo(9.5, 17);
                            ctx.lineTo(20, 5.5);
                            ctx.stroke();
                        }
                    }
                }

                Column {
                    anchors.left: chkBox.right; anchors.leftMargin: 24
                    anchors.right: parent.right; anchors.rightMargin: 28
                    y: 24
                    spacing: 8

                    Text {
                        width: parent.width
                        text: modelData.title
                        color: cText
                        font.family: "HKMC_FONT_R"
                        font.pixelSize: 33
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        text: modelData.sub
                        color: cTextSub
                        font.family: "HKMC_FONT_R"
                        font.pixelSize: 22
                        lineHeight: 1.2
                        wrapMode: Text.WordWrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                    }
                }

                Rectangle {
                    anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                    anchors.leftMargin: 24; anchors.rightMargin: 24
                    height: 1; color: cDivider
                }

                MouseArea {
                    id: chkMa; anchors.fill: parent
                    onClicked: {
                        playBeep();
                        var nv = modelData.val ? 0 : 1;
                        sendCmd("/mode?" + modelData.key + "=" + nv,
                                modelData.title + (nv ? ": ON" : ": OFF"));
                    }
                }
            }
        }

        // Thin OEM scrollbar for Alert list
        Rectangle {
            visible: currentTab === 1 && alertList.contentHeight > alertList.height
            anchors.right: parent.right; anchors.rightMargin: 4
            y: Math.max(8, (alertList.contentY / Math.max(1, alertList.contentHeight)) * alertList.height)
            width: 4; radius: 2
            height: Math.max(48, (alertList.height / Math.max(1, alertList.contentHeight)) * alertList.height - 16)
            color: cCtrlBorder
        }

        // ---------- TAB 2: BCM PROTECTION (Clean Hyundai Radio List + Subtle TX Row) ----------
        Column {
            anchors.fill: parent
            visible: currentTab === 2

            Repeater {
                model: [
                    { id: "safe",     title: tr("Sicuro (2,0 s)", "Safe (2.0 s)"),          sub: tr("≤ 0,5 Hz · max 1.800 TX/ora · Uso quotidiano", "≤ 0.5 Hz · max 1,800 TX/hr · Recommended daily") },
                    { id: "balanced", title: tr("Bilanciato (1,0 s)", "Balanced (1.0 s)"),  sub: tr("≤ 1,0 Hz · max 3.600 TX/ora · Transizioni morbide", "≤ 1.0 Hz · max 3,600 TX/hr · Smooth transitions") },
                    { id: "pulse",    title: tr("Pulse (0,4 s · demo)", "Pulse (0.4 s · demo)"), sub: tr("≤ 2,5 Hz · max 7.200 TX/ora · Solo demo brevi", "≤ 2.5 Hz · max 7,200 TX/hr · Short demos only") }
                ]
                delegate: Item {
                    width: 640; height: 118
                    property bool selected: appRoot.curProfile === modelData.id

                    Rectangle { anchors.fill: parent; visible: profMa.pressed; color: cPressed }

                    Rectangle {
                        id: pRadio
                        x: 34; y: 32
                        width: 38; height: 38; radius: 19
                        color: parent.selected ? "transparent" : cCtrlOff
                        border.color: parent.selected ? cAccent : cCtrlBorder
                        border.width: parent.selected ? 3 : 1
                        Rectangle {
                            visible: parent.parent.selected
                            anchors.centerIn: parent
                            width: 18; height: 18; radius: 9
                            color: cAccent
                        }
                    }

                    Column {
                        anchors.left: pRadio.right; anchors.leftMargin: 24
                        anchors.right: parent.right; anchors.rightMargin: 24
                        y: 22; spacing: 6
                        Text {
                            width: parent.width; text: modelData.title
                            color: parent.parent.selected ? cAccent : cText
                            font.family: "HKMC_FONT_R"; font.pixelSize: 33
                            elide: Text.ElideRight
                        }
                        Text {
                            width: parent.width; text: modelData.sub
                            color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 22
                            elide: Text.ElideRight
                        }
                    }

                    Rectangle {
                        anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                        anchors.leftMargin: 24; anchors.rightMargin: 24
                        height: 1; color: cDivider
                    }

                    MouseArea {
                        id: profMa; anchors.fill: parent
                        onClicked: {
                            playBeep();
                            sendCmd("/mode?profile=" + modelData.id, modelData.title);
                        }
                    }
                }
            }

            // Clean inline TX counter & bridge status row
            Item {
                width: 640; height: 182
                Column {
                    anchors.left: parent.left; anchors.leftMargin: 36
                    anchors.right: parent.right; anchors.rightMargin: 32
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 12

                    Row {
                        width: parent.width
                        Text {
                            width: parent.width * 0.55
                            text: tr("Scritture ultima ora", "Last-hour CAN writes")
                            color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 24
                        }
                        Text {
                            width: parent.width * 0.45
                            horizontalAlignment: Text.AlignRight
                            text: txLastHour + " / " + maxTxPerHour
                            color: eepromSafe ? cTeal : cWarn
                            font.family: "HKMC_FONT_R"; font.pixelSize: 24
                        }
                    }

                    Rectangle {
                        width: parent.width; height: 8; radius: 4
                        color: cCtrlOff
                        Rectangle {
                            width: Math.min(parent.width, Math.max(6, parent.width * (txLastHour / Math.max(1, maxTxPerHour))))
                            height: parent.height; radius: 4
                            color: eepromSafe ? cTeal : cWarn
                        }
                    }

                    Text {
                        width: parent.width
                        text: "Upper: " + txUpper + "   ·   Lower: " + txLower + "   ·   "
                              + tr("Filtrati: ", "Limited: ") + txRateLimited
                        color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 22
                    }

                    Text {
                        width: parent.width
                        text: bridgeConnected
                              ? tr("Bridge AppSetup: connesso (idle-reset 120 ms)", "AppSetup bridge: connected (120 ms idle-reset)")
                              : tr("Bridge AppSetup: non connesso", "AppSetup bridge: disconnected")
                        color: bridgeConnected ? cTeal : cDanger
                        font.family: "HKMC_FONT_R"; font.pixelSize: 22
                    }
                }
            }
        }

        // ---------- TAB 3: LIVE TELEMETRY & BENCH TEST (Clean Hyundai Key/Value List) ----------
        Column {
            anchors.fill: parent
            visible: currentTab === 3

            // Row 1: Speed
            Item {
                width: 640; height: 84
                Text { x: 36; anchors.verticalCenter: parent.verticalCenter; text: tr("Velocità", "Speed"); color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 28 }
                Text { anchors.right: parent.right; anchors.rightMargin: 34; anchors.verticalCenter: parent.verticalCenter; text: speedKmh.toFixed(1) + " km/h  (" + speedSource + ")"; color: cText; font.family: "HKMC_FONT_R"; font.pixelSize: 28 }
                Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.leftMargin: 24; anchors.rightMargin: 24; height: 1; color: cDivider }
            }
            // Row 2: Battery SoC & Charge
            Item {
                width: 640; height: 84
                Text { x: 36; anchors.verticalCenter: parent.verticalCenter; text: tr("Batteria EV", "EV battery"); color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 28 }
                Text {
                    anchors.right: parent.right; anchors.rightMargin: 34; anchors.verticalCenter: parent.verticalCenter
                    text: (evSoc >= 0 ? (evSoc.toFixed(1) + "%") : "--") + (evCharging ? (evDcCharging ? (" · DC " + evChargeKw.toFixed(0) + " kW") : (" · AC " + evChargeKw.toFixed(1) + " kW")) : tr(" · Non in carica", " · Idle"))
                    color: evCharging ? cTeal : cText; font.family: "HKMC_FONT_R"; font.pixelSize: 27
                }
                Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.leftMargin: 24; anchors.rightMargin: 24; height: 1; color: cDivider }
            }
            // Row 3: Live Drivetrain Power
            Item {
                width: 640; height: 84
                Text { x: 36; anchors.verticalCenter: parent.verticalCenter; text: tr("Potenza motori", "Drivetrain"); color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 28 }
                Text {
                    anchors.right: parent.right; anchors.rightMargin: 34; anchors.verticalCenter: parent.verticalCenter
                    text: evPowerValid ? ((evPowerKw > 0 ? "+" : "") + evPowerKw + " kW") : "--"
                    color: !evPowerValid ? cTextSub : (evPowerKw <= -20 ? cTeal : (evPowerKw >= 120 ? cDanger : cAccent))
                    font.family: "HKMC_FONT_R"; font.pixelSize: 28
                }
                Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.leftMargin: 24; anchors.rightMargin: 24; height: 1; color: cDivider }
            }
            // Row 4: Audio DSP (compact 3-band inline bars)
            Item {
                width: 640; height: 102
                Text { x: 36; y: 16; text: "Audio DSP"; color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 26 }
                Text { anchors.right: parent.right; anchors.rightMargin: 34; y: 16; text: audioActive ? (audioBeat ? "BEAT" : "LIVE") : tr("Silenzio", "Idle"); color: audioActive ? cTeal : cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 24 }
                Row {
                    x: 36; y: 60; width: 570; spacing: 14
                    Repeater {
                        model: [
                            { n: "B", v: audioBass, col: "#E800FE" },
                            { n: "M", v: audioMid,  col: "#00B4FF" },
                            { n: "H", v: audioHigh, col: "#12D1B4" }
                        ]
                        delegate: Row {
                            width: 180; spacing: 8
                            Text { text: modelData.n; color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 20; anchors.verticalCenter: parent.verticalCenter }
                            Rectangle {
                                width: 148; height: 10; radius: 5; color: cCtrlOff; anchors.verticalCenter: parent.verticalCenter
                                Rectangle { width: Math.max(4, parent.width * Math.min(1.0, Math.max(0.0, modelData.v))); height: parent.height; radius: 5; color: modelData.col }
                            }
                        }
                    }
                }
                Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.leftMargin: 24; anchors.rightMargin: 24; height: 1; color: cDivider }
            }
            // Row 5: Quick Demo Controls (clean 2x4 compact buttons)
            Item {
                width: 640; height: 180
                Text { x: 36; y: 18; text: tr("Simulazione da fermo", "Parked demo test"); color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 22 }
                Grid {
                    x: 34; y: 54; width: 572
                    columns: 4; columnSpacing: 10; rowSpacing: 12
                    Repeater {
                        model: [
                            { l: "0 km/h",   q: "/sim?speed=0" },
                            { l: "60 km/h",  q: "/sim?speed=60" },
                            { l: "130 km/h", q: "/sim?speed=130" },
                            { l: "Charge",   q: "/sim?charging=1&soc=35" },
                            { l: "Regen",    q: "/sim?power=-75" },
                            { l: "BSM",      q: "/sim?bsm=1" },
                            { l: "Door",     q: "/sim?door=1" },
                            { l: "Clear",    q: "/sim?clear=1" }
                        ]
                        delegate: Rectangle {
                            width: 135; height: 42; radius: 8
                            color: sBtnMa.pressed ? cPressed : cBtnBg
                            border.color: sBtnMa.pressed ? cAccent : cBtnBorder
                            border.width: 1
                            Text { anchors.centerIn: parent; text: modelData.l; color: sBtnMa.pressed ? cAccent : cText; font.family: "HKMC_FONT_R"; font.pixelSize: 21 }
                            MouseArea {
                                id: sBtnMa; anchors.fill: parent
                                onClicked: { playBeep(); sendCmd(modelData.q, modelData.l); }
                            }
                        }
                    }
                }
            }
        }

        // ---------- TAB 4: SETTINGS (Exact Hyundai Radio Rows for Persistent Language) ----------
        Column {
            anchors.fill: parent
            visible: currentTab === 4

            Repeater {
                model: [
                    { code: "en", title: "English",  sub: "Inglese" },
                    { code: "it", title: "Italiano", sub: "Italian" }
                ]
                delegate: Item {
                    width: 640; height: 118
                    property bool selected: appRoot.appLang === modelData.code

                    Rectangle { anchors.fill: parent; visible: lMa.pressed; color: cPressed }

                    Rectangle {
                        id: lRadio
                        x: 34; anchors.verticalCenter: parent.verticalCenter
                        width: 38; height: 38; radius: 19
                        color: parent.selected ? "transparent" : cCtrlOff
                        border.color: parent.selected ? cAccent : cCtrlBorder
                        border.width: parent.selected ? 3 : 1
                        Rectangle {
                            visible: parent.parent.selected
                            anchors.centerIn: parent
                            width: 18; height: 18; radius: 9
                            color: cAccent
                        }
                    }

                    Column {
                        anchors.left: lRadio.right; anchors.leftMargin: 24
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2
                        Text {
                            text: modelData.title
                            color: parent.parent.selected ? cAccent : cText
                            font.family: "HKMC_FONT_R"; font.pixelSize: 34
                        }
                        Text {
                            text: modelData.sub
                            color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 22
                        }
                    }

                    Rectangle {
                        anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right
                        anchors.leftMargin: 24; anchors.rightMargin: 24
                        height: 1; color: cDivider
                    }

                    MouseArea {
                        id: lMa; anchors.fill: parent
                        onClicked: { playBeep(); setLanguage(modelData.code); }
                    }
                }
            }

            // Clean OEM Info rows
            Item {
                width: 640; height: 120
                Column {
                    x: 36; anchors.verticalCenter: parent.verticalCenter; spacing: 6
                    Text { text: tr("Informazioni app", "App information"); color: cText; font.family: "HKMC_FONT_R"; font.pixelSize: 30 }
                    Text { text: "luce v0.2  ·  Hyundai IONIQ 6 Gen5W_L  ·  GPL-3.0"; color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 22 }
                }
                Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.leftMargin: 24; anchors.rightMargin: 24; height: 1; color: cDivider }
            }
        }

        // Right vertical hairline divider separating Col 2 & Col 3
        Rectangle {
            anchors.top: parent.top; anchors.bottom: parent.bottom; anchors.right: parent.right
            width: 1; color: cColDivider
        }
    }

    // =========================================================================
    // COLUMN 3: RIGHT CONTEXTUAL DESCRIPTION + LIVE CABIN ILLUSTRATION (x: 1280..1920)
    // Matches Hyundai Vehicle settings -> Light right pane!
    // =========================================================================
    Item {
        id: colRight
        x: 1280; y: 180; width: 640; height: 540

        // Centered description text at top (identical to Hyundai Light pane)
        Text {
            x: 36; y: 30; width: 568
            horizontalAlignment: Text.AlignHCenter
            text: rightCaption()
            color: driveLink ? cWarn : cTextCaption
            font.family: "HKMC_FONT_R"
            font.pixelSize: 26
            lineHeight: 1.18
            wrapMode: Text.WordWrap
        }

        // Monochrome studio IONIQ 6 interior render + live dual-zone optical light-maps (640x360)
        Item {
            id: cabinStage
            x: 0; y: 112; width: 640; height: 360

            // Subtle matte dark showcase frame only in Day mode (blends invisibly in Night mode)
            Rectangle {
                visible: isDay
                anchors.fill: parent
                anchors.leftMargin: 16; anchors.rightMargin: 16
                anchors.topMargin: 8; anchors.bottomMargin: 8
                radius: 14
                color: "#0E1014"
                border.color: "#CBD0D8"
                border.width: 1
            }

            Image {
                id: cabinImg
                anchors.fill: parent
                source: "cabin_bg.png"
                smooth: true
                fillMode: Image.PreserveAspectFit
            }

            // Live Upper Zone optical light-map (0x4AD: upper dash + top-down fluted door fade)
            Canvas {
                id: upperGlowCanvas
                anchors.fill: parent
                visible: appRoot.curMode !== "off"
                opacity: Math.max(0.45, Math.min(1.0, appRoot.curBright / 10.0 + 0.15))
                property string maskUrl: Qt.resolvedUrl("cabin_mask_upper.png")
                Component.onCompleted: loadImage(maskUrl)
                onImageLoaded: requestPaint()
                onPaint: {
                    var ctx = getContext("2d");
                    ctx.clearRect(0, 0, width, height);
                    if (appRoot.curMode === "off" || !isImageLoaded(maskUrl)) return;
                    ctx.save();
                    ctx.globalCompositeOperation = "source-over";
                    ctx.globalAlpha = 1.0;
                    ctx.drawImage(maskUrl, 0, 0, width, height);
                    ctx.globalCompositeOperation = "source-in";
                    ctx.fillStyle = appRoot.upperHex;
                    ctx.fillRect(0, 0, width, height);
                    // Crisp bright optical LED hot-core boost (alpha^2 weighting via source-atop)
                    ctx.globalCompositeOperation = "source-atop";
                    ctx.globalAlpha = 0.34;
                    ctx.drawImage(maskUrl, 0, 0, width, height);
                    ctx.restore();
                }
            }

            // Live Lower Zone optical light-map (0x05F: bottom-up fluted door wash + pockets + floating bridge)
            Canvas {
                id: lowerGlowCanvas
                anchors.fill: parent
                visible: appRoot.curMode !== "off"
                opacity: Math.max(0.45, Math.min(1.0, appRoot.curBright / 10.0 + 0.15))
                property string maskUrl: Qt.resolvedUrl("cabin_mask_lower.png")
                Component.onCompleted: loadImage(maskUrl)
                onImageLoaded: requestPaint()
                onPaint: {
                    var ctx = getContext("2d");
                    ctx.clearRect(0, 0, width, height);
                    if (appRoot.curMode === "off" || !isImageLoaded(maskUrl)) return;
                    ctx.save();
                    ctx.globalCompositeOperation = "source-over";
                    ctx.globalAlpha = 1.0;
                    ctx.drawImage(maskUrl, 0, 0, width, height);
                    ctx.globalCompositeOperation = "source-in";
                    ctx.fillStyle = appRoot.lowerHex;
                    ctx.fillRect(0, 0, width, height);
                    // Crisp bright optical LED hot-core boost
                    ctx.globalCompositeOperation = "source-atop";
                    ctx.globalAlpha = 0.28;
                    ctx.drawImage(maskUrl, 0, 0, width, height);
                    ctx.restore();
                }
            }
        }

        // Minimal OEM footer legend below cabin illustration (Upper & Lower hex swatches)
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 24
            spacing: 28

            Row {
                spacing: 10
                Rectangle {
                    width: 18; height: 18; radius: 3
                    anchors.verticalCenter: parent.verticalCenter
                    color: curMode === "off" ? cCtrlOff : upperHex
                    border.color: isDay ? "#30000000" : "#50FFFFFF"; border.width: 1
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Upper  " + upperHex.toUpperCase()
                    color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 22
                }
            }

            Row {
                spacing: 10
                Rectangle {
                    width: 18; height: 18; radius: 3
                    anchors.verticalCenter: parent.verticalCenter
                    color: curMode === "off" ? cCtrlOff : lowerHex
                    border.color: isDay ? "#30000000" : "#50FFFFFF"; border.width: 1
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Lower  " + lowerHex.toUpperCase()
                    color: cTextSub; font.family: "HKMC_FONT_R"; font.pixelSize: 22
                }
            }
        }
    }

    // Minimal OEM floating toast
    Rectangle {
        visible: toastText.length > 0
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: 22
        height: 54; radius: 27
        width: Math.min(1100, toastLbl.implicitWidth + 56)
        color: toastIsError ? cDanger : cToastBg
        border.color: cColDivider; border.width: 1
        z: 50
        Text {
            id: toastLbl
            anchors.centerIn: parent
            text: toastText
            color: "#FFFFFF"
            font.family: "HKMC_FONT_R"
            font.pixelSize: 24
        }
    }
}

    Connections { target: appRoot; onCloseRequested: root.close() }
}
