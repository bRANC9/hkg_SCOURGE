// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SCard — the panel/card every page draws by hand: rounded rectangle plus a
// content area that honours a padding.  Put children straight inside.
import QtQuick 2.0

Item {
    id: card
    STheme { id: theme }
    default property alias content: area.data

    property int radius: theme.radiusCard
    property string bg: theme.pageBg
    property string borderColor: theme.cardBorder
    property int borderWidth: 1
    property int padding: 0

    Rectangle {
        anchors.fill: parent
        radius: card.radius
        color: card.bg
        border.color: card.borderColor
        border.width: card.borderWidth
    }

    Item {
        id: area
        anchors.fill: parent
        anchors.margins: card.padding
    }
}
