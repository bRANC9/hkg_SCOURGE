// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SLabel — a QText line with the SCOURGE defaults, so a page does not repeat
// font.pixelSize/color/elide on every label.
import QtQuick 2.0
import "common"

QText {
    STheme { id: theme }
    property int fontSize: theme.fontSizeBody
    property string textColor: theme.textSecondary
    // wrapMode is deliberately NOT set: the vendor QText defaults to WordWrap,
    // and forcing NoWrap changed the 1280 px rendering of every converted label
    // (render diff, 2026-11-30).  A page that wants elide-only sets it itself.
    property bool elideText: true

    font.pixelSize: fontSize
    color: textColor
    elide: elideText ? Text.ElideRight : Text.ElideNone
}
