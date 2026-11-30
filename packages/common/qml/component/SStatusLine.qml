// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SStatusLine — the dim, single-line status text under a card (AP verdict, probe
// result, pair message).  Bounded so a long daemon message cannot run off the
// page: the render harness caught a 2770 px line before this existed.
import QtQuick 2.0

// Same directory: SLabel is a sibling type, not an import target.
SLabel {
    STheme { id: theme }
    fontSize: theme.fontSizeStatus
    textColor: theme.textMuted
    width: parent ? parent.width : 0
}
