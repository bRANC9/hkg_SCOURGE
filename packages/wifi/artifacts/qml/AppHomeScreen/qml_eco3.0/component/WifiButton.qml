// WIFI_PAYLOAD_260128
// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
//
// Thin preset over the shared SButton: the implementation lives once in
// packages/common/qml/component/SButton.qml, this file only pins the look the
// WiFi page expects ("nav" preset: radius 10, height 54, fontSize 24).
import QtQuick 2.0

SButton {
    radius: 10
    height: 54
    fontSize: 24
}
