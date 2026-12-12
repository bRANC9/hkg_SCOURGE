// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// STheme — the design tokens of the SCOURGE pages in one place.
//
// Before this every page repeated the same grey/red/green hex values and the
// same font sizes inline, so the same "card" looked slightly different on each
// page and a colour change meant hunting through 1500-line files.  Components
// instantiate it (STheme { id: theme }) instead of declaring a qmldir singleton:
// the installed component directory has no qmldir, and adding one would mean
// listing every type or Qt stops resolving the implicit directory import.
import QtQuick 2.0

QtObject {
    // surfaces
    readonly property color pageBg: "#050505"
    readonly property color cardBg: "#0B0B0B"
    readonly property color cardBorder: "#222222"
    readonly property color panelBg: "#1E1E1E"
    readonly property color panelBorder: "#333333"
    readonly property color rowBg: "#2E2E2E"
    readonly property color rowBorder: "#555555"

    // text
    readonly property color textPrimary: "#FFFFFF"
    readonly property color textSecondary: "#DDDDDD"
    readonly property color textMuted: "#7A7A7A"
    readonly property color textDim: "#9A9A9A"

    // state — two different meanings, deliberately two tokens:
    //   selection : "this item is the chosen/running one" (an access point profile)
    //   stateOn   : "the device itself is on" (ambient lights)
    // Before the token set each page answered the same question with a different
    // source (the page's own hex vs the vendor ConstantModel), which is why one
    // screen showed a blue button among green ones.
    readonly property color ok: "#4CAF50"
    readonly property color okDark: "#2E7D32"
    readonly property color selection: okDark
    readonly property color selectionBorder: ok
    readonly property color warn: "#FFB300"
    readonly property color error: "#FF7043"
    readonly property color errorText: "#FF8080"

    // The vendor theme itself: HomeThemeHelper.normalTextColor already flips
    // with the day/night setting, so reading it makes a page look like the
    // factory UI in both themes instead of a dark app on a light screen.
    // The typeof guards keep the component usable where the singleton is absent.
    readonly property bool day: (typeof AppHomeModel !== "undefined"
                                 && typeof AppHomeModel.dayLightSuffix !== "undefined"
                                 && AppHomeModel.dayLightSuffix === "#GUI_DAY")
    readonly property color oemText: (typeof HomeThemeHelper !== "undefined"
                                      && HomeThemeHelper.normalTextColor)
                                     ? HomeThemeHelper.normalTextColor
                                     : (day ? "#101418" : "#FFFFFF")
    // A neutral surface pair for panels that sit on the factory carousel.
    readonly property color oemSurface: day ? "#F2F3F5" : "#0B0B0B"
    readonly property color oemSurfaceAlt: day ? "#FFFFFF" : "#1E1E1E"
    readonly property color oemBorder: day ? "#CBD0D8" : "#333333"

    // OEM-backed surfaces: the vendor ConstantModel stays authoritative for the
    // exact shade, but the decision lives here.  The typeof guards keep the
    // component usable in the render harness, where ConstantModel is a stub or
    // absent.
    readonly property color stateOn: (typeof ConstantModel !== "undefined"
                                       && ConstantModel.GENERAL_COLOR_PROGRESS_BLUE)
                                      ? ConstantModel.GENERAL_COLOR_PROGRESS_BLUE : "#2196F3"
    readonly property color stateOnText: (typeof ConstantModel !== "undefined"
                                          && ConstantModel.GENERAL_COLOR_WHITE)
                                         ? ConstantModel.GENERAL_COLOR_WHITE : "#FFFFFF"
    readonly property color oemPanel: (typeof ConstantModel !== "undefined"
                                       && ConstantModel.GENERAL_COLOR_BUTTON_GREY)
                                      ? ConstantModel.GENERAL_COLOR_BUTTON_GREY : "#222222"
    readonly property color oemFocus: (typeof ConstantModel !== "undefined"
                                       && ConstantModel.GENERAL_COLOR_FOCUS_GREY)
                                      ? ConstantModel.GENERAL_COLOR_FOCUS_GREY : "#555555"

    // geometry / type
    readonly property int radiusCard: 20
    readonly property int radiusPanel: 20
    readonly property int radiusPill: 21
    readonly property int radiusButton: 16
    readonly property int buttonHeight: 60
    readonly property int pillHeight: 44
    readonly property int fontSizeCaption: 14
    readonly property int fontSizeSmall: 16
    readonly property int fontSizeBody: 20
    readonly property int fontSizeStatus: 17
    readonly property int fontSizeButton: 24
    readonly property int fontSizeTitle: 24
    readonly property int fontSizeLarge: 28
    readonly property int fontSizeDisplay: 40
    readonly property int gap: 12
}
