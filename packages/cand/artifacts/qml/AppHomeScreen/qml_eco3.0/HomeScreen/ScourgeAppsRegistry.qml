// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// This is an allowlist, not a dependency list. Check the installed QML without
// instantiating an app or waking its daemon. All entries use the same loader.
import QtQuick 2.0

QtObject {
    id: root

    property var apps: []
    readonly property var catalog: [
        { id: "can", title: "CAN monitor", detail: "Signals · frames · live trace",
          glyph: "CAN", signalIcon: true, page: "CanPage.qml" },
        { id: "battery", title: "Battery", glyph: "EV", page: "BatteryPage.qml" },
        { id: "wifi", title: "Wi-Fi", glyph: "WiFi", page: "WifiPage.qml" },
        { id: "projection", title: "Phone Projection", glyph: "AA / CP", page: "ProjectionPage.qml" },
        { id: "tweaks", title: "Tweaks", glyph: "SET", page: "TweaksPage.qml" },
        { id: "ambient", title: "Ambient", glyph: "RGB", page: "AmbientPage.qml" },
        { id: "fake-engine", title: "Fake Engine", glyph: "SND", page: "FakeEnginePage.qml" },
        { id: "reboot", title: "Reboot", glyph: "RST", page: "RebootPage.qml" },
        { id: "wifi1b", title: "Wi-Fi 1B", glyph: "WiFi", page: "Wifi1bPage.qml" }
    ]

    Component.onCompleted: {
        var installed = []
        for (var i = 0; i < catalog.length; ++i) {
            var entry = catalog[i]
            // All paths are local and fixed. Load the type without creating an item.
            var component = Qt.createComponent(Qt.resolvedUrl(entry.page))
            if (component.status === Component.Ready) installed.push(entry)
            component.destroy()
        }
        apps = installed
    }
}
