// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SCOURGE_STORE_260128
import QtQuick 2.3
import "../component"
import "../component/common"
import HMIEVENTS 1.0

// App Store page: the release index the store daemon caches lists prebuilt
// SCOURGE packages (zip + SHA-256); installing downloads, verifies and hands
// the zip to its own run_stuff.sh on the car.  Nothing is built here - the
// backend contract is documented in packages/launcher/STORE.md.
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
    // Package whose release list is expanded ("" = none).
    property string expandedId: ""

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
        if (doc.expanded_id) expandedId = doc.expanded_id
        var st = doc.status
        busy = !!(st && st.state && st.state !== "idle" && st.state !== "done" && st.state !== "error")
        statusText = st && st.message ? st.message : ""
        pkgModel.clear()
        var list = doc.packages ? doc.packages : []
        for (var i = 0; i < list.length; i++) {
            var p = list[i]
            var rowState = p.installed ? "installed" : (p.update ? "update" : "available")
            if (busy && st && st.package === p.id) rowState = "busy"
            pkgModel.append({
                "pkgId": p.id ? p.id : "",
                "title": p.title ? p.title : (p.id ? p.id : ""),
                "detail": p.detail ? p.detail : "",
                "version": p.version ? p.version : "",
                "sizeText": fmtSize(p.size),
                "rowState": rowState,
                "installedVersion": p.installed_version ? p.installed_version : "",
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

    function install(id) {
        if (busy || !id) return
        statusText = qsTr("Starting install…")
        request("POST", "/store/install", JSON.stringify({ "id": id }), function(d, status) {
            if (!requested) return
            if (!d || !d.ok) statusText = qsTr("Install request failed · HTTP ") + status
            refresh()
        })
    }

    function installVersion(id, version) {
        if (busy || !id || !version) return
        statusText = qsTr("Starting install…")
        request("POST", "/store/install", JSON.stringify({ "id": id, "version": version }), function(d, status) {
            if (!requested) return
            if (!d || !d.ok) statusText = qsTr("Install request failed · HTTP ") + status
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

    Timer { interval: 2500; repeat: true; running: root.visible; onTriggered: root.refresh() }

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
        textColor: theme.textPrimary
    }
    SLabel {
        x: 132
        y: 88
        width: root.width - 560
        text: root.indexState === "cached"
              ? qsTr("Packages from the SCOURGE release index")
              : qsTr("No index cached yet — tap Refresh")
        fontSize: 18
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
        fontSize: 21
        bg: theme.panelBg
        bgPressed: theme.rowBg
        borderColor: theme.panelBorder
        textColor: theme.textPrimary
        beepOnClick: true
        enabled: !root.busy
        onClicked: root.refreshIndex()
    }

    ListView {
        id: list
        x: 132
        y: 130
        width: root.width - 264
        height: root.height - 210
        clip: true
        spacing: 12
        model: pkgModel
        delegate: Rectangle {
            id: row
            property bool expanded: root.expandedId === model.pkgId
            property var releases: model.releases ? model.releases : []
            width: list.width
            height: expanded ? 92 + releases.length * 76 : 92
            radius: 12
            color: theme.cardBg
            border.width: 1
            border.color: theme.cardBorder

            SLabel {
                x: 28
                y: 12
                width: parent.width - 320
                text: model.title
                fontSize: 26
                textColor: theme.textPrimary
                elideText: true
            }
            SLabel {
                x: 28
                y: 52
                width: parent.width - 320
                text: (model.detail ? model.detail + "  ·  " : "")
                      + (model.version ? "v" + model.version + "  ·  " : "")
                      + model.sizeText
                fontSize: 17
                textColor: theme.textMuted
                elideText: true
            }
            SLabel {
                visible: row.releases.length > 0
                anchors.right: parent.right
                anchors.rightMargin: 228
                y: 30
                text: row.expanded ? "-" : "+" 
                fontSize: 26
                textColor: theme.textMuted
            }
            MouseArea {
                visible: row.releases.length > 0
                x: 0; y: 0
                width: parent.width - 240
                height: 92
                onClicked: root.expandedId = row.expanded ? "" : model.pkgId
            }
            SLabel {
                visible: model.rowState === "installed"
                anchors.right: parent.right
                anchors.rightMargin: 32
                y: 32
                text: qsTr("Installed")
                fontSize: 21
                textColor: theme.ok
            }
            SButton {
                visible: model.rowState === "available" || model.rowState === "update"
                anchors.right: parent.right
                anchors.rightMargin: 24
                y: 19
                width: 190
                height: 54
                radius: 10
                label: model.rowState === "update" ? qsTr("Update") : qsTr("Install")
                fontSize: 21
                bg: theme.stateOn
                bgPressed: theme.okDark
                borderColor: "transparent"
                textColor: theme.stateOnText
                beepOnClick: true
                enabled: !root.busy
                onClicked: root.install(model.pkgId)
            }
            SLabel {
                visible: model.rowState === "busy"
                anchors.right: parent.right
                anchors.rightMargin: 32
                y: 32
                text: qsTr("Working…")
                fontSize: 21
                textColor: theme.warn
            }
            Column {
                visible: row.expanded
                y: 92
                width: parent.width
                Repeater {
                    model: row.releases
                    delegate: Rectangle {
                        width: parent.width
                        height: 76
                        color: "transparent"
                        Rectangle { width: parent.width; height: 1; color: theme.cardBorder }
                        SLabel {
                            x: 28; y: 10
                            text: "v" + modelData.version + (modelData.date ? "  ·  " + modelData.date : "")
                            fontSize: 21
                            textColor: theme.textPrimary
                        }
                        QText {
                            x: 28; y: 40
                            width: parent.width - 310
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
                            y: 20
                            text: qsTr("Installed")
                            fontSize: 19
                            textColor: theme.ok
                        }
                        SButton {
                            visible: !modelData.installed
                            anchors.right: parent.right
                            anchors.rightMargin: 24
                            y: 11
                            width: 190
                            height: 54
                            radius: 10
                            label: model.installedVersion === "" ? qsTr("Install") : qsTr("Update")
                            fontSize: 21
                            bg: theme.stateOn
                            bgPressed: theme.okDark
                            borderColor: "transparent"
                            textColor: theme.stateOnText
                            beepOnClick: true
                            enabled: !root.busy
                            onClicked: root.installVersion(model.pkgId, modelData.version)
                        }
                    }
                }
            }
        }
    }

    SLabel {
        visible: pkgModel.count === 0
        anchors.centerIn: list
        text: qsTr("No packages in the index yet")
        fontSize: 24
        textColor: theme.textMuted
    }
    SLabel {
        x: 132
        y: root.height - 52
        width: root.width - 264
        text: root.statusText
        fontSize: 18
        textColor: theme.textSecondary
        elideText: true
    }
}
