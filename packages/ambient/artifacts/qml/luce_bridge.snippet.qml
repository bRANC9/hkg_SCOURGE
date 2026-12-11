/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 * Derived from luce by LocalPaperAI (GPL-3.0-or-later): AppSetup bridge
 * snippet bind-mounted into the vendor AppSetup main.qml at runtime.
 */
    /* === GEN5W_AMBIENT_SYNC_BRIDGE_START === */
    Item {
        id: ambientSyncBridge
        visible: false

        property int lastSeq: -1
        property bool inFlight: false
        property int staleTicks: 0
        property int reportTick: 0

        property bool pendingRestore: false
        property int pendingSingle: -1
        property int pendingUpper: -1
        property int pendingLower: -1
        property int pendingBright: -1

        function reportState() {
            if (typeof modelUsm === "undefined" || modelUsm === null) return
            try {
                var u = modelUsm.usmLightsCustomColorUpper
                var l = modelUsm.usmLightsCustomColorBottom
                var s = modelUsm.usmLightsCustomColor
                var b = modelUsm.usmLightIndoorMoodBrightness
                var dl = modelUsm.usmLightsLinkDriveMode ? 1 : 0
                var cm = modelUsm.usmLightAmbientLightColorMode
                var xhr = new XMLHttpRequest()
                xhr.open("GET",
                    "http://127.0.0.1:8790/report?upper=" + u +
                    "&lower=" + l +
                    "&single=" + s +
                    "&bright=" + b +
                    "&drive_link=" + dl +
                    "&color_mode=" + cm +
                    "&busy=0",
                    true)
                xhr.send()
            } catch (e) {}
        }

        function applyOnePending() {
            if (typeof modelUsm === "undefined" || modelUsm === null) return
            /* Pace to at most one modelUsm write per 250ms tick so AppSetup's
             * internal 120ms CAN idle-reset frame always completes cleanly. */
            if (pendingSingle >= 0) {
                var sv = pendingSingle
                pendingSingle = -1
                if (pendingRestore || modelUsm.usmLightsCustomColor !== sv) {
                    modelUsm.usmLightsCustomColor = sv
                }
                return
            }
            if (pendingUpper >= 0) {
                var uv = pendingUpper
                pendingUpper = -1
                if (pendingRestore || modelUsm.usmLightsCustomColorUpper !== uv) {
                    modelUsm.usmLightsCustomColorUpper = uv
                }
                return
            }
            if (pendingLower >= 0) {
                var lv = pendingLower
                pendingLower = -1
                if (pendingRestore || modelUsm.usmLightsCustomColorBottom !== lv) {
                    modelUsm.usmLightsCustomColorBottom = lv
                }
                return
            }
            if (pendingBright >= 0) {
                var bv = pendingBright
                pendingBright = -1
                if (pendingRestore || modelUsm.usmLightIndoorMoodBrightness !== bv) {
                    modelUsm.usmLightIndoorMoodBrightness = bv
                }
                pendingRestore = false
                return
            }
            pendingRestore = false
        }

        function pollDaemon() {
            if (inFlight) {
                staleTicks++
                if (staleTicks > 12) {
                    inFlight = false
                    staleTicks = 0
                }
                return
            }
            inFlight = true
            staleTicks = 0
            try {
                var xhr = new XMLHttpRequest()
                xhr.onreadystatechange = function() {
                    if (xhr.readyState !== 4) return
                    inFlight = false
                    if (xhr.status !== 200 || !xhr.responseText) return
                    try {
                        var cmd = JSON.parse(xhr.responseText)
                        if (cmd.seq === lastSeq) return
                        lastSeq = cmd.seq
                        if (!cmd.active && !cmd.restore) return
                        pendingRestore = !!cmd.restore
                        if (cmd.zone === "single" && !cmd.restore) {
                            pendingSingle = cmd.upper
                            pendingUpper = -1
                            pendingLower = -1
                        } else {
                            pendingSingle = -1
                            pendingUpper = cmd.upper
                            pendingLower = cmd.lower
                        }
                        if (cmd.apply_bright || cmd.restore) {
                            pendingBright = cmd.brightness
                        }
                    } catch (e) {}
                }
                xhr.open("GET", "http://127.0.0.1:8790/cmd", true)
                xhr.send()
            } catch (e) {
                inFlight = false
            }
        }

        Timer {
            id: ambientSyncTimer
            interval: 250
            repeat: true
            running: true
            onTriggered: {
                if (ambientSyncBridge.reportTick === 0 || (ambientSyncBridge.reportTick % 16) === 0) {
                    ambientSyncBridge.reportState()
                }
                ambientSyncBridge.reportTick++
                ambientSyncBridge.applyOnePending()
                ambientSyncBridge.pollDaemon()
            }
        }
    }
    /* === GEN5W_AMBIENT_SYNC_BRIDGE_END === */
