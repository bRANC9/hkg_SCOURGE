// WIFI_PAYLOAD_260128
// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
import QtQuick 2.0
import "../component"
import "../component/common"
import HMIEVENTS 1.0
import AppHome_Enum 1.0

Item {
    id: root
    STheme { id: theme }
    width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
    height: DEVICE_HEIGHT - ConstantModel.MENU_BAR_Y

    signal closed()

    // The launcher has a separate Projection page; legacy tiles keep these controls.
    property bool launcherManaged: false
    property bool showProjection: false

    // ---- overlay / foreground ownership ------------------------------
    // The page owns its visibility: callers use open()/close(), never
    // .visible.  Never paint while another app owns the Wayland surface,
    // otherwise taps fall through to it (UI_CONTEXT.md Rule 2).
    property bool requested: false
    property bool atOtherApp: typeof AppHomeModel !== "undefined"
                               ? AppHomeModel.isAtOtherApp : false
    property int homeSeq: 0
    property double homeEpoch: 0
    property string homeSource: "none"
    property bool homeMonitor: false
    property bool homeFileSeen: false
    property double openedAt: 0
    property bool homeBaselineValid: false
    property double homeEpochBaseline: 0
    property bool homeFallback: false
    property int openSerial: 0
    property int homeReadSerial: 0
    property int homeAcceptedRead: 0

    // Do not bind `visible` to `requested`.  Older Tweaks/Battery host
    // variants assign wifiPage.visible directly; a direct assignment
    // destroys a QML binding, which made Exit set requested=false while the
    // page stayed painted.  Keep the two properties synchronized explicitly
    // so both open()/close() and legacy host assignments work.
    visible: false
    focus: visible
    enabled: !(typeof AppHomeModel !== "undefined"
               && AppHomeModel.sysPopupShowing)

    function open() {
        // A stale AppHomeModel.isAtOtherApp must not swallow the tap: the flag
        // is only refreshed by code we replace.  Open, then re-check (below).
        openSerial++
        requested = true
        visible = true
        openedAt = Date.now()
        homeBaselineValid = false
        refresh()
        refreshHome()
    }
    function close() {
        if (!requested && !visible) return
        requested = false
        visible = false
        openSerial++
        homeBaselineValid = false
        closed()
    }

    onVisibleChanged: {
        console.log("[WifiPage] visible=" + visible + " requested=" + requested
                    + " atOtherApp=" + atOtherApp + " serial=" + openSerial)
        if (visible && !requested) {
            // Compatibility for a host that assigns .visible = true instead
            // of calling open().  Re-arm the page exactly once.
            requested = true
            openSerial++
            openedAt = Date.now()
            homeBaselineValid = false
            refresh()
            refreshHome()
        } else if (!visible && requested) {
            requested = false
        }
    }

    onRequestedChanged: {
        if (requested && !visible)
            visible = true
        else if (!requested && visible)
            visible = false
    }

    onAtOtherAppChanged: if (atOtherApp) autoClose()

    // Auto-close events only count once the overlay has been up briefly.  The
    // home screen we replaced is what maintained AppHomeModel's flags, so some
    // of them are stale and fired a few hundred ms after open, shutting the
    // page immediately.  Genuine navigation still closes it.
    function autoClose() {
        if (Date.now() - openedAt < 1200) return
        close()
    }

    // Steering-wheel Home/Star is a session-bus event; the daemon tails it
    // and bumps home_seq.  Any navigation or foreground change also closes
    // the overlay.  AppHomeModel.onButtonBackClicked is only the home
    // screen's own back affordance, not the steering-wheel key.
    Connections {
        target: (typeof AppHomeModel !== "undefined") ? AppHomeModel : null
        onButtonBackClicked: root.autoClose()
        onSwitchToOtherApp: root.autoClose()
        onIsAtOtherAppChanged: if (AppHomeModel.isAtOtherApp) root.autoClose()
        onCurrentScreenChanged: root.autoClose()
        onCurrentHomeAdvancedPageIdxChanged: root.autoClose()
        onRequestHomeByPPChanged: if (AppHomeModel.requestHomeByPP) root.autoClose()
        // A system popup is not a stale host flag: it must take the page down at
        // once, so it does not wait for the autoClose() grace window.  Fighting a
        // popup for the surface is the one thing the stock pages never do
        // (styleguide 4.6).
        onSysPopupShowingChanged: if (AppHomeModel.sysPopupShowing) root.close()
    }

    function acceptHome(d) {
        var hs = (typeof d.seq === "number") ? d.seq : 0
        var ep = (typeof d.epoch === "number") ? d.epoch : 0
        // Snapshot the first *fresh* response after open. A new daemon epoch
        // is a new counter domain, not a Home press or an unreachable count.
        if (!homeBaselineValid || ep !== homeEpochBaseline) {
            homeSeqBaseline = hs
            homeEpochBaseline = ep
            homeBaselineValid = requested
        } else if (requested && hs > homeSeqBaseline) {
            close()
        }
        homeSeq = hs
        homeEpoch = ep
        if (d.source) homeSource = d.source
        homeMonitor = d.monitor === true
    }

    readonly property bool showConsole: currentTab === 6
    property string consoleSource: "daemon"
    property bool consoleErrorsOnly: false
    property bool consoleBusy: false
    property int consoleRequest: 0
    property double consoleStart: -1
    property double consoleEnd: -1
    property string consoleToken: ""
    property string consoleNote: ""

    // ---- daemon state -------------------------------------------------
    property bool serviceOk: false
    // Last POST sent, shown while the daemon has not answered yet: a tap must be
    // visible even before the next status poll lands.
    property string pendingPost: ""
    property bool observationsFresh: false
    property string mode: "off"
    property bool wlanOn: false
    property bool driver: false
    property string ip: ""
    property string ssid: ""
    property int signalLevel: 0
    property bool apActive: false
    // How the AP is created and what it really is.  The daemon's vendor tether
    // path is refused on this unit (rc=0 rejected=1), so the method and the
    // actual band have to be visible instead of implied by the button state.
    property string apMethod: "static"
    // The BSSID the AP announces (the wlan0 MAC). The phone compares it with the
    // value the bootstrap sends, so the screen has to show the same one.
    property string apBssid: ""
    property string apPurpose: "ssh"
    // What the daemon says this AP is for.  One author for the answer ("what does
    // this AP actually do"): the daemon writes ap_role/ap_role_note, the page only
    // renders them, so the two can never describe different products.
    property string apRole: ""
    property string apRoleNote: ""
    // Why the AP is not up (daemon ap_fail_reason): a dead apply worker and a
    // vendor-refused tether look identical on screen otherwise.
    property string apFailReason: ""
    property string apDhcpPool: "10.42.0.1 .10-.200"
    property int apDhcpLeases: 0
    property int apMaxClients: 2
    property bool apClientsKnown: false
    property string apClientList: ""
    property bool apClientListTruncated: false
    readonly property bool aaBandMismatch: apPurpose === "aa" && carplayBand !== 2
    function apMethodText() {
        return (apMethod === "tether" ? "ConnMan tether" : "static") +
               "   \u00b7   DHCP " + apDhcpPool +
               (apActive ? "   \u00b7   " + apDhcpLeases + " lease(s)" : "")
    }
    function apRunningFor(role) {
        return observationsFresh && apActive && apRole === role
    }
    function apClientText(role) {
        if (!observationsFresh) return "Clients: checking…"
        if (!apRunningFor(role)) return "Clients: AP not active"
        if (!apClientsKnown) return "Clients: status unavailable"
        var macs = apClientList.length ? apClientList.split(",").join(", ") : "none"
        if (apClientListTruncated) macs += ", …"
        return "Clients: " + apClients + "/" + apMaxClients + " · " + macs
    }
    property string apSsid: ""
    property int apClients: 0
    property bool carplayReady: false
    // The wireless-CarPlay flag in VBTConfig.json changed and only a reboot applies
    // it: the daemon deliberately never restarts the running Bluetooth stack (that
    // destroys BluetoothHMI/controller state and exhausts the stack's CCBs).
    property bool vbtNeedsReboot: false
    property bool carplayIe: false
    property bool carplayIap2: false
    property bool carplayMdns: false
    property bool sshActive: false
    property bool sshEnabled: false
    property int sshPort: 2222
    property bool sshPortFallback: false
    property bool vendorSsh22: false
    property int secureConsole: -1
    property bool debugConsole: false
    property bool imported: false
    property string importedFrom: ""
    property string clientSsid: ""
    property string clientNetworks: ""
    property int clientNetCount: 1
    property string carplaySsid: ""
    property string carplayPsk: ""
    property bool carplayPskSet: false
    property int carplayBand: 2
    // 149, not 36: this firmware has no ch36..48 (its table is 1-13 + 149..165).
    property int carplayChannel: 149
    property string carplayBtaddr: ""
    property string carplayId: ""
    property string daemonMessage: ""
    // ---- live activity popup -------------------------------------------
    // The daemon reports what it is doing through /status (message + applying),
    // so the page can show it as an interactive "what is happening now" card
    // instead of making the user hunt for the log console.
    property bool applying: false
    property bool showActivity: false
    property bool activitySeen: false
    // The popup defaults to the INSTALLER log: after a stick run the question is
    // "where did it stop", and the daemon runtime log rarely answers it.
    // "root" is the bundle log the loader writes while it runs: that is the live
    // one, the stage logs are per package.
    property string logSource: "root"
    property var logSources: ["root", "install", "battery", "tweaks", "stages", "daemon", "wpa"]
    property bool btDiscoverable: false
    property bool btPairable: false
    property string pairMessage: ""

    property int currentTab: 0
    property var networks: []
    property bool scanning: false
    property string selectedSsid: ""
    property double statusUpdatedAt: 0
    property int homeSeqBaseline: 0

    readonly property string daemonBase: "http://127.0.0.1:8090"
    readonly property bool carplayMode: mode === "carplay"
    // The radio role is shared, the AP product is not: apRole (from the daemon)
    // is the only identity source, so a starting or failed AP is never painted
    // as a different product.

    function applyStatus(d) {
        // A parseable status file is not proof the daemon is alive: require a
        // fresh timestamp so a crashed daemon cannot leave stale controls.
        var upd = (typeof d.updated_ms === "number") ? d.updated_ms : 0
        serviceOk = upd > 0 && (Date.now() - upd) < 8000
        statusUpdatedAt = upd
        observationsFresh = d.observations_fresh === true
        mode = d.mode
        wlanOn = d.wlan_on
        driver = d.driver
        ip = d.ip
        ssid = d.ssid
        signalLevel = d.signal
        apActive = d.ap_active
        apSsid = d.ap_ssid
        if (d.ap_clients !== undefined) apClients = d.ap_clients
        if (d.ap_clients_known !== undefined) apClientsKnown = d.ap_clients_known === true
        if (d.ap_client_list !== undefined) apClientList = "" + d.ap_client_list
        if (d.ap_client_list_truncated !== undefined) apClientListTruncated = d.ap_client_list_truncated === true
        if (d.ap_max_clients !== undefined) apMaxClients = d.ap_max_clients
        carplayReady = d.carplay_ready
        if (d.vbt_needs_reboot !== undefined) vbtNeedsReboot = d.vbt_needs_reboot === true
        carplayIe = d.carplay_ie === true
        carplayIap2 = d.carplay_iap2
        carplayMdns = d.carplay_mdns
        sshActive = d.ssh_active
        sshEnabled = d.ssh_enabled
        sshPort = d.ssh_port
        sshPortFallback = d.ssh_port_fallback
        vendorSsh22 = d.vendor_ssh_22
        secureConsole = d.secure_console
        debugConsole = d.debug_console
        imported = d.imported
        importedFrom = d.imported_from
        clientSsid = d.client_ssid
        if (d.client_networks !== undefined) clientNetworks = d.client_networks
        if (d.client_net_count !== undefined) clientNetCount = d.client_net_count
        carplaySsid = d.carplay_ssid
        carplayPsk = d.carplay_psk
        carplayPskSet = d.carplay_psk_set
        carplayBand = d.carplay_band
        carplayChannel = typeof d.carplay_channel === "number" && d.carplay_channel > 0 ? d.carplay_channel : 149
        if (d.ap_method !== undefined) apMethod = "" + d.ap_method
        if (d.ap_purpose !== undefined) apPurpose = "" + d.ap_purpose
        if (d.ap_bssid !== undefined) apBssid = "" + d.ap_bssid
        if (d.ap_role !== undefined) apRole = "" + d.ap_role
        if (d.ap_role_note !== undefined) apRoleNote = "" + d.ap_role_note
        apFailReason = (d.ap_fail_reason !== undefined) ? "" + d.ap_fail_reason : ""
        if (d.ap_dhcp_pool !== undefined) apDhcpPool = "" + d.ap_dhcp_pool
        if (d.ap_dhcp_leases !== undefined) apDhcpLeases = d.ap_dhcp_leases
        carplayBtaddr = d.carplay_btaddr
        carplayId = d.carplay_id
        daemonMessage = d.message
        if (d.applying !== undefined) applying = d.applying === true
        if (d.show_keypad !== undefined) showKeypad = d.show_keypad === true
        if (d.networks !== undefined) networks = d.networks
        if (d.manual_ssid !== undefined) manualSsid = "" + d.manual_ssid
        if (d.manual_psk !== undefined) { manualPsk = "" + d.manual_psk; keypad.activeField = 2 }
        // Show the card when work starts; keep it if the user opened it.
        btDiscoverable = d.bt_discoverable === true
        btPairable = d.bt_pairable === true
        pairMessage = d.pair_message || ""
        // home.json is the fast path; /status is only a fallback for a
        // daemon that predates it.  Once home.json has been read, ignore
        // the slower status snapshot so the two cannot flap.
        if (homeFallback && serviceOk)
            acceptHome({seq: d.home_seq, epoch: d.home_epoch,
                        source: d.home_source, monitor: d.home_monitor})
        homeSource = d.home_source || homeSource
        homeMonitor = d.home_monitor === true
    }

    function refreshFromFile() {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState === XMLHttpRequest.DONE) {
                if (xhr.status === 200 || xhr.status === 0) {
                    try {
                        applyStatus(JSON.parse(xhr.responseText))
                    } catch (e) {
                        serviceOk = false
                    }
                } else {
                    serviceOk = false
                }
            }
        }
        xhr.open("GET", "file:///rw_data/wifi/status.json")
        xhr.send()
    }

    function refresh() {
        // The daemon writes status.json every 2 s; reading the file avoids
        // running its expensive build_status() on every UI poll.  HTTP is
        // the fallback while the file is missing or unreadable.
        var fx = new XMLHttpRequest()
        fx.onreadystatechange = function() {
            if (fx.readyState === XMLHttpRequest.DONE) {
                if (fx.status === 200 || fx.status === 0) {
                    try {
                        applyStatus(JSON.parse(fx.responseText))
                        if (serviceOk) return
                    } catch (e) {
                        // fall through to HTTP
                    }
                }
                var xhr = new XMLHttpRequest()
                xhr.onreadystatechange = function() {
                    if (xhr.readyState === XMLHttpRequest.DONE &&
                        xhr.status === 200) {
                        try {
                            applyStatus(JSON.parse(xhr.responseText))
                        } catch (e) {
                            serviceOk = false
                        }
                    } else if (xhr.readyState === XMLHttpRequest.DONE) {
                        serviceOk = false
                    }
                }
                xhr.open("GET", daemonBase + "/status")
                xhr.send()
            }
        }
        fx.open("GET", "file:///rw_data/wifi/status.json")
        fx.send()
    }

    function post(path, done) {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState === XMLHttpRequest.DONE) {
                // Surface the daemon's answer.  A rejected request used to look like a
                // dead button: "/ap/start?channel=36" fails on this radio ("Bad
                // Channel"), the POST still returns, and nothing on screen changed
                // (measured 2026-11-26 - "the AA buttons do nothing").
                if (xhr.status !== 200 && xhr.status !== 0) {
                    daemonMessage = path + " failed: HTTP " + xhr.status
                    pendingPost = ""
                } else {
                    try {
                        var d = JSON.parse(xhr.responseText)
                        if (d && d.ok === false) {
                            daemonMessage = path + " failed: " + (d.error || "rejected")
                            pendingPost = ""
                        } else {
                            pendingPost = path
                        }
                    } catch (e) {
                        pendingPost = path
                    }
                }
                if (done) done()
                refresh()
            }
        }
        xhr.open("POST", daemonBase + path)
        xhr.send()
    }

    function get(path, done) {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState === XMLHttpRequest.DONE) {
                if (done) done(xhr)
                refresh()
            }
        }
        xhr.open("GET", daemonBase + path)
        xhr.send()
    }

    function refreshHome() {
        // The daemon writes this tiny file immediately on a Home/Star
        // event, so the overlay can close within ~0.5 s without forcing
        // the expensive full status build at 1 Hz.
        var xhr = new XMLHttpRequest()
        var serial = openSerial
        var readSerial = ++homeReadSerial
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (serial !== openSerial || readSerial < homeAcceptedRead) return
            if (xhr.status !== 200 && xhr.status !== 0) {
                homeFallback = true
                return
            }
            try {
                var d = JSON.parse(xhr.responseText)
                homeAcceptedRead = readSerial
                acceptHome(d)
                homeFileSeen = true
                homeFallback = false
            } catch (e) { homeFallback = true }
        }
        xhr.open("GET", "file:///rw_data/wifi/home.json")
        xhr.send()
    }

    function openConsole() {
        currentTab = 6
        refreshConsole()
    }

    function setConsoleSource(source, errorsOnly) {
        consoleRequest++
        consoleBusy = false
        consoleSource = source
        consoleErrorsOnly = errorsOnly
        consoleStart = -1
        consoleEnd = -1
        consoleToken = ""
        consoleNote = ""
        consoleModel.clear()
        refreshConsole()
    }

    function refreshConsole() {
        if (!showConsole || consoleBusy || consoleView.moving || (consoleEnd >= 0 && !consoleView.atYEnd)) return
        requestConsolePage(consoleEnd < 0 ? "latest" : "after")
    }

    function loadOlderConsole() {
        if (consoleStart > 0) requestConsolePage("before")
    }

    function requestConsolePage(direction) {
        if (consoleBusy || !showConsole) return
        var url = daemonBase + "/logs?page=1&source=" + consoleSource
        if (direction === "before") url += "&before=" + consoleStart + "&token=" + consoleToken
        if (direction === "after") url += "&after=" + consoleEnd + "&token=" + consoleToken
        var serial = ++consoleRequest
        consoleBusy = true
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE || serial !== consoleRequest) return
            consoleBusy = false
            if (xhr.status === 409) {
                if (direction === "after" && consoleView.atYEnd) {
                    requestConsolePage("latest")
                } else {
                    consoleNote = "Log rotated. Tap Latest to reload."
                    consoleStart = 0
                }
                return
            }
            if (xhr.status !== 200) { consoleNote = "Log unavailable"; return }
            try {
                var d = JSON.parse(xhr.responseText)
                if (typeof d.start !== "number" || typeof d.end !== "number" || !d.token) {
                    consoleNote = "Log history requires an updated Wi-Fi daemon"
                    return
                }
                var follow = consoleView.atYEnd && !consoleView.moving
                var anchor = direction === "before" ? Math.max(0, consoleView.indexAt(1, consoleView.contentY + 1)) : 0
                var lines = (d.log || "").split("\n")
                var inserted = 0
                if (direction === "latest") consoleModel.clear()
                for (var n = 0; n < lines.length; n++) {
                    if (!lines[n] || (consoleErrorsOnly && !/error|failed|failure|timeout|fatal|denied|result=(?!ok\b)/i.test(lines[n]))) continue
                    if (direction === "before") consoleModel.insert(inserted++, { line: lines[n] })
                    else consoleModel.append({ line: lines[n] })
                }
                if (direction !== "after") consoleStart = d.start
                if (direction !== "before") consoleEnd = d.end
                consoleToken = d.token
                consoleNote = consoleStart === 0
                    ? (consoleModel.count ? "Start of retained log" : "No matching log entries")
                    : "Scroll to the top for older entries"
                if (direction === "before" && inserted && consoleModel.count > inserted) {
                    consoleView.forceLayout()
                    consoleView.positionViewAtIndex(anchor + inserted, ListView.Beginning)
                } else if (direction === "latest" || (direction === "after" && follow)) {
                    consoleView.positionViewAtEnd()
                }
            } catch (e) { consoleNote = "Could not read log page" }
        }
        xhr.open("GET", url)
        xhr.send()
    }

    function scan() {
        networks = []
        scanning = true
        get("/scan", function(xhr) {
            if (xhr.status !== 200 && xhr.status !== 202) { scanning = false; return }
            try {
                var d = JSON.parse(xhr.responseText)
                networks = d.networks || []
                scanning = d.scanning === true
            } catch (e) {
                networks = []
                scanning = false
            }
        })
    }

    function maskKey(s) {
        if (!s) return "(not imported)"
        return "\u2022\u2022\u2022\u2022\u2022\u2022\u2022\u2022"
    }

    function bandText(b) {
        if (b === 1) return "2.4 GHz"
        if (b === 2) return "5 GHz"
        return "Auto"
    }

    function modeText() {
        if (!wlanOn || mode === "off") return "Off"
        if (mode === "carplay") {
            if (apRole === "aa") return "Android Auto AP"
            if (apRole === "plain") return "Plain AP"
            return "CarPlay AP"
        }
        return "Client"
    }

    function ipText() {
        if (ip && ip.length) return ip
        return apActive ? "10.42.0.1" : "--"
    }

    function sshCommand() {
        return "ssh car@" + ipText() + " -p " + sshPort
    }

    // ---- manual join (on-screen keyboard) ------------------------
    // The head unit has no hardware keyboard, so the entry field and the
    // keypad are the same widget: tap the field, then the keys.  The key
    // is held in memory only for the POST and is never written to a file.
    property string manualSsid: ""
    property string manualPsk: ""
    property string keyTarget: "ssid"
    // Declared on the page root: the Manual join button and the overlay both
    // bind to it.  Without the property the Item stayed visible for ever,
    // and the keypad covered the page on the car (2026-11-23).
    property bool shiftOn: false
    property bool showKeypad: false
    // Keypad page: false = letters/digits (factory-style QWERTY), true =
    // the symbol page (every printable ASCII punctuation mark).
    property bool keySymbols: false

    // ---- Android Auto readiness (same radio, second consumer) ------
    property string aaVerdict: ""
    property string aaReason: ""
    property string aaApSsid: ""
    property string aaApIp: ""
    property bool aaApReady: false
    property int aaBand: 0
    property int aaChannel: 0
    property bool aaBluez: false
    property bool aaVbtd: false
    // The vendor vbtd exports the SDP/RFCOMM entry points AA needs, so
    // "no BlueZ" alone is not a blocker (docs/18 §5c).
    property bool aaVendorApi: false
    property string aaBtCheckState: "checking"

    function aaCheck() {
        get("/aa/check", function(xhr) {
            if (xhr.status !== 200) {
                aaBtCheckState = "unavailable"
                return
            }
            try {
                var d = JSON.parse(xhr.responseText)
                if (d.message) daemonMessage = d.message
                if (d.ap) {
                    aaApReady = d.ap.ready === true
                    aaApSsid = d.ap.ssid || ""
                    aaApIp = d.ap.ip || ""
                    aaBand = d.ap.band || 0
                    aaChannel = d.ap.channel || 0
                }
                if (d.bt) {
                    aaBluez = d.bt.bluez === true
                    aaVbtd = d.bt.vbtd === true
                    aaVendorApi = d.bt.sdp_api === true && d.bt.rfcomm_api === true
                    aaBtCheckState = aaVbtd ? "running" : "not-running"
                } else {
                    aaBtCheckState = "unavailable"
                }
                aaVerdict = d.verdict || ""
                aaReason = d.reason || ""
            } catch (e) { aaBtCheckState = "unavailable" }
        })
    }

    // One entry point per AP product.  The purpose is the whole contract:
      // CarPlay advertises IE/iAP2/mDNS, Android Auto is 5 GHz only with no
      // CarPlay services, and the plain AP is SSH reachability only.
      function startAp(role) {
          var url = "/ap/start?ssid=" + encodeURIComponent(carplaySsid) +
                  "&method=static&purpose=" + role
        if (role === "aa") url += "&channel=149"
        else if (role === "plain") url += "&channel=6"
        else url += "&channel=" + carplayChannel
        post(url)
    }

    // A user-selected AP/Off role may cancel a stalled client join; a second
    // station request still waits for the current apply to avoid radio contention.
    function canSelectAp() {
        return !applying || mode === "client"
    }

    function apSelected(role) {
        return mode === "carplay" && wlanOn && apRole === role
    }

    function aaBluetoothText() {
        if (aaBtCheckState === "checking") return "Bluetooth: checking"
        if (aaBtCheckState === "unavailable") return "Bluetooth: status unavailable"
        return aaVbtd ? "Bluetooth: vendor stack (vbtd) running" : "Bluetooth: no BT stack seen"
    }
    function aaBluetoothColor() {
        if (aaBtCheckState === "running") return theme.ok
        if (aaBtCheckState === "not-running") return theme.textPrimary
        return theme.warn
    }
    function aaVendorApiText() {
        if (aaBtCheckState === "checking") return "SDP/RFCOMM API: checking"
        if (aaBtCheckState === "unavailable") return "SDP/RFCOMM API: status unavailable"
        return "SDP/RFCOMM API: " + (aaVendorApi ? "present" : "absent")
               + (aaBluez ? "   \u00b7   BlueZ present" : "")
    }
    function aaVendorApiColor() {
        if (aaBtCheckState === "running" || aaBtCheckState === "not-running")
            return aaVendorApi ? theme.ok : theme.textPrimary
        return theme.warn
    }

    function keyAppend(c) {
        if (keyTarget === "psk") {
          if (manualPsk.length < 63) manualPsk += c
      } else {
          if (manualSsid.length < 32) manualSsid += c
      }
    }
    function keyBackspace() {
      if (keyTarget === "psk") manualPsk = manualPsk.substring(0, manualPsk.length - 1)
      else manualSsid = manualSsid.substring(0, manualSsid.length - 1)
    }
    function manualJoin() {
      if (manualSsid.length < 1) { root.daemonMessage = "Type the network name first" ; return }
      root.post("/client/pair?ssid=" + encodeURIComponent(manualSsid)
                + "&psk=" + encodeURIComponent(manualPsk))
      manualPsk = ""
    }



    Timer {
        interval: 500
        running: root.requested
        repeat: true
        triggeredOnStart: true
        onTriggered: root.refreshHome()
    }

    Timer {
        interval: 750
        running: root.requested && root.scanning
        repeat: true
        onTriggered: root.get("/scan?poll=1", function(xhr) {
            if (xhr.status !== 200) { root.scanning = false; return }
            try {
                var d = JSON.parse(xhr.responseText)
                root.scanning = d.scanning === true
                root.networks = d.networks || []
            } catch (e) { root.scanning = false }
        })
    }

    Timer {
        interval: 2000
        running: true
        repeat: true
        triggeredOnStart: true
        // The AA tab reads its state from /aa/check, and it must be current while the
        // tab is open - otherwise the panel shows the values of the last press.
        onTriggered: { root.refresh(); if (root.currentTab === 4) root.aaCheck() }
    }

    // ---- background ---------------------------------------------------
    Rectangle {
        anchors.fill: parent
        color: theme.pageBg
    }

    // Full-screen input shield (APP_OVERLAY_CHECKLIST.md).  A bare
    // onClicked handler is not enough: presses, releases, drags and the
    // wheel must all be owned, and the real content must sit above it.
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

    // Local close control is above both content and console. It never waits
    // for a daemon request, association, scan or log operation to finish.
    SButton {
        id: closeButton
        objectName: "wifiExit"
        z: 10
        x: content.x + content.width - width
        y: 26
        width: 170
        height: 52
        radius: 26
        fontSize: 26
        labelInset: -1
        textBold: true
        label: "\u2715  Exit"
        bg: theme.rowBg
        bgPressed: theme.rowBorder
        borderColor: theme.textMuted
        borderWidth: 2
        textColor: theme.textPrimary
        onClicked: root.close()
    }

    // Factory-style back chevron.  The stock Notifications page puts a thin "<"
    // in the top-left of its own header; our overlays are full-page, so they draw
    // their own and it does exactly what Exit does.
    Item {
        objectName: "wifiBack"
        z: 10
        // Sit in the launcher header band (the page starts at MENU_BAR_Y on screen),
        // in the same slot the stock Notifications page puts its back chevron, so it
        // reads as the header control instead of a second button below it.
        x: 132
        y: -40
        width: 52
        height: 56
        SButton {
            anchors.fill: parent
            radius: 26
            fontSize: 40
            labelInset: -1
            textBold: true
            label: "\u2039"
            bg: "transparent"
            bgPressed: theme.rowBg
            borderColor: "transparent"
            borderWidth: 0
            textColor: theme.textSecondary
            onClicked: root.close()
        }
    }
    Item {
        id: content
        z: 2
        width: Math.min(1520, Math.max(1180, root.width - 100))
        height: root.height
        property int columnGap: 40
        property int columnWidth: (width - columnGap) / 2
        x: (root.width - width) / 2

        Image {
            id: headerIcon
            x: 62
            y: 24
            width: 56
            height: 56
            smooth: true
            source: "file:///app/share/AppHomeScreen/wifi/wifi_icon_n.png"
        }

        QText {
            id: title
            x: 136
            y: 18
            text: "WiFi"
            font.pixelSize: 46
            textBold: true
            color: theme.textPrimary
        }

        QText {
            id: subtitle
            x: 138
            y: 72
            text: "Wi-Fi \u00b7 CarPlay \u00b7 AA test \u00b7 SSH"
            font.pixelSize: 22
            color: theme.textDim
        }

        // At a glance: the live radio mode and whether the daemon answers.
        // Exit keeps the right edge, so both sit left of it.
        Rectangle {
            x: content.width - 470
            y: 32
            width: 270
            height: 44
            radius: 22
            color: "transparent"
            border.width: 2
            border.color: root.apActive ? theme.ok
                         : (root.mode === "client" ? theme.stateOn : theme.panelBorder)
            QText {
                anchors.centerIn: parent
                text: root.modeText()
                font.pixelSize: theme.fontSizeTitle
                color: theme.textPrimary
            }
        }
        Rectangle {
            x: content.width - 490
            y: 48
            width: 12
            height: 12
            radius: 6
            color: root.serviceOk ? theme.ok : theme.error
        }

        // ---- tabs -----------------------------------------------------
        Row {
            id: tabRow
            x: 0
            y: 110
            spacing: 10

            // Six tabs end at 780px, leaving room for the shared action row.
            // Task order: what you do first comes first - see the state,
            // join a network, run the AP, pair, then the deeper tools.
            WifiButton {
                width: 120
                label: "Home"
                selected: root.currentTab === 0
                onClicked: root.currentTab = 0
            }
            WifiButton {
                width: 120
                label: "Client"
                selected: root.currentTab === 1
                onClicked: root.currentTab = 1
            }
            WifiButton {
                width: 100
                label: "AP"
                selected: root.currentTab === 5
                onClicked: root.currentTab = 5
            }
            WifiButton {
                width: 130
                label: "CarPlay"
                selected: root.currentTab === 2
                onClicked: root.currentTab = 2
            }
            WifiButton {
                width: 100
                label: "SSH"
                selected: root.currentTab === 3
                onClicked: root.currentTab = 3
            }
            WifiButton {
                width: 150
                label: "Diagnostics"
                selected: root.currentTab === 4
                onClicked: { root.currentTab = 4; root.aaCheck() }
            }
        }

        // One action row for the whole page: importing from USB and saving the
        // log bundle are page-level, not per-tab, and the three identical copies
        // that used to live in Status/Client/CarPlay AP were the same POST.
        Row {
            x: content.width - 380
            y: 110
            spacing: 8

            WifiButton {
                width: 104
                label: "Import USB"
                buttonEnabled: root.serviceOk
                onClicked: root.post("/import")
            }
            WifiButton {
                width: 96
                label: "Logs"
                selected: root.showConsole
                onClicked: root.openConsole()
            }

        }

        // ================= HOME ======================================
        // One answer-first screen: a hero band with the live mode, four
        // primary action tiles, then the secondary tools and a status strip.
        // Everything stays on one page - the tabs are for the detailed views.
        Item {
            id: statusTab
            x: 0
            y: 170
            width: content.width
            height: 450
            visible: root.currentTab === 0

            // ---- hero: what is the radio doing right now ----
            SCard {
                x: 0
                y: 0
                width: content.width
                height: 140
                radius: 14
                bg: theme.cardBg
                borderColor: root.apActive ? theme.okDark : theme.panelBorder
                borderWidth: root.apActive ? 2 : 1

                QText {
                    x: 28
                    y: 12
                    text: "Current mode"
                    font.pixelSize: theme.fontSizeBody
                    color: theme.textDim
                }
                QText {
                    x: 28
                    y: 34
                    text: root.modeText()
                    font.pixelSize: 52
                    textBold: true
                    color: root.wlanOn ? theme.textPrimary : theme.textMuted
                }
                SLabel {
                    x: 30
                    y: 100
                    width: parent.width - 220
                    text: "IP " + root.ipText()
                          + "   \u00b7   SSH " + (!root.serviceOk || !root.observationsFresh ? "status unknown"
                                                     : root.sshActive ? ":" + root.sshPort : "stopped")
                          + (root.apActive ? "   \u00b7   AP " + root.apSsid : "")
                    fontSize: theme.fontSizeBody
                    textColor: theme.textMuted
                    elideText: true
                }
                WifiSwitch {
                    anchors.right: parent.right
                    anchors.rightMargin: 28
                    anchors.verticalCenter: parent.verticalCenter
                    checked: root.wlanOn
                    switchEnabled: root.serviceOk
                    onToggled: root.post("/wlan?on=" + (root.wlanOn ? "0" : "1"))
                }
            }

            // ---- primary actions: one tile per radio mode ----
            Row {
                x: 0
                y: 152
                spacing: 10
                property int tw: (content.width - 30) / 4

                SCard {
                    width: parent.tw
                    height: 112
                    radius: 14
                    bg: (root.mode === "off" || !root.wlanOn) ? theme.rowBg : theme.cardBg
                    borderColor: (root.mode === "off" || !root.wlanOn) ? theme.selectionBorder : theme.panelBorder
                    borderWidth: (root.mode === "off" || !root.wlanOn) ? 2 : 1
                    QText {
                        x: 20
                        y: 16
                        text: "Off"
                        font.pixelSize: 30
                        textBold: true
                        color: theme.textPrimary
                    }
                    SLabel {
                        x: 20
                        y: 60
                        text: "radio off"
                        fontSize: theme.fontSizeSmall
                        textColor: theme.textMuted
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: root.serviceOk
                        onClicked: root.post("/mode?value=off")
                    }
                }
                SCard {
                    width: parent.tw
                    height: 112
                    radius: 14
                    bg: (root.mode === "client" && root.wlanOn) ? theme.rowBg : theme.cardBg
                    borderColor: (root.mode === "client" && root.wlanOn) ? theme.selectionBorder : theme.panelBorder
                    borderWidth: (root.mode === "client" && root.wlanOn) ? 2 : 1
                    QText {
                        x: 20
                        y: 16
                        text: root.applying && root.mode === "client" ? "Client \u2026" : "Client"
                        font.pixelSize: 30
                        textBold: true
                        color: theme.textPrimary
                    }
                    SLabel {
                        x: 20
                        y: 60
                        text: root.ssid ? root.ssid : "join a network"
                        fontSize: theme.fontSizeSmall
                        textColor: theme.textMuted
                        width: parent.width - 40
                        elideText: true
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: root.serviceOk && !root.applying
                        onClicked: root.post("/mode?value=client")
                    }
                }
                SCard {
                    width: parent.tw
                    height: 112
                    radius: 14
                    property bool tileSelected: root.apSelected("carplay")
                    bg: root.apSelected("carplay") ? theme.rowBg : theme.cardBg
                    borderColor: root.apSelected("carplay") ? theme.selectionBorder : theme.panelBorder
                    borderWidth: root.apSelected("carplay") ? 2 : 1
                    QText {
                        x: 20
                        y: 16
                        text: "CarPlay AP"
                        font.pixelSize: 30
                        textBold: true
                        color: theme.textPrimary
                    }
                    SLabel {
                        x: 20
                        y: 60
                        text: "wireless CarPlay"
                        fontSize: theme.fontSizeSmall
                        textColor: theme.textMuted
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: root.canSelectAp()
                        onClicked: root.startAp("carplay")
                    }
                }
                SCard {
                    width: parent.tw
                    height: 112
                    radius: 14
                    property bool tileSelected: root.apSelected("aa")
                    bg: root.apSelected("aa") ? theme.rowBg : theme.cardBg
                    borderColor: root.apSelected("aa") ? theme.selectionBorder : theme.panelBorder
                    borderWidth: root.apSelected("aa") ? 2 : 1
                    QText {
                        x: 20
                        y: 16
                        text: "AA AP"
                        font.pixelSize: 30
                        textBold: true
                        color: theme.textPrimary
                    }
                    SLabel {
                        x: 20
                        y: 60
                        text: "Android Auto"
                        fontSize: theme.fontSizeSmall
                        textColor: theme.textMuted
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: root.canSelectAp()
                        onClicked: root.startAp("aa")
                    }
                }
            }

            // ---- secondary tools ----
            Row {
                x: 0
                y: 276
                spacing: 10
                WifiButton {
                    width: 120
                    label: "Plain AP"
                    selected: root.apSelected("plain")
                    buttonEnabled: root.canSelectAp()
                    onClicked: root.startAp("plain")
                }
                WifiButton {
                    width: 140
                    label: root.btPairable ? "BT pair (on)" : "BT pair"
                    selected: root.btPairable
                    buttonEnabled: root.serviceOk
                    onClicked: root.post(root.btPairable ? "/bt/pair/stop" : "/bt/pair")
                }
                WifiButton {
                    width: 140
                    label: "Reconnect"
                    // Never gated: this is the recovery tap when the station is
                    // stuck in SCANNING or the daemon lost the link.
                    buttonEnabled: true
                    onClicked: root.post("/restart")
                }
                WifiButton {
                    width: 180
                    label: "Restart daemon"
                    buttonEnabled: true
                    onClicked: root.post("/daemon/restart")
                }
            }

            // ---- status strip: AP, SSH and the imported credentials ----
            SCard {
                x: 0
                y: 344
                width: content.columnWidth
                height: 90
                radius: 14
                bg: theme.cardBg
                borderColor: root.apActive ? theme.okDark : theme.panelBorder
                borderWidth: root.apActive ? 2 : 1
                QText {
                    x: 20; y: 10
                    text: "Access point"
                    font.pixelSize: theme.fontSizeStatus
                    color: theme.textDim
                }
                QText {
                    x: 20; y: 38
                    text: root.apActive
                          ? (root.apSsid + "  \u00b7  " + (root.apClientsKnown ? root.apClients + " client(s)" : "clients n/a"))
                          : "Not running"
                    font.pixelSize: theme.fontSizeTitle
                    color: root.apActive ? theme.ok : theme.textPrimary
                }
                QText {
                    x: 20; y: 66
                    text: "Key: " + (root.carplayPsk ? root.carplayPsk : "(not set)")
                    font.pixelSize: theme.fontSizeBody
                    textBold: true
                    color: theme.textMuted
                    width: parent.width - 40
                    elide: Text.ElideRight
                }
            }
            SCard {
                x: content.columnWidth + content.columnGap
                y: 344
                width: content.columnWidth
                height: 90
                radius: 14
                bg: theme.cardBg
                borderColor: root.sshActive ? theme.okDark : theme.panelBorder
                borderWidth: root.sshActive ? 2 : 1
                QText {
                    x: 20; y: 10
                    text: "SSH"
                    font.pixelSize: theme.fontSizeStatus
                    color: theme.textDim
                }
                SLabel {
                    x: 20; y: 38
                    text: root.sshActive
                          ? ("Listening on " + root.sshPort + "  \u00b7  " + root.sshCommand())
                          : "Stopped"
                    fontSize: theme.fontSizeTitle
                    textColor: root.sshActive ? theme.ok : theme.textPrimary
                    width: parent.width - 40
                    elideText: true
                }
                SLabel {
                    x: 20; y: 66
                    text: root.imported
                          ? ("Client nets (" + root.clientNetCount + "): "
                             + (root.clientNetworks || root.clientSsid || "--")
                             + "   \u00b7   CarPlay: " + (root.carplaySsid || "--")
                             + "   \u00b7   " + root.importedFrom)
                          : "No wifi.txt imported yet \u2014 put it on the USB root and press Import USB."
                    fontSize: theme.fontSizeSmall
                    textColor: root.imported ? theme.textMuted : theme.warn
                    width: parent.width - 40
                    elideText: true
                }
            }

            SLabel {
                x: 4
                y: 420
                width: content.width - 8
                text: root.daemonMessage
                fontSize: 20
                textColor: theme.textMuted
                elideText: true
            }
        }

        // ================= CLIENT ====================================
        Item {
            id: clientTab
            x: 0
            y: 170
            width: content.width
            height: 450
            visible: root.currentTab === 1

            SCard {
                x: 0
                y: 0
                width: content.columnWidth
                height: 180
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "Client network"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 58
                    text: root.clientSsid ? root.clientSsid : "(no SSID imported)"
                    font.pixelSize: 40
                    textBold: true
                    color: theme.textPrimary
                    width: content.columnWidth - 50
                    elide: Text.ElideRight
                }
                QText {
                    x: 24
                    y: 112
                    text: (root.clientNetCount > 1 && root.clientNetworks
                           ? ("Priority: " + root.clientNetworks + "   \u00b7   ")
                           : "") +
                          "Key: " + root.maskKey(root.clientSsid)
                    font.pixelSize: 22
                    color: theme.textMuted
                }
                SLabel {
                    x: 24
                    y: 142
                    text: root.ssid ? ("Connected to " + root.ssid + "  \u00b7  " +
                                     root.signalLevel + " dBm  \u00b7  " + root.ip)
                                   : "Not connected"
                    fontSize: 21
                    textColor: root.ssid ? theme.ok : theme.warn
                    width: content.columnWidth - 50
                    elide: Text.ElideRight
                }
            }

            SCard {
                x: content.columnWidth + content.columnGap
                y: 0
                width: content.columnWidth
                height: 180
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "How it works"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 58
                    width: content.columnWidth - 50
                    text: "Put wifi.txt on the USB root with ssid= and psk=, then press Import USB. "
                          + "The client uses the imported SSID/key. Type the key with the on-screen keyboard (symbols on the second page)."
                    font.pixelSize: 22
                    color: theme.textDim
                    wrapMode: Text.WordWrap
                }
            }

            Row {
                x: 0
                y: 192
                spacing: 12

                WifiButton {
                    width: 220
                    label: "Scan"
                    buttonEnabled: root.serviceOk
                    onClicked: root.scan()
                }
                // The manual SSID/key entry (shared SKeyboard) is a Client
                // action: it belongs next to the scan list it complements.
                WifiButton {
                    width: 170
                    label: root.showKeypad ? "Hide keypad" : "Manual join"
                    buttonEnabled: true
                    onClicked: {
                        root.showKeypad = !root.showKeypad
                        if (root.showKeypad)
                            keypad.activeField = root.keyTarget === "psk" ? 2 : 1
                    }
                }
                WifiButton {
                    width: 260
                    label: "Connect imported"
                    buttonEnabled: root.serviceOk && root.clientSsid !== ""
                    onClicked: root.post("/client/connect")
                }
                WifiButton {
                    width: 220
                    label: "Disconnect"
                    buttonEnabled: root.serviceOk
                    onClicked: root.post("/client/disconnect")
                }
                // Import USB is in the shared action row above.
            }

            SCard {
                x: 0
                y: 264
                width: content.width
                height: 186
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 10
                    text: "Nearby Wi-Fi networks"
                    font.pixelSize: theme.fontSizeButton
                    color: theme.textDim
                }

                ListView {
                    x: 18
                    y: 44
                    width: content.width - 36
                    height: 132
                    clip: true
                    model: root.networks
                    delegate: Rectangle {
                      width: parent.width - 24
                      height: 44
                      radius: 8
                      color: (root.manualSsid !== "" && root.manualSsid === modelData.ssid)
                             ? theme.rowBg : "transparent"
                      SLabel {
                          x: 8
                          anchors.verticalCenter: parent.verticalCenter
                          width: parent.width * 0.45 - 8
                          text: modelData.ssid
                          fontSize: 24
                          textColor: theme.textPrimary
                          elide: Text.ElideRight
                      }
                      QText {
                          x: parent.width * 0.48
                          anchors.verticalCenter: parent.verticalCenter
                          width: 100
                          text: modelData.security
                          font.pixelSize: 22
                          color: theme.textDim
                      }
                      // Band and channel come from the scan frequency: the whole
                      // point of listing networks is knowing which one is 5 GHz.
                      QText {
                          x: parent.width * 0.58
                          anchors.verticalCenter: parent.verticalCenter
                          width: 92
                          text: (modelData.band !== undefined && modelData.band !== "?")
                                ? modelData.band + " GHz" : "\u2014"
                          font.pixelSize: 22
                          color: modelData.band === "5" ? theme.stateOn : theme.textDim
                      }
                      QText {
                          x: parent.width * 0.67
                          anchors.verticalCenter: parent.verticalCenter
                          width: 86
                          text: modelData.channel ? "ch " + modelData.channel : ""
                          font.pixelSize: 22
                          color: theme.textDim
                      }
                      QText {
                          x: parent.width * 0.75
                          anchors.verticalCenter: parent.verticalCenter
                          width: parent.width * 0.24
                          text: (modelData.signal || 0) + " dBm"
                                + "  " + ((modelData.signal || -99) >= -60 ? "strong"
                                         : (modelData.signal || -99) >= -75 ? "ok" : "weak")
                          font.pixelSize: 22
                          color: (modelData.signal || -99) >= -70 ? theme.ok : theme.warn
                      }
                        // Selecting a scanned network fills the SSID field;
                      // the keypad opens on the key field for its password.
                      MouseArea {
                          anchors.fill: parent
                          onClicked: {
                              root.manualSsid = modelData.ssid ? modelData.ssid : ""
                              root.keyTarget = "psk"
                              keypad.activeField = 2
                              root.showKeypad = true
                          }
                      }
                  }
                }

                SLabel {
                    x: 24
                    y: 152
                    width: content.width - 50
                    text: root.daemonMessage !== "" ? root.daemonMessage
                          : (root.networks.length === 0 ? "Press Scan to list nearby networks." : "")
                    fontSize: 20
                    textColor: root.daemonMessage !== "" ? theme.warn : theme.textMuted
                    elide: Text.ElideRight
                }
            }
        }

          // On-screen keyboard (shared SKeyboard component): the field row
          // sits on top of the sheet; the host owns the strings and joining.
          SKeyboard {
              id: keypad
              x: 0
              y: 150
              width: content.width
              height: 470
              z: 6
              visible: root.showKeypad === true
              label1: "Network"
              label2: "Key"
              text1: root.manualSsid
              text2: root.manualPsk
              placeholder1: "SSID"
              placeholder2: qsTr("(open network if empty)")
              password2: true
              hintText: root.keyTarget === "psk"
                        ? "Typing: key (8-63 characters, or the 64 hex digits)"
                        : "Typing: network name (1-32 bytes)"
              enterEnabled: root.manualSsid !== ""
              onFieldActivated: root.keyTarget = field === 2 ? "psk" : "ssid"
              onKeyPressed: root.keyAppend(ch)
              onBackspacePressed: root.keyBackspace()
              onClearPressed: { root.manualPsk = ""; root.manualSsid = "" }
              onEnterPressed: root.manualJoin()
              onHidePressed: root.showKeypad = false
          }

          // ================= SHARED AP ================================
          Item {
            id: apTab
            x: 0
            y: 170
            width: content.width
            height: 450
            visible: root.currentTab === 5

            SCard {
                x: 0
                y: 0
                width: content.width
                height: 370
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "Shared Wi-Fi access point"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 58
                    text: root.observationsFresh && root.apActive ? root.apSsid : (root.observationsFresh ? "AP not active" : "Checking AP…")
                    font.pixelSize: 40
                    textBold: true
                    color: theme.textPrimary
                    width: parent.width - 48
                    elide: Text.ElideRight
                }
                QText {
                    x: 24
                    y: 112
                    visible: root.observationsFresh && root.apActive
                    text: "Key: " + (root.carplayPsk ? root.carplayPsk : "(not set)")
                    font.pixelSize: 22
                    color: theme.textMuted
                }
                QText {
                    x: 24
                    y: 142
                    visible: root.observationsFresh && root.apActive
                    text: "Band: " + root.bandText(root.carplayBand) +
                          "   \u00b7   Channel: " + root.carplayChannel +
                          "   \u00b7   Max clients: " + (root.apMaxClients)
                    font.pixelSize: theme.fontSizeTitle
                    color: theme.textDim
                }
                SLabel {
                    x: 24
                    y: 168
                    width: parent.width - 48
                    visible: root.observationsFresh && root.apActive
                    text: root.apBssid.length ? ("BSSID: " + root.apBssid) : "BSSID: (not read)"
                    fontSize: 18
                    elide: Text.ElideRight
                    textColor: root.apBssid.length ? theme.textMuted : theme.warn
                }
                Flickable {
                    x: 24
                    y: 222
                    width: parent.width - 48
                    height: 66
                    clip: true
                    contentHeight: clientListText.implicitHeight
                    flickableDirection: Flickable.VerticalFlick

                    QText {
                        id: clientListText
                        width: parent.width
                        text: root.apClientText(root.apRole)
                        font.pixelSize: theme.fontSizeBody
                        wrapMode: Text.Wrap
                        color: root.apClientsKnown ? theme.textDim : theme.warn
                    }
                }
                QText {
                    x: 24
                    y: 194
                    text: root.observationsFresh && root.apActive ? root.apMethodText() : ""
                    font.pixelSize: 19
                    color: theme.textMuted
                }
                // The daemon states what this AP is for (identity, band policy,
                // services).  The page only renders it, so the label can never
                // promise a different product than the one being started.
                SStatusLine {
                    x: 24
                    y: 304
                    width: parent.width - 48
                    visible: root.mode === "carplay" && root.apRoleNote.length > 0
                    text: root.modeText() + " · " + root.apRoleNote
                }
                // Only shown when the AP is not up.
                SStatusLine {
                    x: 24
                    y: 336
                    width: parent.width - 48
                    visible: root.mode === "carplay" && root.apFailReason.length > 0
                             && !root.apActive
                    text: "AP error: " + root.apFailReason
                    textColor: theme.error
                }
            }
          }

          // ================= CARPLAY ===================================
          Item {
            id: carplayTab
            x: 0
            y: 170
            width: content.width
            height: 450
            visible: root.currentTab === 2

            SCard {
                x: 0
                y: 0
                width: content.columnWidth
                height: 240
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "CarPlay access point"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 68
                    width: content.columnWidth - 50
                    text: root.apRunningFor("carplay") ? root.apSsid : "CarPlay AP not active"
                    font.pixelSize: 28
                    color: theme.textPrimary
                    elide: Text.ElideRight
                }
                WifiButton {
                    x: 24
                    y: 146
                    width: 220
                    label: "AP network details"
                    onClicked: root.currentTab = 5
                }
            }

            SCard {
                x: content.columnWidth + content.columnGap
                y: 0
                width: content.columnWidth
                height: 240
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "CarPlay transport"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 50
                    text: "iAP2: " + (root.carplayIap2 ? "running" : "stopped")
                    font.pixelSize: theme.fontSizeButton
                    color: root.carplayIap2 ? theme.ok : theme.textPrimary
                }
                QText {
                    x: 24
                    y: 82
                    text: "mDNS: " + (root.carplayMdns ? "running" : "stopped")
                    font.pixelSize: theme.fontSizeButton
                    color: root.carplayMdns ? theme.ok : theme.textPrimary
                }
                QText {
                    x: 24
                    y: 114
                    text: root.vbtNeedsReboot
                          ? "Reboot needed to apply the wireless CarPlay setting"
                          : "Ready: " + (!root.observationsFresh ? "checking" : ((root.apRunningFor("carplay") && root.carplayReady) ? "yes" : "no"))
                    font.pixelSize: theme.fontSizeButton
                    color: root.vbtNeedsReboot ? theme.warn : (root.carplayReady ? theme.ok : theme.warn)
                }
                QText {
                    x: 24
                    y: 140
                    width: content.columnWidth - 50
                    text: "Press Start CarPlay AP, then pick the car on the iPhone: "
                          + "Settings > General > CarPlay > Available Cars."
                    font.pixelSize: 19
                    color: theme.textDim
                    wrapMode: Text.WordWrap
                }
                QText {
                    x: 24
                    y: 192
                    width: content.columnWidth - 50
                    text: "iPhone already paired via Bluetooth? Just pick the car "
                          + "under Settings > General > CarPlay once the AP is running."
                    font.pixelSize: 17
                    color: theme.ok
                    wrapMode: Text.WordWrap
                }
            }

            Row {
                x: 0
                y: 252
                spacing: 10

                WifiButton {
                    width: 230
                    label: "Start CarPlay AP"
                    buttonEnabled: root.serviceOk
                    onClicked: root.post("/carplay/pair")
                }
                WifiButton {
                    width: 210
                    label: "Stop CarPlay pairing"
                    buttonEnabled: root.serviceOk && root.apSelected("carplay")
                    onClicked: root.post("/carplay/pair/stop")
                }
                WifiButton {
                    width: 220
                    label: "Restart CarPlay"
                    buttonEnabled: root.serviceOk && root.apSelected("carplay")
                    onClicked: root.post("/carplay/restart")
                }
                WifiButton {
                    width: 170
                    label: "Stop CarPlay AP"
                    buttonEnabled: root.serviceOk && root.apSelected("carplay")
                    onClicked: root.post("/carplay/stop")
                }
                // Import USB is in the shared action row above.
            }

            SLabel {
                x: 0
                y: 308
                width: content.width
                text: (root.pairMessage !== "" && root.daemonMessage !== "")
                      ? (root.pairMessage + "   \u00b7   " + root.daemonMessage)
                      : (root.pairMessage !== "" ? root.pairMessage : root.daemonMessage)
                fontSize: 18
                textColor: (root.pairMessage !== "" || root.daemonMessage !== "") ? theme.warn : theme.textMuted
                elide: Text.ElideRight
            }

            SCard {
                x: 0
                y: 326
                width: content.width
                height: 124
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 8
                    text: "Identity sent in the CarPlay information element"
                    font.pixelSize: theme.fontSizeButton
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 40
                    text: "Manufacturer: Hyundai   \u00b7   Model: Ioniq 5   \u00b7   Name: Ioniq 5"
                    font.pixelSize: theme.fontSizeTitle
                    color: theme.textPrimary
                }
                QText {
                    x: 24
                    y: 68
                    text: "Bluetooth: " + (root.carplayBtaddr ? root.carplayBtaddr : "(not detected)")
                    font.pixelSize: theme.fontSizeTitle
                    color: theme.textPrimary
                }
                QText {
                    x: 24
                    y: 96
                    text: "Device ID: " + (root.carplayId ? root.carplayId : "(not detected)")
                    font.pixelSize: theme.fontSizeTitle
                    color: theme.textPrimary
                }
            }
        }

        // ================= SSH =======================================
        Item {
            id: sshTab
            x: 0
            y: 170
            width: content.width
            height: 450
            visible: root.currentTab === 3

            SCard {
                x: 0
                y: 0
                width: content.columnWidth
                height: 180
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "SSH server"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 56
                    text: root.sshActive ? "Running" : "Stopped"
                    font.pixelSize: 46
                    textBold: true
                    color: root.sshActive ? theme.ok : theme.textPrimary
                }
                QText {
                    x: 24
                    y: 116
                    text: "Port " + root.sshPort + "  \u00b7  user car"
                    font.pixelSize: 22
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 146
                    text: root.sshCommand()
                    font.pixelSize: theme.fontSizeTitle
                    color: theme.textMuted
                }

                WifiSwitch {
                    anchors.right: parent.right
                    anchors.rightMargin: 24
                    anchors.verticalCenter: parent.verticalCenter
                    checked: root.sshEnabled
                    switchEnabled: root.serviceOk
                    onToggled: root.post("/ssh?enabled=" + (root.sshEnabled ? "0" : "1") + "&port=" + root.sshPort)
                }
            }

            SCard {
                x: content.columnWidth + content.columnGap
                y: 0
                width: content.columnWidth
                height: 180
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "Credentials"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 58
                    text: "User: car"
                    font.pixelSize: theme.fontSizeButton
                    color: theme.textPrimary
                }
                QText {
                    x: 24
                    y: 92
                    text: "Password: electric"
                    font.pixelSize: theme.fontSizeButton
                    color: theme.textPrimary
                }
                QText {
                    x: 24
                    y: 132
                    width: content.columnWidth - 50
                    text: "Password auth is enabled at your request. Change it after install. "
                          + "You can also import authorized_keys from the USB root."
                    font.pixelSize: 20
                    color: theme.warn
                    wrapMode: Text.WordWrap
                }
            }

            Row {
                x: 0
                y: 192
                spacing: 12

                WifiButton {
                    width: 260
                    label: "Import SSH keys"
                    buttonEnabled: root.serviceOk
                    onClicked: root.post("/ssh/import")
                }
                WifiButton {
                    width: 220
                    label: "Restart SSH"
                    buttonEnabled: root.serviceOk
                    onClicked: root.post("/ssh?enabled=1&port=" + root.sshPort)
                }
                WifiButton {
                    width: 220
                    label: "Stop SSH"
                    buttonEnabled: root.serviceOk
                    onClicked: root.post("/ssh?enabled=0&port=" + root.sshPort)
                }
            }

            SCard {
                x: 0
                y: 264
                width: content.width
                height: 186
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 10
                    text: "Notes"
                    font.pixelSize: theme.fontSizeButton
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 44
                    width: content.width - 60
                    text: "SSH is only reachable over the head unit's WLAN. In CarPlay AP mode "
                          + "the address is normally 10.42.0.1. In client mode use the IP shown "
                          + "on the Status tab. The app adds a firewall rule for wlan0 and the "
                          + "selected port. Dropbear is static and does not depend on the "
                          + "head unit's glibc."
                    font.pixelSize: 20
                    color: theme.textDim
                    wrapMode: Text.WordWrap
                }
                QText {
                    x: 24
                    y: 108
                    width: content.width - 60
                    visible: root.sshPortFallback || root.vendorSsh22
                    text: root.vendorSsh22
                          ? ("Port 22 is already in use (vendor/debug SSH). The app uses port " + root.sshPort + ".")
                          : ("The configured SSH port was busy. The app uses port " + root.sshPort + ".")
                    font.pixelSize: theme.fontSizeBody
                    color: theme.warn
                    wrapMode: Text.WordWrap
                }
                QText {
                    x: 24
                    y: 146
                    text: "Secure console: " + (root.debugConsole ? "debug (serial/root)" :
                          (root.secureConsole === 1 ? "secure" : "unknown"))
                    font.pixelSize: theme.fontSizeBody
                    color: root.debugConsole ? theme.ok : theme.textMuted
                }
                QText {
                    x: 24
                    y: 164
                    text: "Authorized keys: " + (root.sshActive ? "loaded from /rw_data/wifi/ssh/authorized_keys" : "not loaded")
                    font.pixelSize: theme.fontSizeBody
                    color: theme.textMuted
                }
            }
        }
    }

    // ---- live log console (wide layouts) ---------------------------
    Rectangle {
          id: consolePanel
          visible: root.showConsole
          y: 170
          width: content.width
          height: Math.min(450, content.height - y - 10)
          radius: 14
          color: theme.cardBg
          border.color: theme.panelBorder

          QText {
              x: 16
              y: 12
              text: "Daemon logs"
              font.pixelSize: theme.fontSizeButton
              color: theme.textPrimary
          }
          SButton {
              x: consolePanel.width - 130
              y: 8
              width: 110
              height: 40
              radius: 10
              fontSize: theme.fontSizeBody
              label: "Close"
              labelInset: -1
              bg: theme.rowBg
              bgPressed: theme.panelBg
              borderColor: theme.panelBorder
              textColor: theme.textPrimary
              beepOnClick: true
              onClicked: root.currentTab = 0
          }
          Row {
              x: 16
              y: 52
              spacing: 8
              WifiButton {
                  width: 120
                  label: "Wi-Fi"
                  selected: root.consoleSource === "daemon"
                  onClicked: root.setConsoleSource("daemon", root.consoleErrorsOnly)
              }
              WifiButton {
                  width: 150
                  label: "Supplicant"
                  selected: root.consoleSource === "wpa"
                  onClicked: root.setConsoleSource("wpa", root.consoleErrorsOnly)
              }
              WifiButton {
                  width: 100
                  label: "SSH"
                  selected: root.consoleSource === "ssh"
                  onClicked: root.setConsoleSource("ssh", root.consoleErrorsOnly)
              }
              WifiButton {
                  width: 100
                  label: "WPP"
                  selected: root.consoleSource === "wpp"
                  onClicked: root.setConsoleSource("wpp", root.consoleErrorsOnly)
              }
              WifiButton {
                  width: 120
                  label: "TCP relay"
                  selected: root.consoleSource === "relay"
                  onClicked: root.setConsoleSource("relay", root.consoleErrorsOnly)
              }
              WifiButton {
                  width: 140
                  label: "Errors only"
                  selected: root.consoleErrorsOnly
                  onClicked: root.setConsoleSource(root.consoleSource, !root.consoleErrorsOnly)
              }
              WifiButton {
                  width: 100
                  label: "Older"
                  buttonEnabled: root.consoleStart > 0 && !root.consoleBusy
                  onClicked: root.loadOlderConsole()
              }
              WifiButton {
                  width: 100
                  label: "Latest"
                  buttonEnabled: !root.consoleBusy
                  onClicked: root.requestConsolePage("latest")
              }
              WifiButton {
                  width: 130
                  label: "Save logs"
                  buttonEnabled: root.serviceOk
                  onClicked: root.post("/logs/dump")
              }
          }
          QText {
              x: 16
              y: 105
              text: root.consoleBusy ? "Reading log…" : root.consoleNote
              font.pixelSize: theme.fontSizeStatus
              color: theme.textDim
          }
          ListView {
              id: consoleView
              anchors.fill: parent
              anchors.topMargin: 134
              anchors.bottomMargin: 12
              anchors.leftMargin: 16
              anchors.rightMargin: 16
              clip: true
              model: consoleModel
              delegate: Item {
                  width: consoleView.width
                  height: logLine.implicitHeight + 6
                  Text {
                      id: logLine
                      width: parent.width
                      text: line
                      textFormat: Text.PlainText
                      font.pixelSize: theme.fontSizeBody
                      color: theme.textSecondary
                      wrapMode: Text.WrapAnywhere
                  }
              }
              onMovementEnded: if (atYBeginning) root.loadOlderConsole()
          }
      }

          // ================= ANDROID AUTO ==============================
        // Same radio, second consumer: wireless AA needs the 5 GHz AP + DHCP we
        // already own, plus a Bluetooth RFCOMM bootstrap this unit cannot do (no
        // BlueZ, only the vendor vbtd).  The tab starts the neutral AP and shows
        // the measured verdict, so both can be tested from one screen.
        Item {
            id: aaTab
            x: 0
            y: 170
            width: content.width
            height: 450
            visible: root.currentTab === 4

            // Same visual language as the CarPlay tab: two cards, the access-point
            // facts on the left, the transport state on the right, then the action
            // row, the daemon message and a full-width verdict card.
            SCard {
                x: 0
                y: 0
                width: content.columnWidth
                height: 240
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "Android Auto test AP"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 58
                    text: root.apRunningFor("aa") ? root.apSsid : "AA test AP not active"
                    font.pixelSize: 40
                    textBold: true
                    color: theme.textPrimary
                    width: content.columnWidth - 50
                    elide: Text.ElideRight
                }
                QText {
                    x: 24
                    y: 118
                    visible: root.aaBandMismatch
                    text: "AA test AP requires 5 GHz"
                    font.pixelSize: 22
                    color: theme.warn
                }
                WifiButton {
                    x: 24
                    y: 160
                    width: 220
                    label: "AP network details"
                    onClicked: root.currentTab = 5
                }
            }

              SCard {
                x: content.columnWidth + content.columnGap
                y: 0
                width: content.columnWidth
                height: 240
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 16
                    text: "Android Auto transport"
                    font.pixelSize: 28
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 50
                    text: root.aaBluetoothText()

                    font.pixelSize: theme.fontSizeButton
                    color: root.aaBluetoothColor()
                }
                QText {
                    x: 24
                    y: 82
                    // BlueZ is absent on this unit by design; the vendor stack is the
                    // API AA needs, so this line reports what is actually usable.
                    text: root.aaVendorApiText()

                    font.pixelSize: theme.fontSizeButton
                    color: root.aaVendorApiColor()
                }
                QText {
                    x: 24
                    y: 114
                    text: "Test prerequisites: " + (!root.observationsFresh ? "checking"
                                      : ((root.apRunningFor("aa") && root.aaApReady) ? "yes" : "no"))
                    font.pixelSize: theme.fontSizeButton
                    color: root.aaApReady ? theme.ok : theme.warn
                }
                QText {
                    x: 24
                    y: 148
                    width: content.columnWidth - 50
                    text: "Ready means AP + vendor SPP/RFCOMM APIs only; it does not "
                          + "confirm that a phone session is connected."
                    font.pixelSize: 19
                    color: theme.textDim
                    wrapMode: Text.WordWrap
                }
                QText {
                    x: 24
                    y: 196
                    width: content.columnWidth - 50
                    text: "Use Phone Projection to choose Android Auto. Start AA AP below "
                          + "only controls the 5 GHz access point."
                    font.pixelSize: 17
                    color: theme.ok
                    wrapMode: Text.WordWrap
                }
            }

            Row {
                x: 0
                y: 252
                spacing: 10

                  WifiButton {
                      width: 230
                      label: "Phone Projection"
                      buttonEnabled: root.serviceOk
                        // Send the same item event as the stock Phone Projection tile.
                        // This item_ID is 502 in the HU SetupDB (item_pos 3).
                        onClicked: QML_Handler.qmlSendEvtKey(
                          HMIEVENTS.EVT_MAIN_LIST_ITEMCLICKED, 502)
                  }
                WifiButton {
                    width: 170
                    label: root.applying && root.mode === "client" ? "Switch to AA AP" : "Start AA AP"
                    selected: root.apSelected("aa")
                    buttonEnabled: root.canSelectAp()
                    // Same daemon action as the Status tab; explicit AA mode can
                    // supersede a boot-time client join.
                    onClicked: { root.startAp("aa"); root.aaCheck() }
                  }
                  WifiButton {
                    width: 170
                    label: "Stop AA AP"
                    buttonEnabled: root.serviceOk && root.apSelected("aa")
                    // /ap/stop, not /carplay/stop: the latter switches the radio OFF
                    // (mode=off + wlan_on=0) and left the unit unreachable after an AA
                    // test (measured 2026-11-26: mode=carplay, wlan_on=0, no address,
                    // and the whole box looked dead).  Stopping the AP means "be a
                    // station again".
                    onClicked: { root.post("/ap/stop"); root.aaCheck() }
                }
                WifiButton {
                    width: 150
                    label: "Re-check"
                    buttonEnabled: true
                    onClicked: root.aaCheck()
                }
                WifiButton {
                    width: 250
                    label: "Projection diagnostics"
                    buttonEnabled: root.serviceOk
                    onClicked: root.showProjection = true
                }
            }

            SLabel {
                x: 0
                y: 308
                width: content.width
                text: root.pendingPost !== ""
                      ? "sent: " + root.pendingPost + " (waiting for the daemon)"
                      : (root.daemonMessage !== "" ? root.daemonMessage : "no daemon message")
                fontSize: 18
                textColor: root.daemonMessage !== "" ? theme.warn : theme.textMuted
                elide: Text.ElideRight
            }

            SCard {
                x: 0
                y: 326
                width: content.width
                height: 124
                radius: 14
                bg: theme.cardBg
                borderColor: theme.panelBorder
                borderWidth: 1

                QText {
                    x: 24
                    y: 8
                    text: "Wireless Android Auto verdict"
                    font.pixelSize: theme.fontSizeButton
                    color: theme.textDim
                }
                QText {
                    x: 24
                    y: 40
                    width: 700
                    text: root.aaVerdict !== "" ? root.aaVerdict : "press Re-check"
                    font.pixelSize: theme.fontSizeButton
                    textBold: true
                    color: root.aaVerdict === "aa-wireless-possible" ? theme.ok
                           : root.aaVerdict === "" ? theme.textMuted : theme.warn
                    elide: Text.ElideRight
                }
                SLabel {
                    x: 24
                    y: 70
                    width: content.width - 60
                    text: root.aaReason
                    fontSize: 20
                    textColor: root.aaVerdict === "aa-wireless-possible" ? theme.ok : theme.textDim
                    elide: Text.ElideRight
                    visible: root.aaReason !== ""
                  }
                  QText {
                    x: 24
                    y: 100
                    width: content.width - 60
                    text: "AP is Wi-Fi only; full AA still needs an RFCOMM bootstrap (see docs/18)."
                      font.pixelSize: 19
                    color: theme.textMuted
                    wrapMode: Text.WordWrap
                }
            }
        }


    // SCOURGE Projection diagnostics page (capture card lives there), hosted
    // as an overlay from the AA tab - the launcher tile was removed, so this
    // is its entry point now.
    Loader {
        id: projectionLoader
        anchors.fill: parent
        z: 50
        active: root.showProjection
        source: "ProjectionPage.qml"
        onLoaded: {
            if (!item) return
            // Managed hosting: close() must emit goHome so this Loader
            // unloads the page (showProjection=false) and it can reopen.
            if (typeof item.launcherManaged !== "undefined") item.launcherManaged = true
            if (typeof item.open === "function") item.open()
        }
    }
    Connections {
        target: projectionLoader.item
        ignoreUnknownSignals: true
        onGoHome: root.showProjection = false
    }

    ListModel { id: consoleModel }

    Timer {
        // Poll only while the log tab is visible.
        interval: 2000
        running: root.visible && root.showConsole
        repeat: true
        triggeredOnStart: true
        onTriggered: root.refreshConsole()
    }
}
