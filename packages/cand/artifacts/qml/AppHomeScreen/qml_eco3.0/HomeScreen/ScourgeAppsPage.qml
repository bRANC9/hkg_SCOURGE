// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// CAND_PAYLOAD_260128
import QtQuick 2.0
import "../component"

// A native-looking AppHomeScreen carousel page: just the OEM-sized tile grid,
// no title, custom panel, footer, pager or Home button. Overflow is another
// factory carousel page, so the user only uses the normal left/right swipe.
// Optional app registrations live in ScourgeAppsRegistry.qml.
Item {
    id: root

    width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH
    height: DEVICE_HEIGHT

    signal goBack()

    property var apps: []
    property var activeApp: null
    property int pageIndex: 0
    property int tileWidth: 306
    property int tileHeight: 249
    property int rowsPerPage: 2

    function columnsFor(width) {
        return Math.max(1, Math.floor(width / tileWidth))
    }

    function appsForPage() {
        var size = columnsFor(width) * rowsPerPage
        return apps.slice(pageIndex * size, (pageIndex + 1) * size)
    }

    property var pageApps: appsForPage()

    // The launcher menubar has no default Back button on carousel pages; use
    // the same left-chevron slot as the OEM Battery/Ambient overlay pages.
    SButton {
        objectName: "scourgeAppsBack"
        x: 132
        y: ConstantModel.MENU_BAR_Y - 49
        width: 52
        height: 74
        radius: 26
        label: "‹"
        fontSize: 48
        labelInset: -1
        bg: "transparent"
        bgPressed: "#3A3A3A"
        borderColor: "transparent"
        beepOnClick: true
        onClicked: root.goBack()
    }

    Grid {
        id: appGrid
        width: root.columnsFor(root.width) * root.tileWidth
        x: Math.max(0, (root.width - width) / 2)
        // Match the stock listPage1..3 origin: the status bar is at the top,
        // while the OEM menu grid starts at MENU_BAR_Y + MENU_BAR_Y/2.
        y: ConstantModel.MENU_BAR_Y + ConstantModel.MENU_BAR_Y / 2
        columns: root.columnsFor(root.width)
        spacing: 0
        height: Math.ceil(root.pageApps.length / columns) * root.tileHeight

        Repeater {
            model: root.pageApps
            delegate: CanTile {
                width: root.tileWidth
                height: root.tileHeight
                tileTitle: modelData.title
                tileGlyph: modelData.glyph
                signalIcon: modelData.signalIcon === true
                onClicked: root.activeApp = modelData
            }
        }
    }

    // Every registered app supplies a QML page beside this file; it must expose
    // open() and signal goHome(). The loader makes the hub a real app launcher:
    // installers only register the tile + page path, never add a dispatch branch.
    Loader {
        id: appLoader
        anchors.fill: parent
        z: 10
        active: root.activeApp !== null
        source: root.activeApp ? root.activeApp.page : ""
        onLoaded: {
            if (!item) return
            if (typeof item.launcherManaged !== "undefined")
                item.launcherManaged = root.apps.some(function(app) { return app.id === "projection" })
            if (typeof item.open === "function") item.open()
            else item.visible = true // Compatibility with Tweaks and its native tile.
        }
        onStatusChanged: {
            if (status === Loader.Error) {
                console.log("SCOURGE Apps: could not load " + source)
                root.activeApp = null
            }
        }
    }

    Connections {
        target: appLoader.item
        ignoreUnknownSignals: true
        onGoHome: root.activeApp = null
        onClosed: root.activeApp = null
    }
}
