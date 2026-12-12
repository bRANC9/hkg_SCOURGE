// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SCOURGE_STORE_260128
import QtQuick 2.3
import "../component"
import "../component/common"
import HMIEVENTS 1.0

// App Store page: the release index the store daemon caches lists prebuilt
// SCOURGE packages (zip + SHA-256 per release).  Rows carry Install /
// Details / Uninstall actions; Details opens a panel with every release,
// its date and change notes, and per-version install buttons.  Searching
// uses the shared SKeyboard component in single-field mode.  The backend
// contract is documented in packages/launcher/STORE.md.
Item {
    id: root
    STheme { id: theme }
    width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
    height: DEVICE_HEIGHT - ConstantModel.MENU_BAR_Y

    signal goHome()

    property bool requested: false
    // Set by the SCOURGE launcher Loader when it hosts this page.
    property bool launcherManaged: false
    property bool atOtherApp: typeof AppHomeModel !== "undefined"
                               ? AppHomeModel.isAtOtherApp : false
    visible: requested && (launcherManaged || !atOtherApp)
    focus: visible
    enabled: !(typeof AppHomeModel !== "undefined"
               && AppHomeModel.sysPopupShowing)

    property double openedAt: 0
    property bool busy: false
    property string statusText: ""
    property string indexState: "none"
    property bool refreshAsked: false
    property string searchText: ""
    property bool searchKb: false
    property string detailId: ""
    property var detailPkg: null
    property string armedId: ""
    property string openPage: ""

    ListModel { id: pkgModel }

    function open() {
        requested = true
        openedAt = Date.now()
        refreshAsked = false
        refresh()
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

    Connections {
        target: typeof AppHomeModel !== "undefined" ? AppHomeModel : null
        onButtonBackClicked: root.autoClose()
        onIsAtOtherAppChanged: if (AppHomeModel.isAtOtherApp && !root.launcherManaged) root.autoClose()
        onCurrentScreenChanged: if (!root.launcherManaged) root.autoClose()
        onCurrentHomeAdvancedPageIdxChanged: if (!root.launcherManaged) root.autoClose()
    }

    function request(method, path, body, done) {
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            var doc = null
            if (xhr.status === 200 && xhr.responseText) {
                try { doc = JSON.parse(xhr.responseText) } catch (e) { doc = null }
            }
            if (done) done(doc, xhr.status)
        }
        xhr.open(method, "http://127.0.0.1:8097" + path)
        if (body !== null && body !== undefined) {
            xhr.setRequestHeader("Content-Type", "application/json")
            xhr.send(body)
        } else {
            xhr.send()
        }
    }

    function fmtSize(n) {
        if (!n || n <= 0) return ""
        if (n < 1024) return n + " B"
        if (n < 1024 * 1024) return Math.round(n / 1024) + " KB"
        return (Math.round(n / 104857.6) / 10) + " MB"
    }

    // Harness seam (same shape as BatteryPage.applyStatus): the render tool
    // pushes a canned store document; on the car nothing calls this.
    function applyStatus(doc) {
        if (doc) applyDoc(doc)
    }

    function applyDoc(doc) {
        if (!doc) return
        indexState = doc.index_state ? doc.index_state : "none"
        if (doc.detail_id) detailId = doc.detail_id
        var st = doc.status
        busy = !!(st && st.state && st.state !== "idle" && st.state !== "done" && st.state !== "error")
        statusText = st && st.message ? st.message : ""
        var list = doc.packages ? doc.packages : []
        detailPkg = null
        for (var k = 0; k < list.length; k++)
            if (list[k].id === detailId) detailPkg = list[k]
        var q = searchText.toLowerCase()
        pkgModel.clear()
        for (var i = 0; i < list.length; i++) {
            var p = list[i]
            if (q !== "") {
                var hay = ((p.title || "") + " " + (p.detail || "") + " " + (p.id || "")).toLowerCase()
                if (hay.indexOf(q) < 0) continue
            }
            var rowState = p.installed ? "installed" : (p.update ? "update" : "available")
            if (busy && st && st.package === p.id) rowState = "busy"
            pkgModel.append({
                "pkgId": p.id ? p.id : "",
                "title": p.title ? p.title : (p.id ? p.id : ""),
                "detail": p.detail ? p.detail : "",
                "page": p.page ? p.page : "",
                "version": p.version ? p.version : "",
                "sizeText": fmtSize(p.size),
                "rowState": rowState,
                "installedVersion": p.installed_version ? p.installed_version : "",
                "local": p.local === true,
                "icon": p.icon ? p.icon : "",
                "latestNotes": (p.releases && p.releases.length) ? (p.releases[0].notes || "") : "",
                "releases": p.releases ? p.releases : []
            })
        }
        if (indexState === "none" && !refreshAsked && requested) {
            refreshAsked = true
            request("POST", "/store/refresh", "{}", function() { refresh() })
        }
    }

    function refresh() {
        request("GET", "/store/list", null, function(d, status) {
            if (!requested) return
            if (d) applyDoc(d)
            else statusText = qsTr("Store daemon unreachable · HTTP ") + status
        })
    }

    function install(id, version) {
        if (busy || !id) return
        statusText = qsTr("Starting install…")
        var body = { "id": id }
        if (version) body.version = version
        request("POST", "/store/install", JSON.stringify(body), function(d, status) {
            if (!requested) return
            if (!d || !d.ok) statusText = qsTr("Install request failed · HTTP ") + status
            refresh()
        })
    }

    function uninstall(id) {
        if (busy || !id) return
        statusText = qsTr("Starting uninstall…")
        request("POST", "/store/uninstall", JSON.stringify({ "id": id }), function(d, status) {
            if (!requested) return
            if (!d || !d.ok) statusText = qsTr("Uninstall request failed · HTTP ") + status
            refresh()
        })
    }

    function refreshIndex() {
        if (busy) return
        statusText = qsTr("Refreshing index…")
        request("POST", "/store/refresh", "{}", function(d, status) {
            if (!requested) return
            if (!d || !d.ok) statusText = qsTr("Refresh failed · HTTP ") + status
            refresh()
        })
    }

    function openApp(page) {
        if (!page) return
        detailId = ""
        openPage = page
    }

    onSearchTextChanged: refresh()
    Timer { interval: 2500; repeat: true; running: root.visible; onTriggered: root.refresh() }
    Timer { id: armTimer; interval: 4000; repeat: false; onTriggered: root.armedId = "" }

    SButton {
        x: 24
        y: 20
        width: 72
        height: 72
        radius: 36
        label: "‹"
        fontSize: 48
        labelInset: -1
        bg: "transparent"
        bgPressed: "#3A3A3A"
        borderColor: "transparent"
        beepOnClick: true
        onClicked: root.close()
    }

    SLabel {
        x: 132
        y: 30
        text: qsTr("App Store")
        fontSize: 39
        textColor: theme.oemText
    }
    SLabel {
        x: 132
        y: 88
        width: root.width - 560
        text: root.indexState === "cached"
              ? qsTr("Packages from the SCOURGE release index")
              : qsTr("No index cached yet — tap Refresh")
        fontSize: theme.fontSizeBody
        textColor: theme.textMuted
        elideText: true
    }
    SButton {
        x: root.width - 300
        y: 24
        width: 220
        height: 62
        radius: 12
        label: qsTr("Refresh")
        fontSize: theme.fontSizeTitle
        bg: theme.panelBg
        bgPressed: theme.rowBg
        borderColor: theme.panelBorder
        textColor: theme.textPrimary
        beepOnClick: true
        enabled: !root.busy
        onClicked: root.refreshIndex()
    }

    // Search field: tap opens the shared keyboard (single-field mode).
    Rectangle {
        x: 132
        y: 118
        width: root.width - 264 - (root.searchText !== "" ? 190 : 0)
        height: 56
        radius: 10
        color: root.searchKb ? theme.rowBg : theme.panelBg
        border.color: root.searchKb ? theme.stateOn : theme.panelBorder
        border.width: 2
        MouseArea {
            anchors.fill: parent
            onClicked: root.searchKb = true
        }
        SLabel {
            x: 14
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - 28
            text: root.searchText !== "" ? root.searchText : qsTr("Search packages…")
            fontSize: theme.fontSizeButton
            textColor: root.searchText !== "" ? theme.textPrimary : theme.textMuted
            elideText: true
        }
    }
    SButton {
        visible: root.searchText !== ""
        x: root.width - 264 - 170
        y: 118
        width: 170
        height: 56
        radius: 10
        label: qsTr("Clear")
        fontSize: theme.fontSizeTitle
        labelInset: -1
        bg: theme.rowBg
        bgPressed: theme.panelBg
        borderColor: theme.panelBorder
        textColor: theme.textPrimary
        beepOnClick: true
        onClicked: root.searchText = ""
    }

    ListView {
        id: list
        x: 132
        y: 190
        width: root.width - 264
        height: root.height - 270
        clip: true
        spacing: 12
        model: pkgModel
        delegate: Rectangle {
            width: list.width
            height: 100
            radius: 12
            color: theme.oemSurfaceAlt
            border.width: 1
            border.color: theme.oemBorder

            Image {
                x: 24
                anchors.verticalCenter: parent.verticalCenter
                width: 64; height: 64
                source: model.icon
                visible: model.icon !== "" && status === Image.Ready
                smooth: true
                fillMode: Image.PreserveAspectFit
            }
            Rectangle {
                x: 24
                anchors.verticalCenter: parent.verticalCenter
                width: 64; height: 64; radius: 14
                visible: !(model.icon !== "")
                color: theme.panelBg
                border.color: theme.oemBorder
                SLabel {
                    anchors.centerIn: parent
                    text: model.title ? model.title.charAt(0) : "?"
                    fontSize: 30
                    textColor: theme.oemText
                }
            }
            SLabel {
                x: 104
                y: 12
                width: parent.width - 716
                text: model.title
                fontSize: theme.fontSizeLarge
                textColor: theme.oemText
                elideText: true
            }
            SLabel {
                x: 104
                y: 48
                width: parent.width - 716
                text: (model.detail ? model.detail + "  ·  " : "")
                      + (model.version ? "v" + model.version + "  ·  " : "")
                      + model.sizeText
                      + (model.installedVersion ? "  ·  installed v" + model.installedVersion : "")
                      + (model.local ? "  ·  USB" : "")
                fontSize: theme.fontSizeSmall
                textColor: theme.textMuted
                elideText: true
            }
            SLabel {
                x: 104
                y: 72
                width: parent.width - 716
                text: model.latestNotes !== "" ? ("\u2022 " + model.latestNotes) : ""
                fontSize: theme.fontSizeSmall
                textColor: theme.textDim
                elideText: true
            }
            Row {
                anchors.right: parent.right
                anchors.rightMargin: 24
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10
                SLabel {
                    visible: model.rowState === "installed"
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Installed")
                    fontSize: theme.fontSizeTitle
                    textColor: theme.ok
                }
                SLabel {
                    visible: model.rowState === "busy"
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Working…")
                    fontSize: theme.fontSizeTitle
                    textColor: theme.warn
                }
                SButton {
                    visible: model.installedVersion !== ""
                    width: 160
                    height: 54
                    radius: 10
                    label: root.armedId === model.pkgId ? qsTr("Sure?") : qsTr("Uninstall")
                    fontSize: theme.fontSizeTitle
                    labelInset: -1
                    bg: root.armedId === model.pkgId ? theme.error : theme.rowBg
                    bgPressed: theme.panelBg
                    borderColor: theme.panelBorder
                    textColor: theme.textPrimary
                    beepOnClick: true
                    enabled: !root.busy
                    onClicked: {
                        if (root.armedId === model.pkgId) {
                            root.armedId = ""
                            root.uninstall(model.pkgId)
                        } else {
                            root.armedId = model.pkgId
                            armTimer.restart()
                        }
                    }
                }
                SButton {
                    width: 150
                    height: 54
                    radius: 10
                    label: qsTr("Details")
                    fontSize: theme.fontSizeTitle
                    labelInset: -1
                    bg: theme.panelBg
                    bgPressed: theme.rowBg
                    borderColor: theme.panelBorder
                    textColor: theme.textPrimary
                    beepOnClick: true
                    onClicked: root.detailId = model.pkgId
                }
                SButton {
                    visible: model.rowState === "available" || model.rowState === "update"
                    width: 170
                    height: 54
                    radius: 10
                    label: model.rowState === "update" ? qsTr("Update") : qsTr("Install")
                    fontSize: theme.fontSizeTitle
                    labelInset: -1
                    bg: theme.stateOn
                    bgPressed: theme.okDark
                    borderColor: "transparent"
                    textColor: theme.stateOnText
                    beepOnClick: true
                    enabled: !root.busy
                    onClicked: root.install(model.pkgId, "")
                }
            }
        }
    }

    SLabel {
        visible: pkgModel.count === 0
        anchors.centerIn: list
        text: root.searchText !== "" ? qsTr("No packages match the search")
                                    : qsTr("No packages in the index yet")
        fontSize: theme.fontSizeButton
        textColor: theme.textMuted
    }
    SLabel {
        x: 132
        y: root.height - 52
        width: root.width - 264
        text: root.statusText
        fontSize: theme.fontSizeBody
        textColor: theme.textSecondary
        elideText: true
    }

    // Details dropdown: every release with its changes, per-version install.
    Item {
        anchors.fill: parent
        z: 60
        visible: root.detailPkg !== null
        Rectangle {
            anchors.fill: parent
            color: "#66000000"
            MouseArea {
                anchors.fill: parent
                onClicked: root.detailId = ""
            }
        }
        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width - 96, 1160)
            height: Math.min(parent.height - 120, 560)
            radius: 16
            color: theme.pageBg
            border.color: theme.panelBorder
            border.width: 1

            SLabel {
                x: 32; y: 24
                width: parent.width - 220
                text: root.detailPkg ? root.detailPkg.title : ""
                fontSize: 32
                textColor: theme.textPrimary
                elideText: true
            }
            SLabel {
                x: 32; y: 70
                width: parent.width - 220
                text: root.detailPkg
                      ? ((root.detailPkg.detail || "")
                         + (root.detailPkg.installed_version
                            ? "  ·  installed v" + root.detailPkg.installed_version
                            : "  ·  not installed yet"))
                      : ""
                fontSize: theme.fontSizeBody
                textColor: theme.textMuted
                elideText: true
            }
            SButton {
                x: parent.width - 140; y: 24
                width: 108; height: 52
                radius: 10
                label: qsTr("Close")
                fontSize: theme.fontSizeBody
                labelInset: -1
                bg: theme.panelBg
                bgPressed: theme.rowBg
                borderColor: theme.panelBorder
                textColor: theme.textPrimary
                beepOnClick: true
                onClicked: root.detailId = ""
            }
            ListView {
                x: 32; y: 112
                width: parent.width - 64
                height: parent.height - 210
                clip: true
                spacing: 8
                model: root.detailPkg ? root.detailPkg.releases : []
                delegate: Rectangle {
                    width: parent.width
                    height: 84
                    radius: 10
                    color: theme.cardBg
                    border.width: 1
                    border.color: theme.cardBorder
                    SLabel {
                        x: 20; y: 12
                        width: parent.width - 260
                        text: "v" + modelData.version + (modelData.date ? "  ·  " + modelData.date : "")
                              + "  ·  " + root.fmtSize(modelData.size)
                        fontSize: theme.fontSizeTitle
                        textColor: theme.textPrimary
                        elideText: true
                    }
                    QText {
                        x: 20; y: 44
                        width: parent.width - 260
                        height: 34
                        text: modelData.notes ? modelData.notes : ""
                        font.pixelSize: theme.fontSizeSmall
                        color: theme.textMuted
                        wrapMode: Text.WordWrap
                        elide: Text.ElideRight
                    }
                    SLabel {
                        visible: modelData.installed
                        anchors.right: parent.right
                        anchors.rightMargin: 32
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Installed")
                        fontSize: theme.fontSizeBody
                        textColor: theme.ok
                    }
                    SButton {
                        visible: !modelData.installed
                        anchors.right: parent.right
                        anchors.rightMargin: 20
                        anchors.verticalCenter: parent.verticalCenter
                        width: 170; height: 52
                        radius: 10
                        label: (root.detailPkg && root.detailPkg.installed_version)
                               ? qsTr("Update") : qsTr("Install")
                        fontSize: theme.fontSizeBody
                        labelInset: -1
                        bg: theme.stateOn
                        bgPressed: theme.okDark
                        borderColor: "transparent"
                        textColor: theme.stateOnText
                        beepOnClick: true
                        enabled: !root.busy
                        onClicked: root.install(root.detailPkg.id, modelData.version)
                    }
                }
            }
            SButton {
                visible: root.detailPkg && root.detailPkg.page && root.detailPkg.installed
                x: 32
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 24
                width: 220; height: 58
                radius: 12
                label: qsTr("Open app")
                fontSize: theme.fontSizeTitle
                labelInset: -1
                bg: theme.stateOn
                bgPressed: theme.okDark
                borderColor: "transparent"
                textColor: theme.stateOnText
                beepOnClick: true
                onClicked: root.openApp(root.detailPkg.page)
            }
            SLabel {
                x: 276
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 36
                width: parent.width - 308
                text: qsTr("Older releases stay installable (downgrade).")
                fontSize: theme.fontSizeSmall
                textColor: theme.textMuted
                elideText: true
            }
        }
    }

    // Opened app page (hosted like WifiPage hosts ProjectionPage).
    Loader {
        id: appLoader
        anchors.fill: parent
        z: 80
        active: root.openPage !== ""
        source: root.openPage !== "" ? Qt.resolvedUrl(root.openPage) : ""
        onLoaded: {
            if (!item) return
            if (typeof item.launcherManaged !== "undefined") item.launcherManaged = true
            if (typeof item.open === "function") item.open()
        }
    }
    Connections {
        target: appLoader.item
        ignoreUnknownSignals: true
        onGoHome: root.openPage = ""
        onClosed: root.openPage = ""
    }

    // Search keyboard (shared component, single-field mode).
    SKeyboard {
        x: 0
        y: 150
        width: root.width
        height: 470
        z: 70
        visible: root.searchKb
        label1: qsTr("Search")
        text1: root.searchText
        placeholder1: qsTr("Package name")
        enterEnabled: true
        onKeyPressed: root.searchText = (root.searchText + ch).substring(0, 64)
        onBackspacePressed: root.searchText = root.searchText.substring(0, Math.max(0, root.searchText.length - 1))
        onClearPressed: root.searchText = ""
        onEnterPressed: root.searchKb = false
        onHidePressed: root.searchKb = false
    }
}
