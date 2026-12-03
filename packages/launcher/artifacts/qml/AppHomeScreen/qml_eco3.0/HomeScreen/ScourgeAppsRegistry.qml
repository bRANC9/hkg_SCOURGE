// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SCOURGE_LAUNCHER_260128
import QtQuick 2.0

// The launcher catalog is data, not code: the section between the GENERATED
// markers is rewritten by the installer (packages/common/apps.sh, apps_generate)
// from the apps/*.app manifests each package installs.  Adding an app is a
// manifest plus a page file - no edit here, no hardcoded allowlist.
//
// Why the catalog lives INSIDE this file: a QtObject has no default property, so
// `QtObject { SomeGeneratedType { } }` is a QML error, and that error takes the
// whole home screen down with it (black screen, 2026-12-03 in the car).  A plain
// property below cannot fail that way.
//
// The object only filters the catalog by "the page is actually loadable": it asks
// the QML engine for each component and destroys it again, so nothing is
// instantiated and no daemon is woken up.
QtObject {
    id: root

    property var apps: []

    // >>> GENERATED (apps_generate) - do not edit between the markers
    readonly property var catalog: [
    ]
    // <<< GENERATED

    Component.onCompleted: {
        var catalogList = catalog || []
        var installed = []
        for (var i = 0; i < catalogList.length; ++i) {
            var entry = catalogList[i]
            // Local, fixed paths only.
            var component = Qt.createComponent(Qt.resolvedUrl(entry.page))
            if (component.status === Component.Ready)
                installed.push(entry)
            else
                console.log("SCOURGE launcher: skipping " + entry.id + " (" + entry.page + ")")
            component.destroy()
        }
        apps = installed
    }
}
